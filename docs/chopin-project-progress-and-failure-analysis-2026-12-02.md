# HakiOS on POCO X3 GT (Chopin): progress and failure analysis

**Snapshot date:** 2026-12-02
**Status:** research and smoke loader only; **not ready for a persistent boot or flash**
**Device:** POCO X3 GT, codename `chopin`, MediaTek MT6891, UFS, Android 15 / HyperOS 2.0.205.0

## Executive summary

The project has moved from reference-repository research to an offline Chopin-specific loader prototype and a temporary smoke image. The image preserves the stock Android kernel, ramdisk, recovery DTBO, DTB, and boot header fields other than the kernel size and its digest. It inserts the HakiOS loader, then places a development XNU kernel and a 4 MiB APFS smoke root in a private payload. The image is padded to the stock 128 MiB `boot` size and now has a structurally valid, unsigned AVB SHA-256 hash footer.

The code has **not** produced a stable, explained device boot. Three temporary `fastboot boot` attempts produced two different host outcomes: one reported a USB read error during the boot handoff, one returned `Booting OKAY` and then Android, and a later attempt returned the same USB read error and then Android. Android stayed on slot A. The boot property `ro.boot.bootreason=lk_crash` was still present, but neither Android properties nor the saved pstore files provide LK exception registers. A screen-only diagnostic logger is built into the latest smoke image, but its transient text was not captured by the host. Therefore the exact crash site and final cause remain unknown.

No partition was flashed or erased. No slot change was made. The backup folders and the F: backup were not modified. Firmware images, device backups, raw pstore records, serial numbers, IMEIs, chip IDs, MAC addresses, and unique GPT identifiers are intentionally not included in this GitHub change.

## Device facts and evidence boundaries

Read-only captures identify `chopin`, Android 15, HyperOS `OS2.0.205.0.VKPMIXM`, and Linux `4.19.357-Frx-V1`. The live device tree reports 8 GiB of RAM beginning at `0x40000000`; `/proc/iomem` reports the candidate loader range as RAM and the high-memory range containing the proposed XNU window. The device exposes UFS, with Linux observing the UFS host controller at `0x11270000` and its M-PHY at `0x11fa0000`.

Some evidence is only post-Linux evidence. `/proc/iomem`, Linux's UFS initialization, and framebuffer sysfs values show what the running Android kernel sees; they do not independently prove LK's ownership, enabled clocks, DMA state, or device-tree pointer at the earlier LK-to-loader handoff.

Fastboot reported the bootloader as unlocked and secure boot as disabled during an earlier read-only state check. Android properties also reported locked-looking values while `verifiedbootstate` was orange. That discrepancy has not been reconciled. The candidate's unsigned AVB footer is a development artifact and does not constitute an OEM signature or establish that a locked device can boot it.

## Work completed

### 1. Reference research and port direction

The reference review compared the four requested projects: rodin/MT6899, the MT6768 XNU kernel port, the Merlinx installer/bring-up notes, and ruby/MT6877. The chosen engineering direction remains a Chopin-specific MediaTek loader with a staged UFS implementation. The other projects provide methods and architectural examples; their device addresses, memory maps, panel details, bootloader payloads, partition values, and install scripts are not treated as Chopin data.

The full Chopin target is compile-guarded. The older generic loader profile contains MT6768/eMMC/board-specific assumptions, so removing only the UFS guard would not make it a Chopin port. The current `CHOPIN_SMOKE` path is deliberately minimal and does not initialize UFS.

### 2. Offline storage and GPT work

The repository now contains read-only block-storage interfaces, UFSHCI transfer/provider prototypes, GPT parsing/CRC validation, and APFS superblock parsing. Host-side C test sources cover GPT, UFS request/response parsing, UFS HCI transfer construction, and APFS superblock handling. These are offline interfaces and tests; they do not establish a working MT6891 UFS driver in LK.

Before upload, the generic legacy device-tree path's hard-coded `unique-chip-id` literal was removed. That property is now emitted only when a local build explicitly supplies `XNU_UNIQUE_CHIP_ID`; no device-unique value is committed.

The current UFS evidence gives resource locations, FDT clock/regulator names, the IRQ specifier, and Linux-observed LUN geometry. Still missing are the LK-time link/clock/reset state, secure-firmware ownership requirements, a Chopin-specific DMA aperture and cache-coherency contract, and target validation of command descriptors/completions. The prototype is not wired into the smoke image as a device reader.

The offline GPT review found that the existing on-device layout has 4 KiB logical blocks and a partition geometry that cannot simply accept an `xnusys` addition. A hypothetical tail-resize candidate was structurally checked offline, but shrinking `/data` would interact with F2FS, device-mapper, and inline encryption. The installed kernel's exact F2FS resize behavior and a full recovery path are not proven. The candidate was not applied, and the helper that issues the resize ioctl was not run on the phone.

### 3. Loader memory map and chainback

The local loader layout was corrected so the stack is separate from the relocated chain stub:

| Region | Physical range | Role / evidence |
|---|---:|---|
| Loader stack | `[0x40068000, 0x40070000)` | 32 KiB stack, growing down from `0x40070000`. |
| Gap | `[0x40070000, 0x40078000)` | 32 KiB separation. |
| Chain-stub destination | starts at `0x40078000` | Small position-independent copy routine; separate from the stack. |
| Original Android Image destination | starts at `0x40080000` | LK's stock ARM64 kernel load address; the stub copies the uncompressed Android Image here. |
| Live framebuffer | `[0x7b420000, 0x7dc00000)` | Chopin FDT reservation; not overlapping the stack, stub, loader, or configured XNU window. |

The copied-kernel range is cleaned to the point of coherency, then barriers and instruction-cache invalidation run before branch. The XNU handoff also cleans caches and clears the reserved argument registers before entering XNU. The original Android kernel's image bytes are checked byte-for-byte after decompression.

At chainback, the loader passes the DTB pointer saved from the loader's incoming `x0` to the copied stock Android kernel. XNU receives a separate device tree constructed by the loader. Static source and backup analysis support that design, but a live trace of LK's exact DTB pointer and any relocation remains unavailable. The exact kernel entry EL and all inherited cache/TLB state are not fully proven from a runtime trace.

The live FDT lists the configured XNU window as `[0x140000000, 0x21afd0000)`. Fixed reserved ranges in the reviewed FDT do not overlap that window or the loader range. Several size-only/dynamic reservations do not contain a final physical address in the captured tree, so their placement is unresolved. The configured window is therefore not yet proven clear of every runtime allocation.

### 4. Boot image packaging and offline validation

The stock ROM boot image is 134,217,728 bytes (128 MiB) and includes an AVB v1.0 footer. An earlier smoke image was only 64,370,688 bytes and had no footer. That was a genuine packaging defect. The build script now recreates a deterministic SHA-256 hash footer for the stock partition size using AOSP `avbtool` and the `NONE` algorithm. The resulting hash descriptor verifies locally, but it is unsigned and is intended only for an already-unlocked development path.

The latest diagnostic candidate is 128 MiB, SHA-256 `144596d74319d460463ac30f9548677d31534df880aa302c4e0cc4cc72bcb4d6`. Offline validation confirmed:

- Android v2 boot-header structure and all non-kernel header fields are preserved.
- The decompressed stock Android kernel is 42,188,816 bytes and byte-identical to the source boot image.
- Stock ramdisk, recovery DTBO, and DTB sections are byte-identical.
- The loader and XNUP payload match the built files.
- The embedded Mach-O XNU kernel is 18,814,688 bytes; the APFS smoke root is 4,194,304 bytes.
- AVB footer and SHA-256 descriptor verification pass.
- The APFS sample-image consistency check passes.

These checks prove packaging and internal byte consistency; they do not prove a successful LK handoff, a complete XNU boot, UFS operation, or a working HakiOS system.

### 5. Diagnostic logger

The previous smoke path suppressed all output. The latest build uses a screen-only logger in the live Chopin framebuffer carveout. Its address, extent, stride, virtual geometry, pan offset, and pixel depth came from the current device's live FDT/sysfs evidence. It clears and uses only the first 400 rows, and cleans that cache range before pauses and handoff. It does not write to pstore/pmsg, UART, watchdog registers, display-controller MMIO, or a partition.

The logger can show whether the image reaches `mtkloader_main`, whether FDT/payload validation fails, the `CurrentEL` and target pointers at the XNU handoff, loader exception vector/ESR/ELR/FAR, or XNU return reason/code/ELR/FAR. It cannot reveal LK's own exception registers if LK faults before transferring control to the supplied image. Its output is transient on the phone screen and is not automatically copied to the host.

## Device-test outcomes

All tests below used temporary `fastboot boot`; none used `fastboot flash` or wrote a boot partition.

| Attempt | Image / event | Host result | Android afterward |
|---|---|---|---|
| 1 | First AVB-footer candidate | 128 MiB image transfer returned `OKAY`; `Booting` failed with Windows USB read error 31. | Android returned on slot A; `lk_crash` was observed. |
| 2 | Screen-logger candidate | Transfer and `Booting` returned `OKAY`; Fastboot finished normally. | Android returned on slot A; `lk_crash` remained. User was away, so screen text was not captured. |
| 3 | Same screen-logger candidate | Transfer returned `OKAY`; `Booting` again failed with USB read error 31. | Android returned on slot A; `lk_crash` remained. No diagnostic photo/text reached the host. |

The USB read error occurs after the image transfer. By itself it cannot distinguish a normal USB disconnect at handoff, a Windows USB/driver issue, an LK parsing/boot failure, or an early loader/XNU failure. The varying Fastboot responses show that the error is not a consistent image-transfer rejection. The `lk_crash` boot property is a useful symptom but contains no ESR/ELR/FAR.

The current pstore `dmesg-ramoops-0` record ends with Android's normal `reboot: Restarting system with command 'bootloader'`; it is not the LK crash dump from the temporary attempt. It also contains unrelated Linux warnings during shutdown. The `pmsg-ramoops-0` file is binary framed data; its installed-kernel record format has not been confirmed, so it was not decoded or written. No actual LK exception dump has been recovered.

## Why the port is still not ready

1. The actual diagnostic screen output has not been captured, so we do not know whether the last run reached the loader or reached the XNU handoff.
2. The boot property indicates an LK crash-related reason, but there is no LK register dump or reliable platform debug transport.
3. Fastboot handoff responses varied even though the same 128 MiB image transferred successfully.
4. Dynamic memory reservations still have unresolved placement; runtime `/proc/iomem` is post-Linux and cannot fully prove LK-time ownership.
5. LK's exact runtime entry EL, cache/TLB state, DTB pointer/relocation, and secondary-core state have not been demonstrated in a live trace.
6. MT6891 UFS initialization, secure-firmware calls, DMA constraints, and read-only command completion have not been validated in the loader.
7. The image uses an unsigned AVB footer and is only a development smoke artifact. It is not a signed release image.
8. The image contains only a 4 MiB APFS smoke root and no complete provisioned HakiOS system image.
9. Bootloader state indicators from Android and Fastboot were inconsistent; they need a single reconciled read-only determination before relying on AVB behavior.

**Readiness decision: NOT READY for a persistent flash or a claim of a working Chopin HakiOS port.** The current image remains a temporary diagnostic/smoke artifact. No data wipe was needed for these diagnostic attempts and none was performed.

## GitHub upload scope

This branch is intended to contain source, tests, and sanitized engineering notes only. It excludes all boot/firmware/APFS images, private partition backups, raw device logs, pstore binary records, generated build output, and any unique device identifiers. The diagnostic candidate is kept as a local output because the repository's existing ignore policy excludes `.img` and vendor firmware artifacts.

## Immediate next diagnostic step

Read the diagnostic text from the phone screen captured during the last run. If it shows `Entered mtkloader_main`, diagnose the displayed validation/handoff/exception stage. If the title never appears, investigate the LK/USB handoff before changing loader code; this logger cannot instrument a fault that happens before the loader starts. Do not treat the successful local build or an `OKAY` response as proof that HakiOS booted.
