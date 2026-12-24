#!/usr/bin/env python3
"""ascheck.py: as (cmd/as, built for the host with the sanitizers) against clang's assembler, for tools/hosttest.py.

    python tools/ascheck.py --as build/hearth/as.exe --qbe build/hearth/qbe.exe [--cc clang] [--keep DIR] [--machine M]

What as makes of a source must be what clang -c makes of it, byte for byte
(design.md D18): the whole object, its sections, symbols, relocations and
string table. For each machine, x86-64 and AArch64, the sources are

  corpus    QBE's own tests (third_party/qbe/test) and cproc's
            (third_party/cproc/test, its recorded QBE), each through the
            host's QBE for the machine, as cproc on Torch would hand them
            to as; and libc's own assembly (lib/libc/MACHINE/*.S) through
            clang's preprocessor
  forms     every form of every instruction as knows, generated: on
            x86-64 each with registers whose encodings differ (%rsp and
            %r12 need a SIB byte, %rbp and %r13 a displacement, %spl a REX
            prefix, %r8 and up REX's bits), every shape of memory operand,
            and immediates either side of each size's limits; on AArch64
            each with sp and zr where they're allowed and where they
            aren't, every addressing mode, and numbers either side of each
            field's limits and at the edges of what mov, add and the
            logical instructions can make of one
  jumps     x86-64's jumps either side of the short form's reach, forwards
            and back, with alignments between them that the jumps move;
            AArch64's branches at the edges of their reach, in sections
            and to symbols that settle them here or leave them to the linker
  data      the directives: sections and their flags, data with symbols
            in it, strings, fills, .comm, .type and .size, numeric labels;
            on AArch64 the mapping symbols ($x, $d) where code and data
            meet
  refused   (AArch64) sources both must refuse: branches out of reach
  kernel    the kernel's own assembly (kernel/MACHINE/*.S) through clang's
            preprocessor, and both machines' directives: assignments,
            .if, .rept and macros, as its entry.S has them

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
TARGET = {"x86_64": "x86_64-unknown-elf", "arm64": "aarch64-unknown-elf"}
QBETARGET = {"x86_64": "amd64_sysv", "arm64": "arm64"}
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
        for op in ["xadd", "cmpxchg"]:
            m = op + SUF[s]
            out += [f"{m} {a}, {b}" for a in reg(s)[:3] + reg(s)[-2:] for b in reg(s)[:3] + reg(s)[-2:]]
            out += [f"{m} {a}, {x}" for a in reg(s)[:3] + reg(s)[-1:] for x in MEM[::2]]
            out += [f"{op} {a}, {x}" for a in reg(s)[:1] for x in MEM[:2]]
    for m in ["fnstsw", "fnstcw", "fldcw", "fnstenv", "fldenv", "stmxcsr", "ldmxcsr"]:
        out += [f"{m} {x}" for x in MEM] + [f"{m} %ax", f"{m} %eax"]
    for m in ["push", "pop"]:
        out += [f"{m}q %{r}" for r in R64] + [f"{m}w %{r}" for r in R16] + [f"{m} %{r}" for r in R64[:3]]
        out += [f"{m}q {x}" for x in MEM] + [f"{m}w {x}" for x in MEM[::4]]
    out += [f"pushq ${i}" for i in IMM] + [f"pushw ${i}" for i in IMM[::3]]
    for m in ["call", "callq", "jmp", "jmpq"]:
        out += [f"{m} *%{r}" for r in R64] + [f"{m} *{x}" for x in MEM]
        out += [f"{m} sym", f"{m} sym+4", f"{m} sym@plt", f"{m} lsym"]
    for m in ["loop", "loope", "loopz", "loopne", "loopnz", "jrcxz", "jecxz"]:
        out += [f"{m} {t}" for t in ["sym", "sym+4", ".", "1f", "*%rax", "%rax"]]   # lsym: out of reach
    for c in CONDS:
        out += [f"set{c} %{r}" for r in R8] + [f"set{c} {x}" for x in MEM[::5]]
        for s in (2, 4, 8):
            out += [f"cmov{c}{SUF[s]} {a}, {b}" for a in reg(s)[:2] + MEM[:2] for b in reg(s)[-2:]]
            out += [f"cmov{c} {a}, {b}" for a in reg(s)[:1] for b in reg(s)[-1:]]
    out += ["ret", "retq", "ret $8", "retq $0x1234", "leave", "leaveq", "cbtw", "cwtl", "cltq", "cwtd", "cltd",
            "cqto", "nop", "hlt", "lock", "fnclex", "fnstsw %ax", "int3", "pause", "ud2", "endbr64", "mfence", "lfence", "sfence", "cpuid",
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
    # the kernel's (kernel/x86_64/*.S): control and segment registers, ports, the tables, and the rest
    out += [f"movq %cr{c}, %{r}" for c in "0234815" for r in ["rax", "r9"]]
    out += [f"movq %{r}, %cr{c}" for c in "0234815" for r in ["rdi", "r10"]] + ["movl %cr0, %eax", "movq $1, %cr0"]
    out += [f"mov{s} %{r}, %{g}" for g in ["ds", "es", "fs", "gs", "ss", "cs"]
            for s, r in [("w", "ax"), ("l", "eax"), ("q", "rax"), ("w", "r9w"), ("", "ax"), ("b", "al")]]
    out += [f"mov{s} %{g}, %{r}" for g in ["ds", "fs", "gs"] for s, r in [("w", "ax"), ("l", "eax"), ("q", "rax"),
                                                                         ("", "r9")]]
    out += ["movw %ax, (%rax)", "movw (%rax), %ds", "movw %ds, (%rbx)", "movl (%rax), %fs", "mov %ds, (%rbx)",
            "movl %fs, (%rax)", "movq (%rax), %fs", "movw %fs, (%rax)", "movq %fs, (%rax)"]
    out += [f"in{s} %dx, %{r}" for s, r in [("b", "al"), ("w", "ax"), ("l", "eax"), ("", "al"), ("q", "rax"),
                                             ("b", "bl")]]
    out += [f"in{s} ${p}, %{r}" for s, r in [("b", "al"), ("l", "eax")] for p in ["0x60", "0xcf", "255", "256"]]
    out += [f"out{s} %{r}, %dx" for s, r in [("b", "al"), ("w", "ax"), ("l", "eax"), ("", "eax"), ("b", "cl")]]
    out += [f"out{s} %{r}, ${p}" for s, r in [("b", "al"), ("w", "ax")] for p in ["0x80", "0", "256"]]
    out += [f"ltr {x}" for x in ["%di", "%r9w", "(%rax)", "%edi", "%rdi"]]
    for m in ["lgdt", "lidt", "invlpg", "fxsave", "fxrstor", "fxsave64", "fxrstor64"]:
        out += [f"{m} {x}" for x in MEM[::3] + ["sym(%rip)", "%rax"]]
    out += [f"{m} %{r}" for m in ["rdrand", "rdseed"] for r in ["rax", "eax", "r11", "ax", "al"]]
    out += ["cld", "cli", "sti", "fninit", "iretq", "iretl", "iret", "lretq", "pushfq", "popfq", "rdmsr", "wrmsr",
            "wbinvd", "swapgs", "sysretq", "rdtscp", "cli %eax"]
    return out


def jumps():
    """sources whose jumps are either side of the short form's reach"""
    srcs = []
    for n in (120, 125, 126, 127, 128, 129, 130, 250):
        for j in ("jmp", "jz", "jnz", "jl"):
            srcs.append(f"{j} 1f\n.fill {n},1,0x90\n1:\nret\n")
            srcs.append(f"1:\n.fill {n},1,0x90\n{j} 1b\nret\n")
    for n in (0, 120, 125, 126):    # loop has only the short form: within its reach
        srcs.append(f"loop 1f\n.fill {n + 1},1,0x90\n1:\nret\n")
        srcs.append(f"1:\n.fill {n},1,0x90\njrcxz 1b\nret\n")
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


# both machines': assignments, conditionals, .rept and macros (the kernel's entry.S has each), and LLVM's
# precedence and truth (-1 for a comparison, 1 for && || !)
DIRECTIVES = [
    ".data\nx = 3\n.byte x\nx = x + 1\n.byte x\n.byte (1 == 1), (2 > 1) && 3, (0 || 5), !0, !7, 1 < 2, 2 <= 1, 3 != 3\n"
    ".byte 1 + 2 == 3, 1 < 2 < 3, 5 > 4 >= 0, 1 | 2 == 3, 2 * 3 > 5 && 1, 0 || 0 && 1\ny = 5\n.globl z\nz = 7\n"
    ".set w, 9\n.equ v, w + 1\n.quad v, w\n",
    # a symbol set again is where it was last set among the symbols
    ".data\nx = 1\nfoo:\n.byte 0\nx = 3\nbar:\nx = 5\nbaz:\n.quad x\ny = 2\nq:\ny = 3\nr:\n",
    ".data\nvector = 0\n.rept 40\n.balign 4\n.if (vector == 8) || ((vector >= 10) && (vector <= 14)) || (vector == 17)\n"
    ".byte 0xaa\n.elseif vector == 20\n.byte 0xbb\n.else\n.byte vector\n.endif\n.quad lab\nvector = vector + 1\n.endr\n"
    "lab:\n.rept 2\n.rept 3\n.byte 1\n.endr\n.byte 2\n.endr\n.rept 0\n.byte 9\n.endr\n",
    ".data\n.macro TWO a, b=7\n.byte \\a, \\b\n.quad \\a + lab\\@\n.byte 1\\()2\n.byte \\@\n.endm\n"
    ".macro NEST x\nTWO \\x, \\x+1\n.byte \\@\n.endm\nTWO 1, 2\nTWO 3\nTWO (1+2), 4 + 5\nNEST 6\n"
    "lab0: lab1: lab2: lab3: lab4: lab5:\n.byte 0\n",
    ".data\n.ifdef nothere\n.byte 1\n.endif\n.ifndef nothere\n.byte 2\n.endif\nhere:\n.ifdef here\n.byte 3\n.else\n"
    ".byte 4\n.endif\n.if 0\n.if 1\n.byte 5\n.else\n.byte 6\n.endif\n.elseif 1\n.byte 7\n.endif\n",
]


AX = ["x0", "x1", "x17", "x29", "x30", "xzr", "sp", "fp", "lr"]
AW = ["w0", "w2", "w30", "wzr", "wsp"]
AFP = ["s0", "s31", "d1", "d30", "h2", "b3", "q4"]
AIMM = ["0", "1", "-1", "7", "31", "32", "63", "64", "255", "256", "-256", "-257", "4095", "4096", "-4096", "4097",
        "0x1000", "0xfff000", "0xfff001", "0x1000000", "-0xfff000", "65535", "65536", "0x123", "0x7fffffff",
        "0x80000000", "0xffffffff", "0x100000000", "-0x80000000", "sym", "lsym", ":lo12:sym", ":lo12:sym+8",
        ":tprel_hi12:sym", ":tprel_lo12:sym", ":tprel_lo12_nc:sym", ":got:sym", "1<<12", "(3*4)"]
ALOG = ["1", "2", "3", "0xff", "0xff00", "0x5555555555555555", "0xaaaaaaaa", "0xffff0000ffff0000", "0x7fffffff",
        "0x80000000", "0xfffffffe", "-2", "-1", "0", "0x0f0f0f0f0f0f0f0f", "0x00ff00ff00ff00ff", "0x1e",
        "0x7ffffffffffffffe", "0xffffffff00000000", "0x100000000", "12345", "0x8000000000000000", "0xfffffff0",
        "-0x100000000", "0xffffffff", "0x1ffffffff", "0x6666666666666666", "0x3333333333333333", "sym"]
AMOV = ALOG + ["0x10000", "0xffff", "0x12340000", "0x123400000000", "0x1234000000000000", "-0x10000", "-0x10001",
               "0x100000001", "-0x12340001", "0xffffffffffff1234", "0xffff1234ffffffff", "0x1234ffff", "-65536",
               "0xffff0000", "0xfffeffff", "-0xffff0001"]
AMEM = ["[x1]", "[sp]", "[x1, #8]", "[x1, #4]", "[x1, #2]", "[x1, #1]", "[x1, #-8]", "[x1, #-256]", "[x1, #-257]",
        "[x1, #255]", "[x1, #256]", "[x1, #4095]", "[x1, #4096]", "[x1, #8190]", "[x1, #16380]", "[x1, #32760]",
        "[x1, #32768]", "[x1, #65520]", "[x1, #65536]", "[x1, #-16]!", "[sp, #16]!", "[x1, #255]!", "[x1, #256]!",
        "[x1, x2]", "[x1, x2, lsl #4]", "[x1, x2, lsl #3]", "[x1, x2, lsl #2]", "[x1, x2, lsl #1]",
        "[x1, x2, lsl #0]", "[x1, w2, uxtw]", "[x1, w2, sxtw #2]", "[x1, w2, sxtw #3]", "[x1, w2, uxtw #0]",
        "[x1, x2, sxtx]", "[x1, x2, sxtx #1]", "[sp, xzr]", "[x1, :lo12:sym]", "[x1, #:lo12:sym+8]",
        "[x1, #:got_lo12:sym]", "[x1, :tprel_lo12_nc:sym]", "[x1, :tprel_lo12:sym]", "[x1, :gottprel_lo12:sym]",
        "[x1, 16]", "[w1]", "[xzr]", "[x1, #3*8]", "[x1], #8", "[sp], 16", "[x1], #-256", "[x1], #256",
        "[x1, x2, uxtw]", "[x1, w2]", "[x1, w2, lsl #2]", "[x1, sym]"]
APAIR = ["[x1]", "[sp, #16]", "[x1, #-512]", "[x1, #504]", "[x1, #512]", "[x1, #4]", "[x1, #8]", "[x1, #-256]",
         "[x1, #1008]", "[x1, #-1024]", "[x1, #-16]!", "[sp, #-1024]!", "[x1, #252]!", "[x1], #16", "[sp], 16",
         "[x1], #-8", "[x1], #-1024", "[x1, x2]", "[x1, :lo12:sym]"]
# the system registers the kernel names (kernel/arm64/*.S)
ASYSREGS = ["cntfrq_el0", "cnthctl_el2", "cntkctl_el1", "cntv_ctl_el0", "cntv_cval_el0", "cntvct_el0", "cntvoff_el2",
            "cpacr_el1", "cptr_el2", "ctr_el0", "CurrentEL", "daif", "dczid_el0", "elr_el1", "elr_el2", "esr_el1",
            "far_el1", "fpcr", "fpsr", "hcr_el2", "hstr_el2", "icc_bpr1_el1", "icc_ctlr_el1", "icc_eoir1_el1",
            "icc_iar1_el1", "icc_igrpen1_el1", "icc_pmr_el1", "icc_sgi1r_el1", "icc_sre_el1", "icc_sre_el2",
            "id_aa64isar0_el1", "id_aa64mmfr0_el1", "id_aa64pfr0_el1", "mair_el1", "mdcr_el2", "midr_el1",
            "mpidr_el1", "nzcv", "par_el1", "pmcr_el0", "sctlr_el1", "sp_el0", "spsel", "spsr_el1", "spsr_el2",
            "tcr_el1", "tpidr_el0", "tpidr_el1", "tpidrro_el0", "ttbr0_el1", "ttbr1_el1", "vbar_el1", "vmpidr_el2",
            "vpidr_el2"]
ACONDS = ["eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al", "nv"]


def a64forms():
    """AArch64's forms: lines, each one instruction"""
    out = []
    regs = AX + AW
    for op in ["add", "adds", "sub", "subs"]:
        for d in regs:
            for n in ["x1", "sp", "xzr", "w1", "wsp", "wzr"]:
                if (d[0] == "w") != (n[0] == "w"):
                    continue
                out += [f"{op} {d}, {n}, #{i}" for i in AIMM]
                out += [f"{op} {d}, {n}, {i}" for i in AIMM[:6]]
                out += [f"{op} {d}, {n}, #{i}, lsl #12" for i in AIMM[:16:3] + [":lo12:sym", ":tprel_hi12:sym"]]
                out += [f"{op} {d}, {n}, #{i}, lsl #0" for i in ["0", "4095", "4096", ":lo12:sym"]]
                out += [f"{op} {d}, {n}, {m}" for m in ["x2", "w2", "xzr", "wzr", "sp"]]
                out += [f"{op} {d}, {n}, {m}, {s}" for m in ["x2", "w2"]
                        for s in ["lsl #1", "lsl #4", "lsl #5", "lsl #31", "lsl #32", "lsl #63", "lsr #3", "asr #63",
                                  "ror #2", "uxtb", "uxth", "uxtw", "uxtx", "sxtb", "sxth", "sxtw", "sxtx",
                                  "sxtw #4", "uxtb #5", "uxtx #2", "lsl #0"]]
    for op in ["cmp", "cmn"]:
        for n in regs:
            out += [f"{op} {n}, #{i}" for i in AIMM]
            out += [f"{op} {n}, {m}" for m in ["x2", "w2", "xzr", "sp"]]
            out += [f"{op} {n}, {m}, {s}" for m in ["x2", "w2"] for s in ["lsl #3", "asr #2", "uxtw", "sxtw #2", "uxtx"]]
            out += [f"{op} {n}, #1, lsl #12"]
    for op in ["neg", "negs", "mvn"]:
        out += [f"{op} {d}, {m}" for d in regs for m in regs]
        out += [f"{op} {d}, {m}, {s}" for d in ["x0", "w0"] for m in ["x1", "w1"] for s in ["lsl #3", "asr #63", "ror #1", "lsr #32"]]
    for op in ["and", "orr", "eor", "ands", "bic", "orn", "eon", "bics"]:
        for d in ["x0", "w0", "sp", "wsp", "xzr", "x30"]:
            for n in ["x1", "w1", "xzr", "sp"]:
                out += [f"{op} {d}, {n}, #{i}" for i in ALOG]
                out += [f"{op} {d}, {n}, {m}" for m in ["x2", "w2", "xzr"]]
                out += [f"{op} {d}, {n}, {m}, {s}" for m in ["x2", "w2"]
                        for s in ["lsl #3", "lsr #31", "asr #32", "ror #63", "ror #5", "uxtw"]]
    out += [f"tst {n}, #{i}" for n in ["x0", "w0", "sp", "xzr"] for i in ALOG]
    out += [f"tst {n}, {m}" for n in ["x0", "w0"] for m in ["x1", "w1", "xzr"]]
    out += [f"tst x0, x1, {s}" for s in ["lsl #3", "ror #1"]]
    for d in regs:
        out += [f"mov {d}, #{i}" for i in AMOV]
        out += [f"mov {d}, {m}" for m in regs]
        out += [f"mov {d}, {i}" for i in AMOV[:4]]
    for op in ["movz", "movn", "movk"]:
        for d in ["x0", "w0", "xzr", "sp", "x30"]:
            out += [f"{op} {d}, #{i}" for i in ["0", "1", "0xffff", "0x10000", "-1", "sym", ":abs_g0:sym",
                                                ":abs_g0_nc:sym", ":abs_g1:sym", ":abs_g1_nc:sym",
                                                ":abs_g2:sym", ":abs_g2_nc:sym", ":abs_g3:sym", ":lo12:sym"]]
            out += [f"{op} {d}, #0x1234, lsl #{s}" for s in [0, 8, 16, 32, 48, 64]]
            out += [f"{op} {d}, #:abs_g1:sym, lsl #16"]
    for op in ["lsl", "lsr", "asr", "ror"]:
        for d, n in [("x0", "x1"), ("w0", "w1"), ("x0", "w1"), ("xzr", "x2"), ("x0", "sp")]:
            out += [f"{op} {d}, {n}, #{i}" for i in ["0", "1", "5", "31", "32", "63", "64", "-1"]]
            out += [f"{op} {d}, {n}, {m}" for m in ["x2", "w2", "xzr"]]
    for op in ["lslv", "lsrv", "asrv", "rorv", "udiv", "sdiv", "adc", "adcs", "sbc", "sbcs", "mul", "mneg", "smulh",
               "umulh", "smull", "umull", "smnegl", "umnegl"]:
        out += [f"{op} {d}, {n}, {m}" for d in ["x0", "w0", "xzr", "sp"] for n in ["x1", "w1", "xzr"]
                for m in ["x2", "w2", "wzr"]]
    for op in ["madd", "msub", "smaddl", "smsubl", "umaddl", "umsubl"]:
        out += [f"{op} {d}, {n}, {m}, {a}" for d in ["x0", "w0", "xzr"] for n in ["x1", "w1"] for m in ["x2", "w2"]
                for a in ["x3", "w3", "xzr"]]
    for op in ["ngc", "ngcs", "rbit", "rev16", "rev32", "rev", "rev64", "clz", "cls"]:
        out += [f"{op} {d}, {n}" for d in ["x0", "w0", "xzr", "sp"] for n in ["x1", "w1", "wzr"]]
    for op in ["sbfm", "bfm", "ubfm"]:
        out += [f"{op} {d}, {n}, #{r}, #{t}" for d, n in [("x0", "x1"), ("w0", "w1"), ("x0", "w1")]
                for r in ["0", "1", "31", "32", "63", "64"] for t in ["0", "7", "31", "32", "63"]]
    for op in ["sbfx", "bfxil", "ubfx", "sbfiz", "bfi", "ubfiz"]:
        out += [f"{op} {d}, {n}, #{l}, #{w}" for d, n in [("x0", "x1"), ("w0", "w1"), ("x0", "w1")]
                for l in ["0", "1", "8", "31", "32", "63"] for w in ["0", "1", "8", "24", "32", "33", "64"]]
    for op in ["sxtb", "sxth", "sxtw", "uxtb", "uxth", "uxtw"]:
        out += [f"{op} {d}, {n}" for d in ["x0", "w0", "xzr", "sp"] for n in ["w1", "x1", "wzr"]]
    out += [f"extr {d}, {n}, {m}, #{i}" for d, n, m in [("x0", "x1", "x2"), ("w0", "w1", "w2"), ("x0", "w1", "x2")]
            for i in ["0", "1", "31", "32", "63", "64"]]
    for op in ["csel", "csinc", "csinv", "csneg"]:
        out += [f"{op} {d}, {n}, {m}, {c}" for d, n, m in [("x0", "x1", "x2"), ("w0", "w1", "wzr"), ("x0", "w1", "x2"),
                                                            ("xzr", "x30", "xzr")] for c in ACONDS]
    for op in ["cset", "csetm"]:
        out += [f"{op} {d}, {c}" for d in ["x0", "w0", "xzr", "sp"] for c in ACONDS + ["xx"]]
    for op in ["cinc", "cinv", "cneg"]:
        out += [f"{op} {d}, {n}, {c}" for d, n in [("x0", "x1"), ("w0", "w1"), ("x0", "w1")] for c in ACONDS]
    for op in ["ccmp", "ccmn"]:
        out += [f"{op} {n}, {m}, #{f}, {c}" for n in ["x0", "w0", "sp"] for m in ["x1", "w1", "#0", "#31", "#32"]
                for f in ["0", "15", "16"] for c in ACONDS[::3]]
    for op in ["b", "bl"]:
        out += [f"{op} {t}" for t in ["lsym", "sym", "sym+4", "sym-8", "lsym+8", ".", ".+8", "1f", "#4", "x0"]]
    for c in ACONDS:
        out += [f"b.{c} {t}" for t in ["lsym", "sym", "sym+8"]] + [f"b{c} lsym", f"b{c} sym"]
    for op in ["cbz", "cbnz"]:
        out += [f"{op} {r}, {t}" for r in ["x0", "w0", "xzr", "wzr", "sp", "s0"] for t in ["lsym", "sym", "sym+4"]]
    for op in ["tbz", "tbnz"]:
        out += [f"{op} {r}, #{b}, {t}" for r in ["x0", "w0", "xzr"] for b in ["0", "3", "31", "32", "63", "64"]
                for t in ["lsym", "sym"]]
    for op in ["br", "blr", "ret"]:
        out += [f"{op} {r}" for r in ["x0", "x30", "xzr", "w0", "sp"]]
    out += ["ret"]
    for op in ["adr", "adrp"]:
        out += [f"{op} {r}, {t}" for r in ["x0", "x30", "w0", "sp"]
                for t in ["lsym", "sym", "sym+16", "sym-4", ":got:sym", ":lo12:sym", ":gottprel:sym", "#4"]]
    loads = ["ldr", "str", "ldrb", "strb", "ldrh", "strh", "ldrsb", "ldrsh", "ldrsw", "ldur", "stur", "ldurb",
             "sturb", "ldurh", "sturh", "ldursb", "ldursh", "ldursw"]
    for op in loads:
        out += [f"{op} {r}, {m}" for r in ["x0", "w0", "xzr", "wzr", "sp"] + AFP for m in AMEM]
    for op in ["ldr", "ldrsw", "ldrb"]:
        out += [f"{op} {r}, {t}" for r in ["x0", "w0", "s0", "d0", "q0", "b0", "h0"] for t in ["lsym", "sym", "sym+8"]]
    for op in ["ldp", "stp", "ldpsw", "ldnp", "stnp"]:
        out += [f"{op} {a}, {b}, {m}" for a, b in [("x0", "x1"), ("w0", "w1"), ("s0", "s1"), ("d0", "d1"),
                                                   ("q0", "q1"), ("x0", "w1"), ("xzr", "x30"), ("x29", "x30")]
                for m in APAIR]
    for op in ["ldxr", "ldaxr", "ldar", "stlr", "ldxrb", "ldxrh", "ldaxrb", "ldaxrh", "ldarb", "ldarh", "stlrb",
               "stlrh"]:
        out += [f"{op} {r}, {m}" for r in ["x0", "w0", "xzr"] for m in ["[x1]", "[sp]", "[x1, #0]", "[x1, #8]"]]
    for op in ["stxr", "stlxr", "stxrb", "stxrh", "stlxrb", "stlxrh"]:
        out += [f"{op} {s}, {r}, {m}" for s in ["w2", "x2"] for r in ["x0", "w0"] for m in ["[x1]", "[sp, #0]"]]
    fregs = [("s0", "s1", "s2"), ("d0", "d1", "d2"), ("s0", "d1", "d2"), ("h0", "h1", "h2"), ("d31", "d30", "d29")]
    for op in ["fadd", "fsub", "fmul", "fdiv", "fmax", "fmin", "fmaxnm", "fminnm", "fnmul"]:
        out += [f"{op} {d}, {n}, {m}" for d, n, m in fregs]
    for op in ["fabs", "fneg", "fsqrt", "frintn", "frintp", "frintm", "frintz", "frinta", "frintx", "frinti"]:
        out += [f"{op} {d}, {n}" for d, n, _ in fregs]
    for op in ["fmadd", "fmsub", "fnmadd", "fnmsub"]:
        out += [f"{op} {d}, {n}, {m}, {a}" for d, n, m in fregs for a in ["s3", "d3"]]
    for op in ["fcmp", "fcmpe"]:
        out += [f"{op} {d}, {n}" for d, n, _ in fregs] + [f"{op} {r}, #{z}" for r in ["s0", "d1", "x0"]
                                                         for z in ["0.0", "0", "1.0", "-0.0", "0e0"]]
    out += [f"fcsel {d}, {n}, {m}, {c}" for d, n, m in fregs for c in ACONDS[::4]]
    out += [f"fcvt {d}, {n}" for d in ["s0", "d0", "h0", "x0", "q0"] for n in ["s1", "d1", "h1", "w1"]]
    for op in ["fcvtzs", "fcvtzu", "fcvtns", "fcvtnu", "fcvtas", "fcvtau", "fcvtps", "fcvtpu", "fcvtms", "fcvtmu"]:
        out += [f"{op} {d}, {n}" for d in ["w0", "x0", "xzr", "s0"] for n in ["s1", "d1", "h1", "w1"]]
    for op in ["scvtf", "ucvtf"]:
        out += [f"{op} {d}, {n}" for d in ["s0", "d0", "h0", "x0"] for n in ["w1", "x1", "wzr", "s1"]]
    out += [f"fmov {d}, {n}" for d in ["s0", "d0", "w0", "x0", "h0", "xzr"] for n in ["s1", "d1", "w1", "x1", "wzr",
                                                                                   "xzr", "h1"]]
    out += [f"fmov {d}, #{f}" for d in ["s0", "d0", "x0"]
            for f in ["1.0", "1", "-1", "2", "0.5", "0.125", "-0.125", "31", "32", "31.0", "0.1", "1.5", "1.0625",
                      "15.5", "16.0", "17.0", "0.0", "3.75", "1e1", "1.25e-1", "0x10", "-2.5", "100"]]
    out += ["nop", "yield", "wfe", "wfi", "sev", "sevl", "clrex", "nop x0"]
    out += [f"hint #{i}" for i in ["0", "34", "127", "128"]]
    for op in ["brk", "svc", "hvc", "smc", "udf"]:
        out += [f"{op} #{i}" for i in ["0", "1", "0x1000", "65535", "65536"]]
    for op in ["dmb", "dsb"]:
        out += [f"{op} {o}" for o in ["sy", "ish", "ishld", "ishst", "ld", "st", "osh", "nsh", "#0", "#15", "#16"]]
    out += ["isb", "isb sy", "isb #15", "isb #3", "isb ish"]
    out += [f"mrs {r}, {s}" for r in ["x0", "w0", "xzr"] for s in ["tpidr_el0", "TPIDR_EL0", "tpidrro_el0", "nzcv",
                                                                     "fpcr", "fpsr", "cntvct_el0", "cntfrq_el0",
                                                                     "ctr_el0", "dczid_el0", "s3_3_c13_c0_2",
                                                                     "s3_0_c15_c2_0", "s1_0_c0_c0_0", "frob"]]
    out += [f"msr {s}, {r}" for r in ["x0", "w0"] for s in ["tpidr_el0", "nzcv", "fpcr", "fpsr", "s3_3_c13_c0_2"]]
    # the kernel's: each register both ways (some may only be read, some only written), PSTATE's fields, the
    # SYS aliases with a register and without, and ldr's =value, a mov or the section's pool
    out += [f"mrs x3, {s}" for s in ASYSREGS] + [f"msr {s}, x5" for s in ASYSREGS]
    out += [f"msr {f}, {i}" for f in ["daifset", "daifclr", "spsel", "DAIFSet", "pan"] for i in ["#0", "#2", "#0xf",
                                                                                                "#16", "x1", "-1"]]
    out += [f"{op} {n}" + r for op, ns in [("tlbi", "vmalle1 vmalle1is aside1 aside1is vaae1 vaae1is vale1 vale1is "
                                                    "vae1 vae1is vaale1 vaale1is alle1"),
                                         ("dc", "civac cvac cvau ivac zva cisw csw isw"),
                                         ("ic", "iallu ialluis ivau"), ("at", "s1e1r s1e1w s1e0r s1e0w")]
            for n in ns.split() for r in ["", ", x7", ", xzr", ", w7"]]
    out += ["eret", "eret x0", "hlt #0", "hlt #0xf000", "hlt #65536"]
    out += [f"ldr {r}, ={v}" for r in ["x1", "w2", "wzr", "sp", "s0"]
            for v in ["0", "1", "0x10000", "0xffff0000", "0x12345", "0xffff000000000000", "0x100000000", "-1",
                      "-65536", "-0x80000000", "-0x80000001", "0xffffffff", "lsym", "sym", "sym + 8", "(1 << 32)"]]
    out += ["ldrsw x0, =5"]
    out += ["ADD X0, X1, #4", "Mov W0, WZR", "LDR x0, [SP, #8]", "B.EQ lsym", "frob x0", "add x0", "add x0, x1, x2, x3, x4"]
    return out


def a64branches():
    """branches either side of their reach, and to symbols the linker settles"""
    srcs = []
    for op, fwd, back in A64REACH:
        srcs.append(f"{op} 1f\n.fill {fwd - 4},1,0\n1: .byte 0\n")
        srcs.append(f"1: .fill {back},1,0\n{op} 1b\nret\n")
    srcs.append(".globl g\ng: b g\nbl g\nb.eq g\ncbz x0, g\nb h\nh: bl h\ntbz x0, #3, g\nadr x0, g\nldr x1, g\n"
                "adr x2, h\nldr w3, h\n")
    srcs.append("b .Lo\nbl .Lo\nb.ne .Lo\n.section .text.other,\"ax\",@progbits\n.Lo: ret\nlo: b .Lback\nbl lo2\n"
                "lo2: ret\nadrp x0, .Lback\nadd x0, x0, :lo12:.Lback\n.text\n.Lback: bl lo\nb.eq lo\nret\n")
    srcs.append(".text\nadrp x0, .Ld\nadd x0, x0, :lo12:.Ld\nldr x1, [x0, :lo12:.Ld+8]\nadrp x2, :got:ext\n"
                "ldr x2, [x2, :got_lo12:ext]\nadrp x3, :got:loc\nldr x3, [x3, #:got_lo12:loc]\nadrp x4, ld2\n"
                "ldr w4, [x4, :lo12:ld2]\nldrb w5, [x4, :lo12:ld2+1]\nldrh w5, [x4, :lo12:ld2+2]\n"
                "ldr q0, [x4, :lo12:ld2]\nldr d0, [x4, #:lo12:ld2]\nstr s0, [x4, :lo12:ld2]\nldr x6, .Ld\n"
                ".data\n.Ld: .quad 1, 2\nloc: .quad 3\nld2: .quad 4\n")
    srcs.append("mrs x0, tpidr_el0\nadd x0, x0, #:tprel_hi12:tv, lsl #12\nadd x0, x0, #:tprel_lo12_nc:tv\n"
                "add x1, x0, :tprel_lo12:tv\nldr x1, [x0, :tprel_lo12_nc:tv]\nldrb w1, [x0, :tprel_lo12:tv]\n"
                "adrp x2, :gottprel:ie\nldr x2, [x2, :gottprel_lo12:ie]\n"
                ".section .tbss,\"awT\",@nobits\n.p2align 3\ntv: .zero 8\n")
    srcs.append("movz x0, #:abs_g3:sym\nmovk x0, #:abs_g2_nc:sym\nmovk x0, #:abs_g1_nc:sym\nmovk x0, #:abs_g0_nc:sym\n"
                "movz w1, #:abs_g1:sym\nmovk w1, #:abs_g0_nc:sym\nmovz x2, #:abs_g0:lsym2\nmovz x2, #:abs_g2:sym+8\n"
                ".data\nlsym2: .quad 0\n")
    return srcs


A64DATA = [
    ".data\n.byte 1, 2, 255, -1, -128\n.hword 65535, -32768\n.short 1\n.word 0xffffffff, -1\n.int 2\n"
    ".quad -1, 0x7fffffffffffffff\n.xword 5\n.dword 6\n",
    ".data\nx: .quad ext+8, x, y-4, .Lt\n.word ext, x+3\n.hword ext\n.Lt: .quad y-x, .-x\ny: .word x-y\n"
    ".word ext-.\n.quad ext-.\n.hword ext-.\n.globl y\n",
    ".section .rodata\n.Ls: .ascii \"a\\n\\t\\\\\\\"\\001\\x41\\0\\177z\"\n.asciz \"hi\", \"there\"\n.string \"x\"\n",
    ".bss\n.balign 16\nb1: .fill 100,1,0\n.zero 7\n.skip 3\n.space 2\nb2:\n.comm c1,8,8\n.comm c2,100,32\n.comm c3,4\n",
    ".text\n.globl f\nf: ret\n.type f, %function\n.size f, .-f\n.data\no: .quad 1\n.type o, @object\n.size o, 8\n",
    ".section .tdata,\"awT\",@progbits\nt1: .quad 1\n.section .tbss,\"awT\",@nobits\nt2: .zero 8\n",
    ".section .note.GNU-stack,\"\",@progbits\n.section .init_array,\"aw\"\n.quad f\n.section .data.rel,\"aw\",@progbits\n"
    ".quad .Lq\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.Lq: .asciz \"merge\"\n.Lq2: .asciz \"two\"\n"
    ".data\n.quad .Lq2, .Lq2+1\n",
    "1: .byte 1\n2: .byte 2\n.balign 4\n.quad 1b, 2b, 1f\n1: .quad 1b\n2: b 2b\nb 1b\nb 1f\n1: ret\n",
    ".text\n.p2align 4\nret\n.p2align 4,,7\nret\n.p2align 4,,15\nret\n.balign 8, 0xcc\n.byte 1\n.align 4\nret\n"
    ".byte 1\n.balign 8\nnop\n.byte 1, 2\n.p2align 3\nret\n.data\n.byte 1\n.balign 4\n.byte 2\n.p2align 3,0x5a\n.byte 3\n"
    ".align 3\n.byte 4\n",
    ".text\n.globl \"quoted name\"\n\"quoted name\": ret\nbl \"quoted name\"\nadrp x0, \".Lfp0\"\n"
    ".section .rodata\n\".Lfp0\": .word 1 /* comment */\n// a comment\n.data ; .byte 1 ; .byte 2\n",
    ".data\n.quad 4294967296>>32, 3*4+1, (1<<20)|1, 7&3, 6^2, 100/7, ~0, -(-5), 'a'\n",
    # labels named as registers are (musl's B1): adr's and adrp's take them as labels; and a section's first
    # instruction naming a label, which comes after its $x in the symbol table
    ".text\nb fwd\n.data\nfwd: .word 1\n",
    ".text\nadrp x2, B1\nadd x2, x2, #:lo12:B1\nadr x3, x16\nadrp x4, :got:d1\n.data\nB1: .word 1\nx16: .word 2\n",
    ".text\n.globl w\n.weak w\nbl w\n.hidden hid\n.globl hid\nhid: ret\n.local loc\nloc: ret\nadr x0, loc\n",
    # ldr's =value: the pools at their sections' ends, in the order each was first used, an entry met again
    # (a number at its size, a symbol alone) loaded from where it is
    ".text\nf: ldr x4, =0x0060000000000701\nldr x9, =0x4400ff\nldr x9, =0xb5103510\nldr w9, =0xb5103510\n"
    "ldr x9, =0xb5103510\nldr x10, =ext\nldr x9, =ext + 16\nldr x9, =ext + 16\nldr x9, =f\nldr x9, =f\n"
    "ldr w9, =f\nldr x0, =ext - .\nldr x0, =1f\n1: ret\n.data\nd: .quad 1\n"
    ".section .text.other,\"ax\"\ng: ldr x0, =d\nldr w0, =0x777777\nret\n.text\nldr x2, =0x123456789\nnop\n",
    # .ltorg puts out what's owed, and what's been put out is still loaded from where it is; a name a pooled value
    # is the first to name comes in the symbol table where it's next named, or where the pool is put out
    ".text\nf: ldr x0, =0x123456789\nldr w1, =0x12345\nldr x2, =ext\n.ltorg\nldr x0, =0x123456789\nldr x3, =ext\n"
    "nop\n.pool\n.data\n.ltorg\n.byte 1\n.text\nldr x0, =0x123456789\nret\n",
    ".text\nldr x0, =late1\nldr x1, =late2 + 8\nldr x2, =early\nnop\n.data\nearly: .quad 0\nlate2: .quad 1\n"
    ".bss\nlate1: .zero 8\nlate3: .zero 8\n",
    ".text\nldr x0, =e1\nldr x1, =e2\nbl e2\n.globl e1\nnop\n",
    ".text\nldr x0, =a - b\nldr x0, =c\n.ltorg\nb c\n.data\nb: .quad 1\na: .quad 2\nc: .quad 3\n",
    ".text\nnop\n.quad 1\nnop\n.data\n.quad 2\nnop\n.word 3\n.text\n.word 4\nret\n.section .text.empty,\"ax\",@progbits\n"
    ".section .text.d,\"ax\",@progbits\n.byte 1\n.section .text.c,\"ax\",@progbits\nnop\n.bss\n.zero 4\n"
    ".section .tbss,\"awT\",@nobits\n.zero 4\n.section .rodata\n.Lr: .asciz \"\"\n.text\n.fill 0\n.ascii \"\"\nnop\n",
    ".text\n.balign 16\n.globl f\nf:\n\thint\t#34\n\tstp\tx29, x30, [sp, -16]!\n\tmov\tx29, sp\n\tldp\tx29, x30, [sp], 16\n"
    "\tret\n.type f, @function\n.size f, .-f\n/* end function f */\n\n.section .rodata\n.p2align 3\n.Lfp0:\n\t.int 0\n"
    "\t.int 1072693248 /* 1.000000 */\n\n.section .note.GNU-stack,\"\",@progbits\n",
]

# a branch's or a literal's reach: the farthest forward, and back, in bytes
A64REACH = [("b.eq", 1048572, 1048576), ("bne", 1048572, 1048576), ("cbz x0,", 1048572, 1048576),
            ("cbnz w1,", 1048572, 1048576), ("ldr x0,", 1048572, 1048576), ("ldrsw x0,", 1048572, 1048576),
            ("adr x0,", 1048575, 1048576), ("tbz x0, #1,", 32764, 32768), ("tbnz w0, #31,", 32764, 32768)]

A64REFUSE = [f"{op} 1f\n.fill {fwd},1,0\n1: .byte 0\n" for op, fwd, back in A64REACH] + \
    [f"1: .fill {back + 4},1,0\n{op} 1b\nret\n" for op, fwd, back in A64REACH] + [
    "cbz x0, 1f\n.byte 1\n1: ret\n",
    "b .Lnowhere\n",
    "b 1f\n",
    ".byte ext\n",
    "b #6\n",
    "adrp x0, #4\n",
]


def run(cmd, data=None, timeout=60):
    p = subprocess.run(cmd, input=data, capture_output=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr


class Check:
    def __init__(self, asexe, cc, d, env, machine):
        self.asexe = asexe
        self.cc = cc
        self.d = d
        self.env = env
        self.machine = machine
        self.bad = []
        self.n = 0

    def path(self, name):
        return os.path.join(self.d, self.machine + "-" + name)

    def clang(self, src, name):
        with open(self.path(name + ".s"), "wb") as f:
            f.write(src.encode())
        p = subprocess.run([self.cc, "--target=" + TARGET[self.machine], "-c", "-o", self.path(name + ".ref.o"),
                            self.path(name + ".s")], capture_output=True, timeout=120)
        return p.returncode, p.stderr.decode("utf-8", "replace")

    def mine(self, name, src=None):
        if src is not None:
            with open(self.path(name + ".s"), "wb") as f:
                f.write(src.encode())
        p = subprocess.run([self.asexe, "-t", self.machine, "-o", self.path(name + ".o"), self.path(name + ".s")],
                           capture_output=True, timeout=120, env=self.env)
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
            return f"{self.machine} {name}: clang refuses it: {err[:600]}"
        rc, err = self.mine(name)
        if rc != 0:
            return f"{self.machine} {name}: as refuses what clang takes: {err[:600]}"
        if self.same(name):
            return None
        return f"{self.machine} {name}: differs from clang's" + self.firstdiff(name, src)

    def refuse(self, name, src):
        """a source both must refuse: a problem's description, or None"""
        rc, err = self.clang(src, name)
        if rc == 0:
            return f"{self.machine} {name}: clang takes it"
        rc, err = self.mine(name, src)
        if rc == 0:
            return f"{self.machine} {name}: as takes what clang refuses"
        return None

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
        # clang says some errors only once the lines it can't read are gone (a relocation it can't make), so it's
        # asked again with the rest until it takes them all
        refused = {}     # a line's index: the round clang refused it in
        for rnd in range(4):
            keep = [i for i in range(len(lines)) if i not in refused]
            rc, err = self.clang(PROLOGUE + "\n".join(lines[i] for i in keep) + "\n" + EPILOGUE, name)
            if rc == 0:
                break
            for m in re.finditer(r"\.s:(\d+):\d+: error", err):
                refused.setdefault(keep[int(m.group(1)) - PROLOGUE.count("\n") - 1], rnd)
        taken = [l for i, l in enumerate(lines) if i not in refused]
        wrong = self.compare(name, PROLOGUE + "\n".join(taken) + "\n" + EPILOGUE)
        if wrong:
            return wrong, len(taken), len(refused)
        # as too stops at what it can't read before it says what's undefined: each round's lines on their own
        chunks = []
        for rnd in sorted(set(refused.values())):
            bad = sorted(i for i, r in refused.items() if r == rnd)
            chunks += [bad[k:k + 15] for k in range(0, len(bad), 15)]
        for idx in chunks:
            chunk = [lines[i] for i in idx]
            rc, err = self.mine(name + ".bad", PROLOGUE + "\n".join(chunk) + "\n" + EPILOGUE)
            got = {int(m.group(1)) - PROLOGUE.count("\n") - 1 for m in re.finditer(r"\.s:(\d+): ", err)}
            missed = [chunk[i] for i in range(len(chunk)) if i not in got]
            if missed:
                return f"{self.machine} {name}: as takes what clang refuses: {missed[:5]}", len(taken), len(refused)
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


def corpus(qbe, machine):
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
        rc, so, se = run([qbe, "-t", QBETARGET[machine], path])
        return (name, lf(so).decode()) if rc == 0 else None

    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        for r in pool.map(one, jobs):
            if r is not None:
                out.append(r)
    return out


def libcsources(cc, machine):
    """libc's own assembly (lib/libc/MACHINE/*.S) through clang's preprocessor: (name, source)"""
    out = []
    d = os.path.join(ROOT, "lib", "libc", machine)
    for f in sorted(os.listdir(d)):
        if f.endswith(".S"):
            rc, so, se = run([cc, "--target=" + TARGET[machine], "-E", "-P", "-x", "assembler-with-cpp",
                              os.path.join(d, f)])
            if rc != 0:
                raise SystemExit(f"ascheck: clang -E {f}: {se.decode(errors='replace')}")
            out.append(("libc-" + f[:-2], lf(so).decode()))
    return out


def kernelsources(cc, machine):
    """the kernel's own assembly (kernel/MACHINE/*.S) through clang's preprocessor, as the build has it: (name, source)"""
    out = []
    d = os.path.join(ROOT, "kernel", machine)
    for f in sorted(os.listdir(d)):
        if f.endswith(".S"):
            rc, so, se = run([cc, "--target=" + TARGET[machine], "-E", "-P", "-x", "assembler-with-cpp",
                              "-I" + os.path.join(ROOT, "kernel", "include"), "-I" + d, os.path.join(d, f)])
            if rc != 0:
                raise SystemExit(f"ascheck: clang -E {f}: {se.decode(errors='replace')}")
            out.append(("kernel-" + f[:-2], lf(so).decode()))
    return out


def checkone(c, qbe, machine):
    """one machine's sources and forms: what's said of them"""
    if machine == "x86_64":
        srcs = corpus(qbe, machine) + libcsources(c.cc, machine) + kernelsources(c.cc, machine)
        srcs += [(f"jump{i}", s) for i, s in enumerate(jumps())]
        srcs += [(f"data{i}", s) for i, s in enumerate(DATA)]
        lines, refuse = forms(), []
    else:
        srcs = corpus(qbe, machine) + libcsources(c.cc, machine) + kernelsources(c.cc, machine)
        srcs += [(f"branch{i}", s) for i, s in enumerate(a64branches())]
        srcs += [(f"data{i}", s) for i, s in enumerate(A64DATA)]
        lines, refuse = a64forms(), A64REFUSE
    srcs += [(f"directive{i}", s) for i, s in enumerate(DIRECTIVES)]
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        for wrong in pool.map(lambda ns: c.compare(*ns), srcs):
            if wrong:
                c.bad.append(wrong)
        for wrong in pool.map(lambda ns: c.refuse(*ns), [(f"refuse{i}", s) for i, s in enumerate(refuse)]):
            if wrong:
                c.bad.append(wrong)
    chunks = [lines[i:i + 2000] for i in range(0, len(lines), 2000)]
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        results = list(pool.map(lambda ic: c.formsfile(f"forms{ic[0]}", ic[1]), enumerate(chunks)))
    taken = refused = 0
    for wrong, t, r in results:
        taken += t
        refused += r
        if wrong:
            c.bad.append(wrong)
    said = f"{len(srcs)} sources, {taken} forms the same, {refused} refused by both"
    if refuse:
        said += f", {len(refuse)} sources refused by both"
    return f"{machine}: {said}"


def check(asexe, qbe, cc, env, keep=None, machines=("x86_64", "arm64")):
    d = keep or tempfile.mkdtemp(prefix="ascheck")
    os.makedirs(d, exist_ok=True)
    bad, stats = [], []
    try:
        for machine in machines:
            c = Check(os.path.abspath(asexe), cc, d, env, machine)
            stats.append(checkone(c, os.path.abspath(qbe), machine))
            bad += c.bad
    finally:
        if keep is None:
            shutil.rmtree(d, True)
    return bad, "as: " + "; ".join(stats)


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("--as", dest="asexe", required=True)
    a.add_argument("--qbe", required=True)
    a.add_argument("--cc", default=None, help="the clang to compare with (LLVM-MinGW's, as hosttest.py's)")
    a.add_argument("--keep", help="a directory to leave the sources and objects in")
    a.add_argument("--machine", choices=["x86_64", "arm64"], help="only this machine's")
    args = a.parse_args()
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import hosttest
    cc = args.cc or hosttest.defaulthostcc()
    env = dict(os.environ, PATH=hosttest.runtimepath(cc))
    bad, last = check(args.asexe, args.qbe, cc, env, args.keep, (args.machine,) if args.machine else ("x86_64", "arm64"))
    for b in bad:
        print(b[:1500])
    print(last)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
