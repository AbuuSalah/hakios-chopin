# 🔴 HakiOS on POCO X3 GT (Chopin)

![Status: experimental](https://img.shields.io/badge/STATUS-EXPERIMENTAL-E10600?style=for-the-badge)
![Target: POCO X3 GT](https://img.shields.io/badge/TARGET-POCO_X3_GT-556B2F?style=for-the-badge)
![Platform: MT6891 UFS](https://img.shields.io/badge/PLATFORM-MT6891_%7C_UFS-263238?style=for-the-badge)
![Not ready to flash](https://img.shields.io/badge/FLASH-NOT_READY-B71C1C?style=for-the-badge)

> **The goal:** bring HakiOS—Apple's open-source Darwin XNU kernel and an iOS 16.5 user space—to the POCO X3 GT. This repository records the Chopin-specific loader, hardware research, experiments, and blockers so the next developer can continue from evidence instead of guessing.
>
> **Current result:** a Chopin loader prototype and temporary diagnostic boot image exist, but a stable HakiOS boot has **not** been demonstrated. This is research code, **not an installable ROM** and **not ready for a persistent flash**.

## 🧭 Quick navigation

- [🎯 Goal and boot concept](#-goal-and-boot-concept)
- [📱 Target device](#-target-device)
- [📊 Current status](#-current-status)
- [🧪 What was built and checked](#-what-was-built-and-checked)
- [🚧 What is still unknown](#-what-is-still-unknown)
- [🗺️ Memory layout under review](#memory-layout-under-review)
- [🧰 Start here as a contributor](#-start-here-as-a-contributor)
- [📚 Why Infinix appears in this repository](#-why-infinix-appears-in-this-repository)

## 🎯 Goal and boot concept

The aim is to start a small HakiOS test system on **Chopin** through a device-specific loader, while avoiding a permanent replacement of Android during early development. The intended route is still under investigation; the live attempts have not yet proven which handoff stage fails.

```mermaid
flowchart LR
    A[HyperOS stock boot image] --> B[Temporary fastboot boot]
    B --> C[Stock LK bootloader]
    C -. handoff not confirmed .-> D[Chopin loader]
    D -. XNU path not confirmed .-> E[XNU + APFS smoke payload]
    D -. chainback not confirmed .-> F[Stock Android kernel]
    E --> G[Diagnostic screen logger]
```

Dashed arrows are intentional: they mark runtime transitions that have **not** been confirmed by captured diagnostic output.

<details>
<summary>🖼️ Open the supplied reference diagrams</summary>

> **Reference only:** These images come from the inherited UEFI-oriented HakiOS material. They are not a verified Chopin boot chain or build pipeline. The first image's UEFI path is not the selected Chopin direction; this port is being developed around a MediaTek loader. Use the Chopin status and source files below as the device-specific record.

### Boot-chain illustration

![Reference boot-chain diagram from the inherited HakiOS material](docs/assets/hakios-upstream-boot-chain-reference.png)

### Build-flow illustration

![Reference build-flow diagram from the inherited HakiOS material](docs/assets/hakios-upstream-build-flow-reference.png)

</details>

## 📱 Target device

| Property | Chopin target |
|---|---|
| Phone | POCO X3 GT |
| Codename | `chopin` |
| SoC | MediaTek MT6891 |
| Storage | UFS |
| Android base observed | Android 15 / HyperOS 2.0.205.0 |
| Android kernel observed | `4.19.357-Frx-V1` |

All device values in the Chopin notes must come from Chopin evidence. Do not copy another phone's addresses, partition layout, clocks, or initialization values.

## 📊 Current status

| Area | Status | What that means |
|---|---|---|
| Chopin smoke image | 🟡 Built and checked offline | Packaging checks pass; this does not prove the phone booted HakiOS. |
| Android component matching | ✅ Verified offline | Kernel, ramdisk, recovery DTBO, and DTB match the stock image in the documented comparisons. |
| AVB footer | ✅ Hash checked; unsigned | Development artifact only; not OEM-signed and not a release image. |
| Screen diagnostics | 🟡 Implemented, output not captured | The logger can help only if execution reaches it. |
| MT6891 UFS in loader | 🔴 Prototype only | Host-side parsing and interfaces exist; target UFS reads are not validated. |
| Persistent flash readiness | ⛔ Not ready | Handoff, memory ownership, UFS, and recovery questions remain. |

### 📲 Temporary boot attempts

| Attempt | Host-side result | Phone afterward | What we can conclude |
|---|---|---|---|
| 1 | Image transfer succeeded; USB read error during handoff | Android, slot A; `lk_crash` observed | Failure stage unknown. |
| 2 | Fastboot reported `Booting OKAY` | Android, slot A; diagnostic text was not captured | We cannot prove the loader or XNU was reached. |
| 3 | Image transfer succeeded; same USB read error | Android, slot A; `lk_crash` observed | USB error alone does not identify the cause. |

No boot partition was persistently flashed or erased for these attempts. No slot change or data wipe was performed. The USB error and `lk_crash` reason are symptoms, not an LK exception diagnosis.

## 🧪 What was built and checked

<details>
<summary>📦 Boot image, stock components, and chainback</summary>

- The source is the Chopin HyperOS 2.0.205.0 `boot.img`; the stock image is 128 MiB.
- Offline verification found the decompressed Android kernel (42,188,816 bytes), ramdisk, recovery DTBO, and DTB byte-identical to the source image.
- The diagnostic candidate has a locally verified SHA-256 AVB hash footer using the `NONE` algorithm. It is unsigned and intended only as a development artifact.
- The loader stack was separated from the copied chain stub. The copied-kernel path was updated to clean D-cache, apply barriers, and invalidate instruction cache before branching.
- The current chainback design saves and passes the incoming DTB pointer to the stock Android kernel. A live trace proving LK's actual DTB pointer or relocation has not been captured.
- The diagnostic image is not stored in this repository. Local candidate SHA-256 recorded in the report: `144596d74319d460463ac30f9548677d31534df880aa302c4e0cc4cc72bcb4d6`.

</details>

<details>
<summary>🧠 Loader and memory-map work</summary>

The current source layout separates the stack from the stub and kernel destination:

| Region | Proposed physical range / start | Notes |
|---|---:|---|
| Loader stack | `[0x40068000, 0x40070000)` | 32 KiB; grows down from `0x40070000`. |
| Gap | `[0x40070000, 0x40078000)` | 32 KiB separation. |
| Chain stub | starts at `0x40078000` | Small copied position-independent routine. |
| Android kernel destination | starts at `0x40080000` | Stock ARM64 Image load address used by the design. |
| Configured XNU window | `[0x140000000, 0x21afd0000)` | Proposed high-memory region; runtime ownership is not fully proven. |

These are **design addresses**, not proof that LK leaves every range free. Linux's later `/proc/iomem` view cannot establish all memory ownership at LK handoff, and dynamic reservations still need resolution.

</details>

<details>
<summary>💾 UFS, GPT, and APFS prototypes</summary>

- Read-only interfaces and host-side code cover GPT parsing/CRC checks, UFS request structures, UFSHCI transfer construction, and APFS superblock parsing.
- Host tests help review those parsers; they do not prove an MT6891 UFS driver works in LK.
- The current smoke path does not initialize Chopin UFS.
- Offline sizing found that the existing `super` layout cannot hold the full APFS system image. Shrinking `/data` is not proven safe for this device's F2FS/device-mapper setup; no partition change was applied.

</details>

## 🚧 What is still unknown

1. **Failure stage:** no captured screen output or LK register dump tells us whether the loader starts.
2. **Memory ownership:** LK-time availability of the proposed low-memory addresses and dynamic reservations is not established.
3. **Kernel handoff:** LK's actual DTB pointer/relocation, entry EL, MMU/cache state, and secondary-core state are not confirmed by a live trace.
4. **UFS:** Chopin-specific clocks, resets, DMA limits, coherency, and command completion are not validated in the loader.
5. **Storage plan:** a complete APFS system and a proven recovery path have not been established.
6. **Crash cause:** `lk_crash` and Windows USB error 31 do not identify the failing instruction or subsystem.

**Do not treat a successful build, a valid image footer, or a fastboot `OKAY` as proof of a successful HakiOS boot.**

<a id="memory-layout-under-review"></a>

## 🗺️ Memory layout under review

<details>
<summary>Show the current proposed address map and caveats</summary>

```text
0x40068000 ┌─────────────────────────────┐
           │ Loader stack, 32 KiB        │ grows downward
0x40070000 ├─────────────────────────────┤
           │ 32 KiB separation gap       │
0x40078000 ├─────────────────────────────┤
           │ Copied chain stub           │
0x40080000 ├─────────────────────────────┤
           │ Stock Android kernel target │
           │                             │
           └─────────────────────────────┘

XNU design window: [0x140000000, 0x21afd0000)
```

The layout avoids overlap among the listed loader objects by construction. It does **not** prove that LK, firmware, or a reserved-memory allocation does not already own those physical ranges at runtime.

</details>

## 🧰 Start here as a contributor

1. Read the [full progress and failure analysis](docs/chopin-project-progress-and-failure-analysis-2026-12-02.md).
2. Read the [Chopin UFS porting notes](docs/chopin-ufs-porting.md).
3. Read the [storage provisioning gate](docs/chopin-storage-provisioning-gate.md) before proposing partition changes.
4. Review `tools/build_chopin_smoke.sh` and `tools/verify_chopin_candidate.py` for the offline smoke build and image checks.
5. Keep every Chopin-specific value tied to evidence from Chopin. Mark assumptions explicitly; do not import Infinix values.
6. Resolve the unknowns above before proposing a persistent device test.

<details>
<summary>📂 Repository map</summary>

| Path | Purpose |
|---|---|
| `docs/chopin-project-progress-and-failure-analysis-2026-12-02.md` | Main status report, evidence, test outcomes, and blockers |
| `docs/chopin-ufs-porting.md` | Chopin UFS evidence and implementation status |
| `docs/chopin-storage-provisioning-gate.md` | Storage capacity and safety constraints |
| `mtkloader/` | Loader, chainback, and storage prototypes |
| `tools/` | Offline builds, parser tests, and candidate verification |
| `docs/mtk-porting.md` | General porting notes originally written from the MT6768 project |

</details>

## 🐘 Why Infinix appears here

This repository began from the upstream [HakiOS XNU project](https://github.com/oosexgang/hakios-xnu-kernel), whose earlier MediaTek target was the **Infinix Hot 20 (X6826B, MT6768)**. Some older code and documentation remain as project history and reference material. They describe another phone; they are **not completed POCO X3 GT support** and their board values must not be reused for Chopin.

## 🔒 Safety and repository contents

This repository contains source code, tests, and sanitized engineering notes. It intentionally excludes partition backups, IMEI/calibration data, raw device logs, firmware dumps, and generated boot images. The local diagnostic image is not a release download. Current readiness remains **NOT READY for persistent flashing**.
