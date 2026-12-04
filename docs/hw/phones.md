**Status (2026-12-04): N12 is deferred pending agreeable hardware.** None of the phones below can boot a 64-bit
Torch (see the verdict at the end), so the phone milestone waits for one that unlocks and enters AArch64 — ideally
one postmarketOS lists as mainline. Nothing has been written to any of them.

These are the old Android phones available for testing. Pick the most viable candidate and target it; others
can follow later. Full hardware surveys (device trees, dmesg, partition maps, mtkclient output) live outside the
repo in `hw/alcatel-5041c/` and `hw/lg-sp200/` (git-ignored); the `summary.md` in each is the digest.

All three are MediaTek phones with 64-bit Cortex-A53 cores but 32-bit Android kernels, locked bootloaders, and
verified boot in the "green" state.

## Alcatel 5041C  — recommended target

Key Specifications
• Operating System: Android 8.1 (Oreo)
• Display: 5-inch LCD screen (480 x 854 resolution)
• Processor & Memory: MediaTek MT6739 quad-core processor with 2 GB RAM
• Storage: 16 GB internal storage, expandable via microSD up to 128 GB
• Camera: 5.0 MP rear camera
• Connectivity & Ports: 4G LTE, Wi-Fi, Bluetooth, Micro-USB port
OEM Unlock switched on
Safe mode: vol. down + power
Recovery: vol. up + power
uname -m: armv7l       getprop ro.product.cpu.abi: armeabi-v7a

Survey (2026-12-04, over ADB and mtkclient — see hw/alcatel-5041c/summary.md)
• SoC MT6739, 4x Cortex-A53, up to 1.105 GHz. Linux 4.4.95, 32-bit.
• GICv3 (GIC-500) distributor 0x0c000000; UART 0x11002000; MUSB OTG at 0x11200000; eMMC msdc0 0x11230000.
• Display 480x854, MIPI DSI 0x14012000 with the full MTK display pipeline at 0x14000000.
• Android 8.1's SELinux blocks the shell from dmesg, /proc/cmdline and the device tree; read the DTB from the
  boot image instead (we can dump it via mtkclient).
• Bootloader locked (flash.locked=1), secure boot fused (efuse_status=1), verified boot green.
• reboot bootloader / `adb reboot bootloader`: reboots to normal Android. No fastboot mode: `fastboot devices`
  reports nothing. => the official unlock path (Route A below) is NOT available.
• mtkclient: BROM reached with both volume keys held while plugging in the cable (USB 0E8D:0003, stable for
  seconds at a time). Reads CPU MT6739, HW code 0x699, WDT 0x10007000, UART 0x11002000, BROM payload 0x100A00,
  DA payload 0x201000, CQ_DMA 0x10212000. ME_ID/SOC_ID captured in hw/alcatel-5041c/. The "no keys" preloader
  attempt hit the 1004:6000 handshake snag; the BROM route is the one that works.

## LG Tribute Dynasty (LG-SP200)

Key Specifications
• Display: 5.0-inch HD IPS TFT (1280 x 720)
• Processor & OS: MediaTek MT6750 1.5GHz octa-core processor; Android 7.1.2 Nougat
• Memory & Storage: 2GB RAM; 16GB internal storage (around 8.76GB usable), expandable via microSD up to 32GB
• Cameras: 8MP rear camera with autofocus and LED flash; 5MP front camera (1080p video at 30fps)
• Battery & Design: 2,500mAh removable lithium-ion battery, rear power button, 3.5mm headphone jack, micro-USB
OEM Unlock switched on
Canon recovery mode access (vol. down + power until LG logo, release power, hold power until recovery): not successful
uname -m: armv7l       getprop ro.product.cpu.abi: armeabi-v7a

Survey (2026-12-04, over ADB — see hw/lg-sp200/summary.md)
• SoC MT6750, 8x Cortex-A53 in two clusters, up to 1.508 GHz. Linux 3.18.35, 32-bit. Starts in HYP (EL2).
• GICv2 distributor 0x10231000 / CPU interface 0x10232000; UART 0x11002000; eMMC msdc0 0x11230000.
• Display 720x1280, 32 bpp, stride 2944 (736 px), framebuffer at 0x9e170000 set up by LK. MIPI DSI panel.
• Full device tree pulled (hw/lg-sp200/dt, device-tree.dts) and LK's own boot log captured (dmesg.txt) —
  best-documented of the three.
• Boot chain: preloader -> ATF (64-bit) -> LK -> Android boot.img (kernel 0x40008000, ramdisk 0x45000000,
  DTB/tags 0x44000000). Bootloader locked; LK logs "No unlock key!" — the OEM-unlock toggle alone won't unlock
  it, and LG never offered an unlock key for the Sprint SP200. => Route A is dead here.
• mtkclient: LG's "firmware download" screen (Vol Up + plug) is LGE's LAF mode, which enumerates as 1004:6000 —
  the same ID mtkclient takes for the preloader, so it sends the MTK handshake and gets "Handshake failed". BROM
  (0E8D:0003) was reached only once, briefly; entry is less reliable than the Alcatel's.

## Not Viable: Samsung Galaxy J3 Prime (SM-J327T)

• Display 5.0" 720 x 1280; 1.4 GHz quad A53 (Exynos 7570); 1.5 GB RAM, 16 GB storage; Android 6/7.
• No OEM Unlock option. Not MediaTek, so mtkclient's BROM route does not apply.
• Recovery: vol. up + home + power.  Download: vol. down + home + power.

## Getting Torch onto one of these — two routes

Tools: mtkclient at `E:\Coding\mtkclient` (Python >= 3.9, Git, WinFSP, UsbDk at
`C:\Program Files\UsbDk Runtime Library`). ADB/fastboot at `E:\Coding\platform-tools`.

Route A — official bootloader unlock (`fastboot flashing unlock`)
  The clean path: unlock, then replace the kernel inside the Android boot image with Torch's arm64 Image + DTB.
  Leaves preloader/ATF/LK intact and hands off via the ARM Linux-boot protocol that Torch's arm64 port already
  targets. Lowest brick risk, reversible.
  BUT: unavailable on both phones. The LG's LK prints "No unlock key!"; the Alcatel exposes no fastboot mode at
  all. Carrier builds disable the unlock command even with the OEM-unlock toggle on. Route A is ruled out.

Route B — bootrom (mtkclient, kamakiri-class exploit)  [the only viable route]
  The BROM on these chips has the known holes mtkclient uses to run a download agent below the bootloader,
  regardless of the locked/fused state. From there: dump every partition (read-only, safe), then optionally
  write a patched seccfg to put LK into an unlocked state, or flash a modified boot/lk. BROM is mask ROM and
  unbrickable, so with a full dump first this is very recoverable — brick risk is only in careless writes
  (never touch preloader or fuses).
  Proven so far: BROM reads on the Alcatel. Not yet proven: that the exploit lands a patched download agent past
  the fused secure boot on this exact chip (needs the payload step, not just gettargetconfig).

The gating problem for BOTH routes — 64-bit handoff [researched 2026-12-04 on the Alcatel: NOT viable]
  Both phones ship 32-bit kernels. Torch's arm64 kernel needs the CPU in AArch64 when it takes over. A read-only
  BROM dump of the Alcatel's boot/lk/tee1 partitions (hw/alcatel-5041c/dump/, full log in docs/hw/alcatel-5041c.md)
  settled what the stock chain does:
    - the kernel in boot.img is a 32-bit ARM zImage;
    - lk.bin is a 32-bit ARM binary (ARM32 vector table);
    - tee1 is ARM Trusted Firmware (name "atf") — the only 64-bit, EL3 component.
  So the entire chain above ATF runs AArch32 and enters the kernel AArch32. Dropping a Torch arm64 Image into
  boot.img would be entered in 32-bit mode and would not run — the Route A dream of "unlock, swap the kernel"
  does not by itself yield a 64-bit Torch here, independent of the unlock being unavailable anyway.
  Whether lower exception levels can run AArch64 is controlled by ATF (EL3) via SCR_EL3.RW and the bl33 entry
  SPSR; ATF is signed with the secure-boot fuses blown, so it cannot be modified. Each candidate:
    - Android boot.img via fastboot boot: not viable — LK (AArch32) enters the kernel AArch32.
    - mtkclient BROM-executed payload: unproven — mtkclient can execute a payload, but there is no evidence it
      establishes an AArch64 Non-secure EL1 context; SCR_EL3 is writable only from EL3 (signed ATF).
    - Modify ATF: not viable — signed, fuses block flashing.
  Conclusion: **no writable 64-bit entry path exists on the Alcatel.** The entry problem is blocked at the
  architectural level by signed ATF, not by the unlock. Nothing has been written to the phone.
  See docs/hw/alcatel-5041c.md for the full survey and verdict.

  The encouraging half: the Alcatel's own board DTB (dump/board.dtb) shows the hardware is a clean match for
  Torch's existing arm64 target — CPUs with enable-method "psci" (arm,psci-0.2, smc), arm,armv8-timer, and
  arm,gic-v3 (GICv3, redistributor 0x0c400000). These are the same mechanisms Torch's arm64 port already drives
  on QEMU virt. So once a 64-bit entry exists, the SoC bring-up is not starting from zero — but getting that entry
  remains blocked on this device.

Recommendation
  Target the Alcatel 5041C via Route B only for read-only study (its BROM cooperates where the LG's barely does;
  Route A is dead on both). Do NOT attempt any write expecting a 64-bit Torch boot: the entry path is blocked by
  signed ATF (see docs/hw/alcatel-5041c.md). All steps so far are reversible read-only dumps; nothing has been
  written to the phone. The AArch64-handoff question is settled — not viable on this device — so there is no write
  to decide next. If a 64-bit phone port is still desired, either investigate whether mtkclient's BROM payload can
  reach an AArch64 Non-secure EL1 context (unproven), or choose a better-documented unlockable phone with mainline
  Linux support, or a Raspberry Pi 4 as the documented AArch64 stepping stone (platforms.md Tier 3).

