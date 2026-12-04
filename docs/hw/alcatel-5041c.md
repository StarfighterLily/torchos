# Torch on the Alcatel 5041C — hardware survey and entry-path verdict

Per-machine log for the Alcatel 5041C (TCL "U50A_ATT", AT&T), surveyed 2026-12-04 over ADB and mtkclient. The raw
survey files (getprop, cpuinfo, interrupts, partition map, device tree, mtkclient dumps) live outside the repo in
`hw/alcatel-5041c/` (git-ignored); `hw/alcatel-5041c/summary.md` is the digest. This file records what the survey
means for Torch and the verdict on the 64-bit entry path. Nothing has been written to the phone.

## Hardware (from hw/alcatel-5041c/summary.md)

| Item | Finding |
|---|---|
| SoC | MediaTek MT6739WM, 4× Cortex-A53 (part 0xd03), one cluster, up to 1.105 GHz — ARMv8-A, 64-bit capable |
| RAM | ~1.9 GB visible of 2 GB |
| GIC | GICv3 (GIC-500): distributor 0x0c000000, redistributors from 0x0c400000 |
| Timer | ARM arch timer (PPIs 29/30); MTK sys_timer at 0x10017000 |
| PSCI | Present, method SMC, `arm,psci-0.2` |
| UART | `apuart0` 0x11002000 (`ttyMT0`); `apuart1` 0x11003000 (MTK UART) |
| Display | 480×854 @ 240 dpi; MIPI DSI 0x14012000, display pipeline at 0x14000000; `mtkfb` exists, fb address unreadable without root |
| USB | MUSB (OTG) at 0x11200000 |
| Storage | 15 GB eMMC, GPT (lk/lk2, boot, recovery, tee1/tee2, …); `preloader_a/b` in boot0/boot1 hardware partitions |
| Bootloader | U8MAD0D0CT00; locked (`flash.locked=1`), verified boot green, `efuse_status=1`; `sys.oem_unlock_allowed=1` |
| mtkclient | Reaches BROM (both volume keys + plug; USB 0E8D:0003). Read-only dumps work; secure-boot fuses blown — gate on writing, not reading. Can execute a payload. |

## Boot chain (read-only BROM dump, hw/alcatel-5041c/dump/)

- `boot.img`: standard Android boot image — kernel 0x40008000, ramdisk 0x45000000, tags 0x44000000.
- Kernel inside `boot.img` is a **32-bit ARM zImage** (zImage magic, ARM32 vector words). The stock chain enters the kernel in AArch32.
- `lk.bin`/`lk2.bin` start with an ARM32 exception vector table → **LK is AArch32.**
- `tee1.bin` is ARM Trusted Firmware (embedded name `"atf"`) → **the only 64-bit component, at EL3.**
- The appended board DTB (`dump/board.dtb`) matches Torch's existing arm64 target: CPUs `arm,cortex-a53` with `enable-method "psci"` (`arm,psci-0.2`, SMC), `arm,armv8-timer`, `arm,gic-v3` (GICv3, redistributor 0x0c400000). These are the same mechanisms Torch's arm64 port already drives on QEMU `virt`.

## 64-bit entry path verdict: NOT viable

The gating problem is purely the handoff *state*, not the hardware. The entire stock chain above ATF runs AArch32
(LK and kernel both 32-bit). Whether lower exception levels can run AArch64 is controlled by ATF (EL3) via
`SCR_EL3.RW` and the BL33 entry SPSR — and ATF is signed with the secure-boot fuses blown, so it cannot be modified.
A Torch arm64 `Image` dropped into `boot.img` would be entered in AArch32 by LK and would not run.

Each candidate path:

| Candidate | Verdict | Reason |
|---|---|---|
| Android `boot.img` via `fastboot boot` (Torch's Linux boot protocol, `head.S`) | Not viable | LK (AArch32) loads/jumps to the kernel; `SCR_EL3.RW = 0` locks Non-secure EL1 to AArch32; a 64-bit Image entered in AArch32 crashes. |
| mtkclient BROM-executed payload | Unproven / likely not viable | mtkclient can execute a payload, but there's no evidence it establishes an AArch64 Non-secure EL1 context; `SCR_EL3` is writable only from EL3 (signed ATF). Needs investigation before any write. |
| Modify ATF to set `SCR_EL3.RW = 1` | Not viable | ATF (`tee1.bin`) is signed; fuses blown block flashing. |

**So: no writable 64-bit entry path exists on this device.** The silicon is 64-bit capable and matches Torch's arm64
port (PSCI, GICv3, armv8-timer), but the boot ROM chain locks Non-secure EL1 into AArch32 behind signed, fused ATF.
Once a 64-bit entry existed, the SoC bring-up would not start from zero — but getting that entry is a boot-bring-up
question blocked at the architectural level, not an unlock question.

## Additional blockers (platforms.md places the phone at Tier 3; bringup.md §"The phone")

- No mainline Linux device tree for this model — the vendor DTB exists (32-bit kernel's tree) but mainline support is what lets Torch drive clocks/regulators/power domains, display, touch, USB.
- No serial port; SELinux blocks dmesg, /proc/cmdline, /proc/iomem and /sys/firmware/devicetree without root; console candidate is MTK UART 0x11002000.
- Unlocking erases the phone; `fastboot boot` writes nothing to storage (safe for testing) but the entry problem remains.
- Bringup milestone for the phone is N12; nothing on the phone starts until the same build passes in QEMU and VirtualBox.

## Recommendation

Do not attempt any write to the Alcatel 5041C expecting a 64-bit Torch boot — the entry path is blocked by signed
ATF. If a 64-bit phone port is still desired: (a) investigate whether mtkclient's BROM payload can reach an AArch64
Non-secure EL1 context (unproven), or (b) choose a better-documented, unlockable phone with mainline Linux support,
or a Raspberry Pi 4 as the documented AArch64 stepping stone (per platforms.md Tier 3 and bringup.md).
