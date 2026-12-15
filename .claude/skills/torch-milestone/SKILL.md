---
name: torch-milestone
description: How to implement the next piece of a Torch roadmap milestone (N0-N14) so it counts as done. Use when asked to continue, implement, or start a milestone or a feature of the OS, or to decide what to build next.
---

# Working a milestone

## 1. Find where things stand

1. `docs/log.md`, last entry: what is built, what is owed, what was learned.
2. `docs/roadmap.md`: the milestone's bullets and its "Done when".
3. The documents the bullets point at (`kernel.md`, `files.md`, `abi.md`, `platforms.md`, `storage.md`,
   `network.md`, `graphics.md`, `userland.md`), and any decision they cite in `design.md` (D1–D16).
4. `original docs/` when the roadmap says "what Flare's M-something did": the behaviour and the test sessions there are
   the specification for the native version.
5. `mingw32-make test-all` must be green before you start. If it isn't, that comes first.
6. Commit the changes with an informative and relevant commit message.

## 2. Build it in slices that boot

One bullet, or part of one, at a time. Each slice ends with the kernel booting, its new behaviour visible in a test,
and every earlier test still passing. Never leave the tree unable to boot between slices.

For each slice:

- **Where it goes.** Portable logic in `kernel/port/`; registers, ports and page-table bits in `kernel/x86_64/` behind
  `archfns.h`; one file per driver in `kernel/drivers/`. Use the vocabulary and file names in `docs/kernel.md`
  ("Source layout") so the documents stay a map of the code.
- **Hardware facts** (register layouts, bit meanings, protocol structures): take them from a specification or from the
  header in `third_party/`, not from memory, and name the source in a comment. When unsure of a detail, check it in
  QEMU with the debugger rather than guessing.
- **Failure is an answer** (design.md, principle 5): every allocation can fail, every table has a limit that fails
  cleanly, and a test reaches it.
- **A test with the code**, not after: a transcript case, or a `kerneltest()` branch while there are no processes
  (the `torch-build` skill says how).
- **Budget**: `mingw32-make budget` after anything large.

## 3. When the doc and the code disagree

The docs lead. If the design is wrong or silent, change the doc in the same piece of work: a decision in
`docs/design.md` (edit the D-number, or add one, with what was considered and why), a detail in the document that owns
it. Don't leave the code quietly different. Decisions that are the owner's to make (the open questions in design.md
§7, anything that touches real hardware, a licence, a new third-party library) are asked, not assumed.

## 4. Done means

- `mingw32-make test-all` passes (BIOS and UEFI), and `mingw32-make test-vbox` (VirtualBox, BIOS and EFI); a case
  VirtualBox skips says why, and a failure only there is a real bug until shown otherwise.
- The milestone's "Done when" is met, or `docs/log.md` says exactly which part isn't and why.
- `mingw32-make budget` is within budget.
- Manual pages for anything a user can now type or open (`root/sys/man/`, from N3 on).
- The user's guide (`docs/userguide/users guide.md`) tells the truth about what's built now: every program, device,
  file or behaviour a user meets that this work added or changed is in the section it belongs to, and everything the
  guide called *not yet* (its section 6 list, section 17's "What it doesn't have yet", the rc table) that's now
  built is rewritten as built. A session shown there is quoted from a transcript: add the commands to a
  `tests/cases/guide_*` case (one per section's subject; a new one if none fits), record it, copy the lines with
  `<!-- transcript: CASE -->` before the block. Output that varies run to run stays out of the case; such a block is
  marked `<!-- unchecked: why -->`. Write for both readers: plain words first, then a **From Linux** box where a
  Linux habit misleads. `mingw32-make guide` passes (section 19 of the guide says what it checks).
- An entry in `docs/log.md`: what was done, what was found, what moved. Short, factual, dated. Things that cost time
  to discover go in the "found" part so the next session doesn't pay again.
- New commands or workflow changes are reflected in `CLAUDE.md` and the skills in `.claude/skills/`.

## 5. Things not to do

- Don't re-record a failing transcript to make it pass.
- Don't add a system call, a decision or a third-party library without recording it in `design.md`.
- Don't write to real disks, sticks or phones, or change VM configuration outside `build/`; real hardware steps
  (`docs/bringup.md`) are run by the owner.
- Don't commit unless asked.
