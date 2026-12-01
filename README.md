# HakiOS on POCO X3 GT (Chopin)

## What this project is trying to do

This project is an attempt to bring **HakiOS** to the **POCO X3 GT**. HakiOS is based on Apple's open-source Darwin **XNU kernel** and an iOS 16.5 user space. The goal for this device is to develop a Chopin-specific loader and hardware support so the phone can start a small HakiOS test system without permanently replacing Android. Whether the eventual handoff and recovery path is reliable remains unproven.

This is **porting research**, not an installable ROM. The current work has produced a Chopin-specific loader prototype and temporary diagnostic boot images, but it has **not** demonstrated a stable HakiOS boot. The project is not ready for a persistent flash, daily use, or claims that the POCO X3 GT port works.

## Target device

| Item | Chopin target |
|---|---|
| Phone | POCO X3 GT |
| Device codename | `chopin` |
| SoC | MediaTek MT6891 |
| Storage | UFS |
| Tested Android base | Android 15, HyperOS 2.0.205.0 |
| Linux kernel reported by Android | `4.19.357-Frx-V1` |

These are Chopin observations. Values from another phone must not be substituted for them. In particular, the older Infinix Hot 20 (X6826B / MT6768) material in the inherited project is background and reference material, not a source for Chopin addresses, memory maps, partition geometry, or hardware settings.

## Current result at a glance

- Chopin-specific boot-image packaging and a minimal smoke-loader path have been built and checked offline.
- The packaged candidate preserves the stock Android kernel, ramdisk, recovery DTBO, and DTB byte-for-byte in the checks described in the report. It also has a locally verified, **unsigned** AVB hash footer.
- A screen-only diagnostic logger was added to help identify how far a temporary boot gets. Its text was not captured during the attempts, so it has not yet identified the failure stage.
- Three temporary `fastboot boot` attempts returned to Android on slot A. Two reported a Windows USB read error during handoff; one reported `Booting OKAY`. Android later reported `lk_crash`, but no LK exception registers were captured.
- No boot partition was persistently flashed or erased, no slot was changed, and no data wipe was performed for these attempts.

**Readiness: NOT READY for a persistent flash or a working-port claim.** A USB handoff error and the `lk_crash` boot reason are symptoms, not a root-cause diagnosis.

## What has been worked on

### Boot image and chainback

The Chopin smoke path starts from the HyperOS 2.0.205.0 boot image. Offline checks compare its Android components with the candidate and validate the candidate's structure and payload. The loader source was adjusted to separate its stack from the copied chain stub and to clean the copied kernel range from D-cache, with barriers and instruction-cache invalidation before branching.

The intended address layout in the current source is:

| Region | Address range / start | Current interpretation |
|---|---:|---|
| Loader stack | `[0x40068000, 0x40070000)` | 32 KiB stack, growing down from `0x40070000` |
| Separation gap | `[0x40070000, 0x40078000)` | 32 KiB gap |
| Chain-stub destination | starts at `0x40078000` | Copied position-independent stub |
| Android kernel destination | starts at `0x40080000` | Stock ARM64 Image load address |
| Configured XNU window | `[0x140000000, 0x21afd0000)` | Proposed high-memory XNU range |

This is a **design map**, not proof that LK leaves every range free at runtime. The captured Android memory map is post-Linux evidence and cannot establish LK-time ownership. Dynamic memory reservations and some mblock placement details remain unresolved.

### Storage and UFS

The repository now has read-only interfaces and host-side parsing/test code for GPT, UFS request structures, UFSHCI transfer construction, and APFS superblocks. These pieces help build and review a future Chopin storage path; they do **not** constitute a validated MT6891 UFS driver in LK. The current smoke path does not initialize or read Chopin UFS.

Storage sizing was also reviewed offline. The current `super` layout cannot hold the full APFS system image, and shrinking `/data` is not proven safe for this device's F2FS/device-mapper setup. No proposed partition change was applied to the phone.

### Diagnostic work

The diagnostic image uses a screen logger to show loader progress and selected handoff or exception details if execution reaches that code. It cannot report an LK exception that happens before the loader starts. The logger's screen output was not saved, and the available pstore data does not contain an LK register dump. Therefore the exact failure point is still unknown.

## What remains unverified

1. Whether the temporary boot reaches the Chopin loader, and the exact point where execution stops.
2. LK's actual runtime ownership of the proposed low-memory loader area and all dynamic reservations.
3. The exact LK-to-loader and LK-to-kernel DTB pointers, relocation behavior, entry exception level, and MMU/cache state.
4. Chopin-specific UFS initialization, clocks/resets, DMA limits and cache-coherency behavior in the loader.
5. Whether a complete HakiOS/APFS system can be provisioned within the available storage layout with a safe recovery route.
6. Why fastboot's handoff result varied between attempts and what caused the `lk_crash` boot reason.

Treat every item above as unknown until a cited source, offline artifact, or safe read-only observation proves it. A successful build, a valid image footer, or a fastboot `OKAY` message does not prove that HakiOS booted.

## Suggested starting order for another developer

1. Read [the detailed progress and failure analysis](docs/chopin-project-progress-and-failure-analysis-2026-12-02.md) for evidence, image checks, attempt results, and the reason the project is not ready to flash.
2. Read [the Chopin UFS porting notes](docs/chopin-ufs-porting.md) and [the storage provisioning gate](docs/chopin-storage-provisioning-gate.md) before changing storage code or proposing partition work.
3. Review the Chopin-specific build and verification tools, especially `tools/build_chopin_smoke.sh` and `tools/verify_chopin_candidate.py`.
4. Keep device-specific facts tied to Chopin evidence. Do not copy addresses, partition values, or initialization sequences from the Infinix MT6768 port or other reference phones.
5. Do not treat the diagnostic image as a release or flash target. Resolve the handoff and memory-ownership unknowns first.

## Repository map

| Path | Purpose |
|---|---|
| `docs/chopin-project-progress-and-failure-analysis-2026-12-02.md` | Main status report and detailed failure analysis |
| `docs/chopin-ufs-porting.md` | Chopin UFS evidence, prototype status, and blockers |
| `docs/chopin-storage-provisioning-gate.md` | Storage capacity and safety constraints |
| `mtkloader/` | Loader, chainback, and read-only storage prototypes |
| `tools/` | Offline build, parser tests, and candidate verification |

## Why Infinix appears in older files

This repository began from the upstream [HakiOS XNU project](https://github.com/oosexgang/hakios-xnu-kernel), whose working MediaTek target was the **Infinix Hot 20 (X6826B, MT6768)**. Its earlier documentation and device-specific code remain in the tree as project history and reference material. They describe a different phone and must not be mistaken for completed POCO X3 GT support. The Chopin work and its current limitations are identified in the documents listed above.

## Files intentionally not included

This repository contains source, tests, and sanitized notes. It does not contain the phone's partition backups, IMEI/calibration data, raw device logs, firmware dumps, or generated boot images. The diagnostic boot image is a local artifact, not a release download.
