#!/usr/bin/env python3
"""ascheck.py: as (cmd/as, built for the host with the sanitizers) against clang's assembler, for tools/hosttest.py.

    python tools/ascheck.py --as build/hearth/as.exe --qbe build/hearth/qbe.exe [--cc clang] [--keep DIR]

What as makes of a source must be what clang -c makes of it, byte for byte
(design.md D18): the whole object, its sections, symbols, relocations and
string table. The sources are

  corpus    QBE's own tests (third_party/qbe/test) and cproc's
            (third_party/cproc/test, its recorded QBE), each through the
            host's QBE, as cproc on Torch would hand them to as
  forms     every form of every instruction as knows, generated: each
            with registers whose encodings differ (%rsp and %r12 need a
            SIB byte, %rbp and %r13 a displacement, %spl a REX prefix,
            %r8 and up REX's bits), every shape of memory operand, and
            immediates either side of each size's limits
  jumps     jumps either side of the short form's reach, forwards and
            back, with alignments between them that the jumps move
  data      the directives: sections and their flags, data with symbols
            in it, strings, fills, .comm, .type and .size, numeric labels

A form clang refuses is left out of the comparison, and as must refuse it
too (counted in its errors, a few lines at a time). Where an object
differs, the first instruction that makes it differ is found by assembling
ever shorter beginnings of the source.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

R64 = ["rax", "rcx", "rdx", "rsp", "rbp", "rsi", "r8", "r12", "r13", "r15"]
R32 = ["eax", "ecx", "esp", "ebp", "esi", "r8d", "r12d", "r13d", "r15d"]
R16 = ["ax", "cx", "sp", "bp", "r8w", "r13w", "r15w"]
R8 = ["al", "cl", "dl", "spl", "bpl", "sil", "dil", "r8b", "r12b", "r15b", "ah", "bh"]
XMM = ["xmm0", "xmm1", "xmm7", "xmm8", "xmm15"]
MEM = ["(%rax)", "(%rsp)", "(%rbp)", "(%r12)", "(%r13)", "(%r15)", "8(%rax)", "-8(%rbp)", "127(%rcx)",
       "128(%rcx)", "-128(%rdx)", "-129(%rdx)", "0x12345678(%rsi)", "-0x80000000(%rdi)", "(%rax,%rbx)",
       "(%rax,%rbx,2)", "4(%rsp,%r9,8)", "(%r13,%r12,4)", "(%rbp,%rax)", "0(%r13)", "(,%rax,8)",
       "16(,%r15,1)", "0x1000", "-4", "sym", "sym+8", "sym(%rip)", "sym-4(%rip)", "(%rip)", "16(%rip)",
       "lsym(%rip)", "sym(%rax)", "sym+12(%rsp,%rcx,4)", "4+-8(%rbp)", "(%eax)", "8(%esp,%ecx,2)",
       "-8(%r13d)"]
IMM = ["0", "1", "-1", "2", "127", "128", "-128", "-129", "255", "256", "32767", "32768", "-32768",
       "-32769", "65535", "65536", "0x7fffffff", "0x80000000", "-0x80000000", "0xffffffff", "-0x80000001",
       "0x100000000", "0x7fffffffffffffff", "-0x8000000000000000", "sym", "sym+4", "lsym", "(1<<20)>>4",
       "4294967296>>32"]
REGS = {1: R8, 2: R16, 4: R32, 8: R64}
SUF = {1: "b", 2: "w", 4: "l", 8: "q"}
CONDS = ["o", "no", "b", "c", "nae", "ae", "nb", "nc", "e", "z", "ne", "nz", "be", "na", "a", "nbe",
         "s", "ns", "p", "pe", "np", "po", "l", "nge", "ge", "nl", "le", "ng", "g", "nle"]
PROLOGUE = ".text\nlsym:\n"
EPILOGUE = ".globl sym\n"


def lf(b):
    return b.replace(b"\r\n", b"\n")


def forms():
    """every form of every instruction: lines, each one instruction"""
    out = []
    reg = lambda s: ["%" + r for r in REGS[s]]
    for op in ["add", "or", "adc", "sbb", "and", "sub", "xor", "cmp", "mov", "test"]:
        for s in (1, 2, 4, 8):
            m = op + SUF[s]
            out += [f"{m} ${i}, {r}" for i in IMM for r in reg(s)[:4] + reg(s)[-2:]]
            out += [f"{m} ${i}, {x}" for i in IMM[::3] for x in MEM[::2]]
            out += [f"{m} {a}, {b}" for a in reg(s) for b in reg(s)]
            out += [f"{m} {a}, {x}" for a in reg(s)[:3] + reg(s)[-2:] for x in MEM]
            out += [f"{m} {x}, {a}" for a in reg(s)[:3] + reg(s)[-2:] for x in MEM]
            out += [f"{op} {a}, {b}" for a in reg(s)[:2] for b in reg(s)[-2:]]
    out += [f"movabsq ${i}, %{r}" for i in IMM for r in R64[:3]]
    for m, ss, ds in [("movzbw", 1, 2), ("movzbl", 1, 4), ("movzbq", 1, 8), ("movzwl", 2, 4), ("movzwq", 2, 8),
                      ("movsbw", 1, 2), ("movsbl", 1, 4), ("movsbq", 1, 8), ("movswl", 2, 4), ("movswq", 2, 8),
                      ("movslq", 4, 8)]:
        out += [f"{m} {a}, {b}" for a in reg(ss) for b in reg(ds)]
        out += [f"{m} {x}, {b}" for x in MEM for b in reg(ds)[:2]]
    for s in (2, 4, 8):
        out += [f"lea{SUF[s]} {x}, {r}" for x in MEM for r in reg(s)[:2] + reg(s)[-1:]]
    for op in ["rol", "ror", "rcl", "rcr", "shl", "sal", "shr", "sar"]:
        for s in (1, 2, 4, 8):
            m = op + SUF[s]
            for t in reg(s)[:3] + reg(s)[-1:] + MEM[:4] + ["sym(%rip)"]:
                out += [f"{m} {t}", f"{m} $1, {t}", f"{m} $0, {t}", f"{m} $3, {t}", f"{m} $255, {t}",
                        f"{m} %cl, {t}", f"{m} $sym, {t}"]
    for op in ["not", "neg", "mul", "imul", "div", "idiv", "inc", "dec"]:
        for s in (1, 2, 4, 8):
            out += [f"{op}{SUF[s]} {t}" for t in reg(s) + MEM[::3]]
    for s in (2, 4, 8):
        m = "imul" + SUF[s]
        out += [f"{m} {a}, {b}" for a in reg(s)[:3] + MEM[::4] for b in reg(s)[::2]]
        out += [f"{m} ${i}, {a}, {b}" for i in IMM[::2] for a in reg(s)[:2] + MEM[:3] for b in reg(s)[-2:]]
        out += [f"{m} ${i}, {b}" for i in IMM[::4] for b in reg(s)[:3]]
    for s in (1, 2, 4, 8):
        m = "xchg" + SUF[s]
        out += [f"{m} {a}, {b}" for a in reg(s) for b in reg(s)]
        out += [f"{m} {a}, {x}" for a in reg(s)[:3] for x in MEM[::3]]
        out += [f"{m} {x}, {a}" for a in reg(s)[:3] for x in MEM[::3]]
    for m in ["push", "pop"]:
        out += [f"{m}q %{r}" for r in R64] + [f"{m}w %{r}" for r in R16] + [f"{m} %{r}" for r in R64[:3]]
        out += [f"{m}q {x}" for x in MEM] + [f"{m}w {x}" for x in MEM[::4]]
    out += [f"pushq ${i}" for i in IMM] + [f"pushw ${i}" for i in IMM[::3]]
    for m in ["call", "callq", "jmp", "jmpq"]:
        out += [f"{m} *%{r}" for r in R64] + [f"{m} *{x}" for x in MEM]
        out += [f"{m} sym", f"{m} sym+4", f"{m} sym@plt", f"{m} lsym"]
    for c in CONDS:
        out += [f"set{c} %{r}" for r in R8] + [f"set{c} {x}" for x in MEM[::5]]
        for s in (2, 4, 8):
            out += [f"cmov{c}{SUF[s]} {a}, {b}" for a in reg(s)[:2] + MEM[:2] for b in reg(s)[-2:]]
            out += [f"cmov{c} {a}, {b}" for a in reg(s)[:1] for b in reg(s)[-1:]]
    out += ["ret", "retq", "ret $8", "retq $0x1234", "leave", "leaveq", "cbtw", "cwtl", "cltq", "cwtd", "cltd",
            "cqto", "nop", "hlt", "int3", "pause", "ud2", "endbr64", "mfence", "lfence", "sfence", "cpuid",
            "rdtsc", "syscall"]
    for m in ["movss", "movsd", "movaps", "movapd", "movups", "movupd"]:
        out += [f"{m} %{a}, %{b}" for a in XMM for b in XMM]
        out += [f"{m} {x}, %{b}" for x in MEM for b in XMM[::2]]
        out += [f"{m} %{b}, {x}" for x in MEM for b in XMM[::2]]
    for m in ["addss", "addsd", "mulss", "mulsd", "subss", "subsd", "divss", "divsd", "minss", "minsd", "maxss",
              "maxsd", "sqrtss", "sqrtsd", "cvtss2sd", "cvtsd2ss", "ucomiss", "ucomisd", "comiss", "comisd",
              "andps", "andpd", "andnps", "andnpd", "orps", "orpd", "xorps", "xorpd", "pxor"]:
        out += [f"{m} %{a}, %{b}" for a in XMM for b in XMM]
        out += [f"{m} {x}, %{b}" for x in MEM[::2] for b in XMM[::2]]
    out += [f"movq %{a}, %{b}" for a in XMM for b in XMM] + [f"movq %{a}, %{b}" for a in R64 for b in XMM]
    out += [f"movq %{b}, %{a}" for a in R64 for b in XMM]
    out += [f"movq {x}, %{b}" for x in MEM for b in XMM[::2]] + [f"movq %{b}, {x}" for x in MEM for b in XMM[::2]]
    out += [f"movd %{a}, %{b}" for a in R32 for b in XMM] + [f"movd %{b}, %{a}" for a in R32 for b in XMM]
    out += [f"movd {x}, %{b}" for x in MEM[::2] for b in XMM[::2]] + [f"movd %{b}, {x}" for x in MEM[::2] for b in XMM[::2]]
    for m in ["cvtsi2ss", "cvtsi2sd"]:
        out += [f"{m} %{a}, %{b}" for a in R32 + R64 for b in XMM[::2]]
        out += [f"{m}l %{a}, %{b}" for a in R32[:3] for b in XMM[::2]]
        out += [f"{m}q %{a}, %{b}" for a in R64[:3] for b in XMM[::2]]
        out += [f"{m}{s} {x}, %{b}" for s in ("l", "q") for x in MEM[::3] for b in XMM[::2]]
    for m in ["cvttss2si", "cvttsd2si", "cvtss2si", "cvtsd2si"]:
        out += [f"{m} %{b}, %{a}" for a in R32 + R64 for b in XMM[::2]]
        out += [f"{m}{s} %{b}, %{a}" for s, rs in (("l", R32), ("q", R64)) for a in rs[:3] for b in XMM[::2]]
        out += [f"{m} {x}, %{a}" for x in MEM[::3] for a in R32[:2] + R64[:2]]
    return out


def jumps():
    """sources whose jumps are either side of the short form's reach"""
    srcs = []
    for n in (120, 125, 126, 127, 128, 129, 130, 250):
        for j in ("jmp", "jz", "jnz", "jl"):
            srcs.append(f"{j} 1f\n.fill {n},1,0x90\n1:\nret\n")
            srcs.append(f"1:\n.fill {n},1,0x90\n{j} 1b\nret\n")
    # chains of jumps near their reach, where one's growing takes another out of it, with alignments the
    # jumps move: the fills differ from block to block so that some jumps end short and some long
    for seed in range(6):
        body = []
        for k in range(60):
            fill = 19 + seed % 3 + (k * (7 + seed) + seed * 5) % (11 + seed)
            align = "\n.p2align 4" if (k + seed) % 3 == 0 else ""
            body.append(f"jz .L{k + 3}\n.fill {fill},1,0x90{align}\n.L{k}:\n")
        body.append("".join(f".L{k}:\n" for k in range(60, 64)))
        srcs.append("".join(body) + "ret\n")
    srcs.append("jmp .Lx\n.p2align 6\n" + ".fill 60,1,0x90\n" + ".Lx: jmp .Ly\n.p2align 5\n.fill 90,1,0x90\n.Ly: ret\n")
    srcs.append(".globl g\ng: jmp g\njmp h\njz g\njz h\nh: call h\ncall g\ncall .Lz\n.Lz: ret\n")
    srcs.append("jmp .Lo\n.section .text.other,\"ax\",@progbits\n.Lo: ret\nlo: jmp .Lback\ncall lo2\n"
                "lo2: ret\n.text\n.Lback: call lo\njz lo\nret\n")
    return srcs


DATA = [
    ".data\n.byte 1, 2, 255, -1, -128\n.short 65535, -32768\n.int 0xffffffff, -1\n.quad -1, 0x7fffffffffffffff\n",
    ".data\nx: .quad ext+8, x, y-4, .Lt\n.int ext, x+3\n.short ext\n.byte ext\n.Lt: .quad y-x, .-x\ny: .int x-y\n.globl y\n",
    ".section .rodata\n.Ls: .ascii \"a\\n\\t\\\\\\\"\\001\\x41\\0\\177z\"\n.asciz \"hi\", \"there\"\n.string \"x\"\n",
    ".bss\n.balign 16\nb1: .fill 100,1,0\n.zero 7\n.skip 3\n.space 2\nb2:\n.comm c1,8,8\n.comm c2,100,32\n.comm c3,4\n",
    ".text\n.globl f\nf: ret\n.type f, @function\n.size f, .-f\n.data\no: .quad 1\n.type o, @object\n.size o, 8\n",
    ".section .tdata,\"awT\",@progbits\nt1: .quad 1\n.section .tbss,\"awT\",@nobits\nt2: .zero 8\n",
    ".section .note.GNU-stack,\"\",@progbits\n.section .init_array,\"aw\"\n.quad f\n.section .data.rel,\"aw\",@progbits\n"
    ".quad .Lq\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.Lq: .asciz \"merge\"\n.Lq2: .asciz \"two\"\n"
    ".data\n.quad .Lq2, .Lq2+1\n",
    "1: .byte 1\n2: .byte 2\n.quad 1b, 2b, 1f\n1: .quad 1b\n2: jmp 2b\njmp 1b\n",
    ".text\n.p2align 4\nret\n.p2align 4,,7\nret\n.p2align 4,,15\nret\n.balign 8, 0xcc\n.byte 1\n.align 16\n"
    ".data\n.byte 1\n.balign 4\n.byte 2\n.p2align 3,0x5a\n.byte 3\n",
    ".text\n.globl \"quoted name\"\n\"quoted name\": ret\ncall \"quoted name\"\nleaq \".Lfp0\"(%rip), %rax\n"
    ".section .rodata\n\".Lfp0\": .int 1 /* comment */\n# a comment\n.data ; .byte 1 ; .byte 2\n",
    ".data\n.quad 4294967296>>32, 3*4+1, (1<<20)|1, 7&3, 6^2, 100/7, ~0, -(-5), 'a'\n",
    ".text\n.globl w\n.weak w\ncall w\n.hidden hid\n.globl hid\nhid: ret\n.local loc\nloc: ret\nleaq loc(%rip), %rax\n",
]


def run(cmd, data=None, timeout=60):
    p = subprocess.run(cmd, input=data, capture_output=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr


class Check:
    def __init__(self, asexe, cc, d, env):
        self.asexe = asexe
        self.cc = cc
        self.d = d
        self.env = env
        self.bad = []
        self.n = 0

    def path(self, name):
        return os.path.join(self.d, name)

    def clang(self, src, name):
        with open(self.path(name + ".s"), "wb") as f:
            f.write(src.encode())
        p = subprocess.run([self.cc, "--target=x86_64-unknown-elf", "-c", "-o", self.path(name + ".ref.o"),
                            self.path(name + ".s")], capture_output=True, timeout=120)
        return p.returncode, p.stderr.decode("utf-8", "replace")

    def mine(self, name, src=None):
        if src is not None:
            with open(self.path(name + ".s"), "wb") as f:
                f.write(src.encode())
        p = subprocess.run([self.asexe, "-o", self.path(name + ".o"), self.path(name + ".s")], capture_output=True,
                           timeout=120, env=self.env)
        err = p.stderr.decode("utf-8", "replace")
        if "Sanitizer" in err or "runtime error" in err:
            self.bad.append(f"as {name}.s: " + err[-1500:])
        return p.returncode, err

    def same(self, name):
        try:
            with open(self.path(name + ".o"), "rb") as f:
                a = f.read()
            with open(self.path(name + ".ref.o"), "rb") as f:
                b = f.read()
        except FileNotFoundError:
            return False
        return a == b

    def compare(self, name, src):
        """src through both: a problem's description, or None"""
        rc, err = self.clang(src, name)
        if rc != 0:
            return f"{name}: clang refuses it: {err[:600]}"
        rc, err = self.mine(name)
        if rc != 0:
            return f"{name}: as refuses what clang takes: {err[:600]}"
        if self.same(name):
            return None
        return f"{name}: differs from clang's" + self.firstdiff(name, src)

    def firstdiff(self, name, src):
        """the line where the objects start to differ, by shorter and shorter beginnings of the source"""
        lines = src.split("\n")
        lo, hi = 0, len(lines)
        while hi - lo > 1:
            mid = (lo + hi) // 2
            part = "\n".join(lines[:mid]) + "\n"
            t = name + ".cut"
            if self.clang(part, t)[0] != 0 or self.mine(t)[0] != 0:
                return ""
            if self.same(t):
                lo = mid
            else:
                hi = mid
        t = name + ".one"
        one = lines[hi - 1] + "\n"
        self.clang(one, t)
        self.mine(t)
        return f" from line {hi}: {lines[hi - 1]!r}: clang {text(self.path(t + '.ref.o'))} as {text(self.path(t + '.o'))}"

    def formsfile(self, name, lines):
        """the forms clang takes, compared; those it doesn't, which as must refuse too"""
        src = PROLOGUE + "\n".join(lines) + "\n" + EPILOGUE
        rc, err = self.clang(src, name)
        refused = set()
        if rc != 0:
            for m in re.finditer(r"\.s:(\d+):\d+: error", err):
                refused.add(int(m.group(1)) - PROLOGUE.count("\n") - 1)
        taken = [l for i, l in enumerate(lines) if i not in refused]
        wrong = self.compare(name, PROLOGUE + "\n".join(taken) + "\n" + EPILOGUE)
        if wrong:
            return wrong, len(taken), len(refused)
        bad = sorted(refused)
        for k in range(0, len(bad), 15):
            chunk = [lines[i] for i in bad[k:k + 15]]
            rc, err = self.mine(name + ".bad", PROLOGUE + "\n".join(chunk) + "\n" + EPILOGUE)
            got = {int(m.group(1)) - PROLOGUE.count("\n") - 1 for m in re.finditer(r"\.s:(\d+): ", err)}
            missed = [chunk[i] for i in range(len(chunk)) if i not in got]
            if missed:
                return f"{name}: as takes what clang refuses: {missed[:5]}", len(taken), len(refused)
        return None, len(taken), len(refused)


def text(path):
    """an object's .text, in hex, for a message"""
    try:
        with open(path, "rb") as f:
            b = f.read()
        shoff, = struct.unpack_from("<Q", b, 0x28)
        n, = struct.unpack_from("<H", b, 0x3c)
        stroff, = struct.unpack_from("<Q", b, shoff + 64 + 24)
        for i in range(n):
            name, typ, flags, _, off, size = struct.unpack_from("<IIQQQQ", b, shoff + 64 * i)
            nm = b[stroff + name:b.index(b"\0", stroff + name)]
            if nm == b".text":
                return b[off:off + size].hex(" ")
    except Exception as e:  # noqa: BLE001
        return f"({e})"
    return "(none)"


def corpus(qbe, d):
    """QBE's tests and cproc's, through the host's QBE: (name, source)"""
    out = []
    jobs = []
    for f in sorted(os.listdir(os.path.join(ROOT, "third_party", "qbe", "test"))):
        if f.endswith(".ssa"):
            jobs.append(("qbe-" + f[:-4], os.path.join(ROOT, "third_party", "qbe", "test", f)))
    for sub in ("", "constraint"):
        t = os.path.join(ROOT, "third_party", "cproc", "test", sub)
        for f in sorted(os.listdir(t)):
            if f.endswith(".qbe") and "+" not in f:
                jobs.append(("cproc-" + (sub + "-" if sub else "") + f[:-4], os.path.join(t, f)))

    def one(job):
        name, path = job
        rc, so, se = run([qbe, "-t", "amd64_sysv", path])
        return (name, lf(so).decode()) if rc == 0 else None

    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        for r in pool.map(one, jobs):
            if r is not None:
                out.append(r)
    return out


def check(asexe, qbe, cc, env, keep=None):
    d = keep or tempfile.mkdtemp(prefix="ascheck")
    os.makedirs(d, exist_ok=True)
    c = Check(os.path.abspath(asexe), cc, d, env)
    stats = []
    try:
        srcs = corpus(os.path.abspath(qbe), d)
        srcs += [(f"jump{i}", s) for i, s in enumerate(jumps())]
        srcs += [(f"data{i}", s) for i, s in enumerate(DATA)]
        with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
            for wrong in pool.map(lambda ns: c.compare(*ns), srcs):
                if wrong:
                    c.bad.append(wrong)
        stats.append(f"{len(srcs)} sources")
        lines = forms()
        chunks = [lines[i:i + 2000] for i in range(0, len(lines), 2000)]
        with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
            results = list(pool.map(lambda ic: c.formsfile(f"forms{ic[0]}", ic[1]), enumerate(chunks)))
        taken = refused = 0
        for wrong, t, r in results:
            taken += t
            refused += r
            if wrong:
                c.bad.append(wrong)
        stats.append(f"{taken} forms the same, {refused} refused by both")
    finally:
        if keep is None:
            shutil.rmtree(d, True)
    return c.bad, "as: " + ", ".join(stats)


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("--as", dest="asexe", required=True)
    a.add_argument("--qbe", required=True)
    a.add_argument("--cc", default=None, help="the clang to compare with (LLVM-MinGW's, as hosttest.py's)")
    a.add_argument("--keep", help="a directory to leave the sources and objects in")
    args = a.parse_args()
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import hosttest
    cc = args.cc or hosttest.defaulthostcc()
    env = dict(os.environ, PATH=hosttest.runtimepath(cc))
    bad, last = check(args.asexe, args.qbe, cc, env, args.keep)
    for b in bad:
        print(b[:1500])
    print(last)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
