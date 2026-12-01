# HakiOS on POCO X3 GT (Chopin)

This personal repository tracks research toward running HakiOS on the **POCO X3 GT**, codename **`chopin`**, based on **MediaTek MT6891** with **UFS storage**.

## Current status

**Experimental and not ready for a persistent flash or daily use.** The repository contains an offline Chopin loader prototype and a temporary diagnostic boot image. Temporary boot attempts did not establish a stable HakiOS boot, and the exact failure point is still unknown. No boot partition was persistently flashed as part of those attempts.

The latest detailed status, evidence, test outcomes, and remaining blockers are in [the Chopin progress and failure report](docs/chopin-project-progress-and-failure-analysis-2026-12-02.md).

## Chopin-specific work

- [MT6891 / UFS porting notes](docs/chopin-ufs-porting.md)
- [Storage provisioning and safety gate](docs/chopin-storage-provisioning-gate.md)
- [Read-only GPT and UFS code, host-side tests, and candidate verification tools](tools/)

The UFS code is a prototype; it has not been validated as a working LK storage driver on Chopin. Memory ownership, LK-to-kernel handoff details, and parts of the boot failure diagnosis remain unresolved.

## About the Infinix Hot 20 material

Some older files in this repository were inherited from the upstream HakiOS project and describe its **Infinix Hot 20 (X6826B, MT6768)** target. Those files document a different device and are reference material only; their addresses, memory layouts, drivers, partition values, and device-specific instructions must not be treated as Chopin facts. Chopin evidence and blockers are documented in the files linked above.

The upstream project is [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel). This repository is a separate personal copy for Chopin work.
