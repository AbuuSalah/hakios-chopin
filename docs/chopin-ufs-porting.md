# Chopin UFS porting evidence and blockers

## Scope and source provenance

This is an offline design and prototype note. It does not run a UFS driver on the phone. Device-specific observations are from saved Chopin evidence and the captured live FDT; source behavior is cross-checked against Xiaomi's public `kernel_xiaomi_mt6893` source, branch `lineage-23.2`, commit `aeb1327b1c73dfe71c4d0e184e5c1c419ee7291f`. The source manifest and hashes are recorded in the project evidence and outputs.

## Chopin-specific evidence

| Item | Captured value | Evidence boundary |
|---|---|---|
| UFSHCI | Physical `0x11270000`, size `0x2300` | Saved live FDT and `/proc/iomem`; runtime Linux view, not LK's register state. |
| UFS M-PHY | Physical `0x11fa0000`, size `0xc000` | Saved live FDT; runtime Linux view. |
| IRQ | GIC SPI specifier `0x69`, level/high flags `0x04` | Live FDT property; runtime interrupt routing still needs confirmation. |
| UFS clocks | `ufs-clk`, `ufs-unipro-clk`, `ufs-mp-clk`, `ufs-crypto-clk` | Live FDT names. Clock provider IDs are binding values, not measured enabled state. |
| VCC | `vemc` regulator phandle; declared range 2.5–3.3 V | FDT declaration, not measured rail voltage. |
| Link target | 2 lanes, HS gear 4 | FDT configuration; the Android dmesg later logs link discovery, which does not prove LK-time state. |

## Linux-observed UFS logical units

The saved early Android dmesg capture records UFSHCI discovery at about 0.632 s, a UFS device reset at about 0.648 s, then LUN discovery around 0.807–0.811 s. Linux maps LUN 0 to `sda` and LUN 1 to `sdb`, each with 1,024 logical blocks of 4,096 bytes (4 MiB); LUN 2 maps to `sdc` with 62,480,384 logical blocks of 4,096 bytes (reported as 256 GB / 238 GiB). This is useful for Linux-side LUN mapping; it does not establish the controller or reset state before LK hands off.

## What the public MTK driver actually does

The pinned kernel tree selects `ufs-mtk.c` and `mediatek/mt6893/ufs-mtk-platform.c` for this platform. It is a Linux host-controller driver integrated with `ufshcd`, clock, regulator, device-tree, syscon, and secure-monitor frameworks. It is not a standalone PIO reader that can be copied into `mtkloader`.

Relevant platform behaviors in that source:

- `ufs_mtk_probe()` maps the UFSHCI range, changes the XOUFS control register, checks the boot-device type, then calls `ufshcd_pltfrm_init()` with MediaTek variant operations.
- The XOUFS reference-clock request path uses the HCI XOUFS register, manufacturer-dependent delays, and `MTK_SIP_KERNEL_UFS_CTL` secure calls (selector 8) to coordinate with trusted firmware.
- The device-reset path invokes `MTK_SIP_KERNEL_UFS_CTL` (selector 2), toggles reset with delays, and expects secure firmware to own that signal.
- Host resets for HCI, UniPro, crypto and M-PHY are performed through `infracfg_ao` set/clear registers. Other code maps M-PHY, `infracfg_ao`, `apmixed`, `topckgen`, and GPIO nodes.
- The generic UFSHCI layer allocates and submits DMA command descriptors. The current host-tested prototype serializes/submits through callbacks, but mtkloader has no Chopin platform UFS implementation: descriptor memory, DMA address width/aperture, alignment, cache maintenance and completion polling still need target wiring and proof.

These are documented source behaviors, not proof that each path runs on Chopin's current LK handoff. The driver source also contains configuration and runtime-PM paths irrelevant to a one-shot reader; a port must select only the needed initialization and read path after the boot-time hardware state is known.

## Required work before a read-only GPT reader can be reviewed

1. Establish the LK-to-loader UFS state from Chopin itself: HCI enable/status, link state, negotiated power mode, reference-clock state, device-reset ownership, and whether the PHY/clocks are already initialized. The saved Android Linux log is too late to establish this.
2. Resolve each clock ID against the Chopin clock provider and prove the required clocks are enabled at handoff. FDT names or binding IDs alone do not prove state.
3. Resolve whether the needed `MTK_SIP_KERNEL_UFS_CTL` calls are allowed/required in the execution EL and under this boot chain. Do not invoke the secure service based only on the Linux driver's existence.
4. Establish DMA constraints from the controller and platform source: descriptor alignment, address width, reachable memory aperture, coherency, and cache-line maintenance. No Chopin-specific DMA contract is currently in the loader.
5. Define a freestanding command path: HCI transfer/task descriptors, UIC/link startup only if needed, QUERY for capacity/LUNs, then READ CAPACITY and READ(10/16) for GPT sectors. Reject every write, UNMAP, format, reset, or erase command in a first reader.
6. Decode GPT entries from a buffer and compare them only with the already-saved partition inventory. Do not add partition writes, loader execution, or a device test to this offline phase.

## Current code and readiness

`mtkloader/mtkloader.c` keeps the Chopin smoke path out of the MSDC/eMMC code and embeds a small local payload. The root-image loader uses a block-device callback and parses GPT/APFS sizes using the device logical block size (512 or 4096), with GPT header and entry-array CRC checks and an XNU-window bounds check. Its only production callback remains the legacy MSDC/eMMC reader. The callback-driven UFSHCI prototype and `ufs_hci_block_provider.h` now connect at the block-storage interface for host simulation, but are not included in the loader build and have no Chopin platform MMIO/DMA/cache mapping or LK ownership proof. The APFS ramdisk in the review image is 4 MiB and contains only the minimal smoke root; the separate full APFS artifact is not loaded by this candidate.

**UFS status: host-tested transport/provider prototype; no target integration.** The evidence supports the controller and dependency inventory, but not a safe Chopin platform wrapper or transfer-list takeover at LK handoff. The full Chopin HakiOS port is not ready for a device test.

## Pure SCSI read helpers added offline (2026-12-01)

`mtkloader/ufs_readonly.h` now contains host-testable, side-effect-free helpers that parse READ CAPACITY(10/16) responses, build READ CAPACITY(16), and build READ(10)/(16) CDB/UPIU data-in requests bounded by LUN capacity. It also serializes one UTRD/UCD/PRDT request, splitting data into at most 256-KiB PRDT entries, and rejects malformed capacity, count overflow, zero-length reads, writes, misaligned UCD addresses, undersized PRDT storage, and ranges outside the LUN. It contains no MMIO, DMA execution, reset, or device I/O and is not connected to `block_storage` or the loader execution path. `tools/test_ufs_readonly.c` passes 23 host tests for the saved Chopin-sized geometry, large-LUN parsing, CDB/UPIU/descriptor field encoding, and rejected cases. The UFS, GPT and APFS host suites pass under AddressSanitizer and UBSan.

This section describes the pure serialization helper only: it does not own DMA buffers/cache lines or access MMIO. The later UFSHCI/provider prototype layers the callback-driven state machine and block interface over it, configuring a private transfer-list base and polling doorbell completion in a mock. The layers are unit-tested together but are not integrated into the loader or validated against Chopin hardware, so target UFS remains **not integrated** and the candidate remains not ready for a device test.

## Xiaomi MT6893-family kernel repository review and UFSHCI prototype (2026-12-01)

The user-provided `xiaomi-mt6893-dev/kernel_xiaomi_mt6893` repository identifies Chopin (MT6891) among its supported source targets. The relevant public branch is `lineage-23.2`; the repository was previously pinned locally to commit `aeb1327b1c73dfe71c4d0e184e5c1c419ee7291f`. The useful files are Linux kernel implementation references, especially [`ufshcd.c`](https://github.com/xiaomi-mt6893-dev/kernel_xiaomi_mt6893/blob/lineage-23.2/drivers/scsi/ufs/ufshcd.c), [`ufshci.h`](https://github.com/xiaomi-mt6893-dev/kernel_xiaomi_mt6893/blob/lineage-23.2/drivers/scsi/ufs/ufshci.h), and [`ufs.h`](https://github.com/xiaomi-mt6893-dev/kernel_xiaomi_mt6893/blob/lineage-23.2/drivers/scsi/ufs/ufs.h). They confirm the standard register offsets, 32-byte UTRD layout, UCD's 512-byte request and response regions, PRDT descriptors with 256-KiB maximum byte-count fields, the SCSI command-type value, and completion/response checks. Linux source assumes its platform probe, clock/regulator setup, secure-monitor path, initialized link, DMA API, and interrupt machinery; it is not itself a freestanding LK UFS driver and does not prove Chopin LK's live controller state.

That source review caught two real errors in the freestanding serialization prototype: the UTRD command-type field used the native-UFS value rather than SCSI, and response checking did not validate the response/status fields at the right offsets. The UTRD now encodes SCSI + device-to-host; the UPIU task tag is fixed to UTRL slot zero, matching the one slot rung by the prototype. Response validation checks transaction, flags, LUN, tag, response, status, EHS length, residual count, reserved/event fields, and expected response data-segment length. The transfer path now also rejects physical overlap between data, UTRL, and UCD; checks destination-address overflow before issuing each read; and keeps a timed-out in-flight request fail-closed until the doorbell is observed idle. It will then attempt to restore LK's original transfer list without resetting the host.

To allow a stateful provider to be integrated later, `block_storage.read_blocks` now receives a provider context pointer. The existing eMMC callback explicitly ignores it; host GPT/APFS mocks require the context and verify it is forwarded. This prepares the interface for a UFS controller object but does not connect that object to the loader or select it for Chopin.

The shared interface is now in `mtkloader/block_storage.h`. `mtkloader/ufs_hci_block_provider.h` adapts a prepared UFSHCI session to that interface: its open helper opens/claims the already-ready controller, reads and validates capacity, then binds the LUN. Reads check the reported LUN bounds, ask a platform callback to validate/translate the entire destination buffer into a DMA physical range, and issue only the bounded read path. Its close function restores the saved UTRL state. The adapter does not set up clocks, map MMIO, select descriptors for Chopin, or infer a virtual-to-physical mapping.

`tools/test_ufs_hci_readonly.c` simulates an already-ready UFSHCI through callbacks and exercises attach/open, capacity, list swap/restore, direct and block-interface SCSI reads, write-command rejection before MMIO, non-GOOD response rejection, residual-count rejection, LUN-boundary rejection, invalid DMA mapping rejection, and timeout behavior. All 20 checks pass under Clang with `-Wall -Wextra -Werror`, AddressSanitizer, and UBSan. The UFS helper suite (23), GPT suite (6), and APFS suite (7, against the local smoke APFS image) also pass with the same sanitizers. These validate only host-side logic against mocks. They do not validate MediaTek UFSHCI quirks, actual LK UTRL contents/ownership, outstanding task-management activity, host/link power mode, DMA coherency/address reachability, register ordering on MT6891, cache-line alignment/maintenance, timeout recovery, or any Chopin hardware behavior. The provider is not connected to the loader or emitted into the boot image. The full port remains **not ready** for a device test.

## Current full-system artifact availability rechecked (2026-12-01)

The active local D: work trees currently contain only 4-MiB APFS roots for smoke builds; a full `system.apfs` was not found in the inspected D: workspace or Codex outputs. The `ios165` source/sysroot required for a full rebuild is also absent from the inspected active checkout. A prior review records a 2,476,732,416-byte image and hash `d50a5188...c86c12ff`, but that historical artifact could not be rehashed from the current local tree. The protected F: copy was not inspected. See `outputs/chopin-current-artifact-audit-2026-12-01.md`.

The review boot image is still the previously verified 4-MiB smoke artifact; it is not a full HakiOS image. This missing full-system input is now an explicit local build prerequisite alongside UFS transport and safe storage provisioning.

## GPT parser extracted and tested offline (2026-12-01)

The primary-GPT lookup used by `load_system_image()` is now shared through `mtkloader/gpt_readonly.h`, so its production parser can be host-tested directly. Synthetic 512-byte and 4096-byte logical-block tables both locate an `xnusys` partition; the harness also rejects corrupted header/entry CRCs, a partition outside `last_usable_lba`, and an entry array outside the primary metadata bounds. This exercises the LBA-unit handling relevant to Chopin's 4096-byte user LUN without reading or printing the saved device GPT identifiers.

This test proves parser behavior on synthetic images, not correctness of a future UFS transport or validity of any proposed on-device GPT edit. The full APFS image still has no provisioned safe partition, and the userdata-shrink / rollback gate remains open.

## Full-target profile audit (2026-12-01)

The compile guard is needed for more than the missing UFS callback. The source currently has a Chopin-only **smoke** profile and an older generic non-smoke profile; the latter has not been ported to Chopin. The concrete differences are:

| Area | Chopin smoke profile | Non-smoke profile | Full-target state |
|---|---|---|---|
| XNU memory | `0x140000000 + 0x0DAFD0000`, then runtime FDT containment/fixed-reservation guard | `0xC0000000 + 0xFE000000`, explicitly documented for X6826B | Use the Chopin memory map only after LK ownership and range are proven; current constants remain smoke-only. |
| System root | `XNU_ROOT_EMMC=0`; skips block loading and uses the embedded 4-MiB APFS smoke image | Defaults to eMMC/MSDC and expects `xnusys` | No UFS provider and no `xnusys` partition/GPT plan. |
| Device tree identity | Minimal `manufacturer=Xiaomi`, `model=POCO X3 GT (HakiOS smoke)`, `compatible=chopin,mt6891` | Apple identity tables, `platform-name=t8015`, placeholder serial/model/regulatory fields | Full HakiOS identity, required node/property set, and any Apple compatibility expectations have not been reviewed for Chopin. |
| Panic logging | No pstore/pmsg path in smoke | Clears fixed `PANIC_LOG_BASE=0x80100000` and publishes it as `pram` | Address ownership and record format are unverified; do not enable this path on Chopin. |
| Console/display | Smoke suppresses the UART output path and omits video fields | Patches UART, display alpha/framebuffer and console code for X6826B | Chopin panel/UART mappings and patch sites are unverified; keep disabled until each is sourced from Chopin. |
| GIC, CPUs, clocks | One CPU; no GIC/display/touch/clock patch calls in smoke | EOImode patch, multi-CPU setup, touch bring-up and big-core clock changes | PSCI, GIC behavior and per-core state remain unverified; no inherited non-smoke call is valid by default. |

Therefore, adding a UFS callback alone would not make a full Chopin build correct. The guarded full-target path must gain explicit `CHOPIN_TARGET` configuration for memory, generated device tree/identity, root-storage, display, console, interrupt controller, panic logging, CPU startup, and all hardware patches; each value must be derived from Chopin evidence or remain disabled. The compile-time diagnostic names both missing UFS and missing Chopin profile review so removing the guard solely to test storage cannot accidentally select the X6826B profile. No device or backup was touched.

## LK-side UFS evidence (strings only)

An offline ASCII-string inventory of the working copy `lk_a-analysis-copy.img` (SHA-256 `90FCB0FCFEDE67163E5C5F0B1D33820E851A48FFF4DF17D9E93EFF735398C06B`) found UFS-related messages at file offsets `0x7E3AB` (`UFS clear write protect fail!!!`), `0x7E3F4` (`NAND/EMMC/UFS init`), `0xA34EC` (`ufs_aio_init_mphy`), `0xA350A` (`ufs res0 value=...`), and `0xA9060` (`ufs id get failed!!!`). These strings indicate that the LK image contains UFS-related code paths or diagnostics. This was a string scan, not a control-flow trace: it does not prove that the current boot path calls `ufs_aio_init_mphy`, which registers it touches, or whether the HCI/link/PHY remains initialized when the loader runs. Thus it narrows the code search but does not resolve the LK-to-loader UFS state or provide a safe reusable API.

## LK UFS initialization call path (static disassembly)

A Ghidra headless analysis of the same LK working copy provides stronger evidence than the string scan. In its linked image address space:

1. The LK startup code block at `0x48227EA8` calls `FUN_48203840`; the call is unconditional in that block. The entry/caller context before that block is not fully identified in this review.
2. `FUN_48203840` calls `FUN_48203680` at `0x48203880`. The latter contains the `NAND/EMMC/UFS init` diagnostic and conditionally calls `FUN_482711F0` at `0x482036A4` when the storage-selection flag at `0x100056F0` takes the non-error branch. The flag's runtime value is not recoverable from the backup.
3. `FUN_482711F0` calls `FUN_4827021C` at `0x48271206`, then prepares/submits up to three indexed device/LUN-style requests via `FUN_48270CD0` in a loop. The exact selected branch and returned LUN inventory are runtime facts not present in this static file.
4. `FUN_4827021C` calls `FUN_4822139C` at `0x48270336`. That helper is the xref target of the `ufs_aio_init_mphy` diagnostic and performs read/modify/write operations to M-PHY registers. The decompilation names fixed MMIO locations including `0x11FA8038`, `0x11FAB000`, `0x11FA1004`, `0x11FA8138`, and `0x11FAB100`.
5. `FUN_48271D0C` is also called from `FUN_48203680` at `0x482036A8`; it sets up a context at `0x48E00000` and calls lower-level helpers. Its precise type and complete controller contract are not established from this limited trace.

This proves that the LK image contains an active-looking, conditionally selected UFS initialization/read path and that its initialization code writes the M-PHY. It does **not** prove which storage branch executed on this boot, what UFSHCI state is left at the later Android-kernel entry, whether a later handoff path changes it, or that its internal routines are a supported loader API. The controller's use through a 32-bit Thumb LK ABI also cannot be called directly from the current AArch64 loader without an unverified execution-state transition and preservation of LK globals/stack.

The reproducible Ghidra output is in the work evidence files `lk-ufs-xrefs-2026-12-01.txt`, `lk-ufs-functions-2026-12-01.txt`, `lk-ufs-callgraph-2026-12-01.txt`, `lk-ufs-host-init-2026-12-01.txt`, and `lk-ufs-path-2026-12-01.txt`. They were generated from the working copy only; the backup directory was not opened or modified.

### Transfer and DMA layer found in LK

The traced LK UFS request path descends further into these functions:

- `FUN_48270CD0` (`0x48270CD0`) gets a device descriptor, parses a 44-byte response into size/capacity fields, then invokes request helpers. This is a descriptor/capacity query path, not a demonstrated block read.
- `FUN_4826FE30` (`0x4826FE30`) prepares an internal request descriptor, selects request fields from its caller's parameters, invokes `FUN_4826F848` to build transfer segments, and calls `FUN_4826F8D4` to wait for completion. Because the caller-supplied opcode/flags are not fully identified, this trace does not prove the request is read-only.
- `FUN_4826F848` (`0x4826F848`) splits a supplied buffer into chunks of at most `0x40000` bytes (256 KiB), fills transfer descriptors, and calls cache-maintenance helpers for descriptor/buffer addresses. Exact DMA coherency semantics depend on the unidentified helper contracts and memory attributes.
- `FUN_4826F8D4` (`0x4826F8D4`) polls completion/status and contains timeout/error handling; it reads controller state and changes request bookkeeping. This is an internal command engine, not a stable exported ABI.

This shows LK already has a UFS DMA command engine, but directly invoking it from Chopin's AArch64 probe would require the 32-bit Thumb calling context, LK's live controller structures and globals, the correct security/exception level, and proof of the request opcode and side effects. None is established. Copying selected routines would require a real port with explicit read-only command construction and verified DMA/cache rules. The standalone loader therefore still has no safe UFS read implementation.

Reproducible disassembly/decompiler output for this layer is in `../work/device-readonly-review/lk-ufs-reads-2026-12-01.txt` and `../work/device-readonly-review/lk-ufs-transfer-2026-12-01.txt`.

### LK command builders: read, write, and capacity

Targeted Ghidra decompilation found three explicit command constructors in the LK working copy:

| LK function / address | Literal CDB byte set at `request + 0x0D` | Transfer fields | Assessment |
|---|---:|---|---|
| `FUN_4826E9C0` / `0x4826E9C0` | `0x25` | Builds an 8-byte response request; `FUN_48270CD0` parses returned size and block-size fields. | SCSI opcode verified as READ CAPACITY(10); it is a capacity query, not a demonstrated sector read. |
| `FUN_4826EA54` / `0x4826EA54` | `0x28` | Direction field `2`; byte count is `param_5 << 12` (4096-byte units). Called by wrapper `FUN_4826EAC4`. | SCSI opcode verified as READ(10). This is the read-command constructor. |
| `FUN_4826EB14` / `0x4826EB14` | `0x2A` | Direction field `1`; byte count is also `param_5 << 12`. Called by wrapper `FUN_4826EB84`. | SCSI opcode verified as WRITE(10). LK contains a write-capable path. |

The command-byte stores, transfer-direction fields, and length calculation are from the decompilation. Opcode mapping is checked against the local generic Linux SCSI header `include/scsi/scsi_proto.h`, which defines `READ_CAPACITY=0x25`, `READ_10=0x28`, and `WRITE_10=0x2a`. That source checkout is Linux 4.14.186, different from the phone kernel; these are generic SCSI command codes, while the actual LK bytes are independently verified from disassembly. This is stronger than the previous string evidence: it confirms that LK's internal UFS layer has both read and write command constructors. It still does not prove which higher-level partition reader calls these wrappers, nor does it make the functions safe to call from the AArch64 probe. Any future freestanding implementation must build only an explicit READ(10) allowlist and reject WRITE(10), UNMAP, and other mutating commands by construction.

The source of this review is the working copy `lk_a-analysis-copy.img`; relevant analysis logs are `lk-ufs-scsi-callers-2026-12-01.txt` and `lk-ufs-cdb-builders-2026-12-01.txt`.

### Caller-tree follow-up

A fresh Ghidra caller-tree pass checked `FUN_4826EAC4` (the READ(10) wrapper), `FUN_4826EB84` (the WRITE(10) wrapper), and the LK UFS helpers at `0x48271A2C` and `0x48271D50`. Ghidra reports no direct caller references to either wrapper in this analyzed program. The identified boot-time path instead reaches `FUN_48272030` and `FUN_4827244C`, which call `FUN_48271A2C` for a request assembled with literal bytes `0xB5` and `0xEC`, then submit it through `FUN_4826FE30`; this appears to be a descriptor/query-style path, but its protocol semantics were not independently decoded here. The higher-level call chain includes `FUN_4825D8D8` and startup caller `FUN_48221138`. Thus the READ(10)/WRITE(10) constructors are present, but this pass did not connect them to the observed initialization path; indirect calls, another branch, or an unused code path remain possible. Do not treat those helpers as a usable block-read API.

The new reproducible outputs are `work/device-readonly-review/lk-ufs-caller-tree-2026-12-01.txt` and `lk-ufs-function-pointer-scan-2026-12-01.txt`; the latter is only a raw literal-pointer scan of the 8 MiB working copy and does not prove runtime dispatch. No backup image was accessed or modified during this pass.

### Storage-selection flag address check

A read-only Ghidra query for the selector used by `FUN_48203680` confirms its target is `0x100056F0`, outside the analyzed LK payload's mapped range `[0x48200000,0x48377BC0)`. The reference database has three `READ` references to that address (two in `FUN_48203680`, one in `FUN_4826AD54`), but the analyzed payload has no mapped bytes at the target from which to recover its runtime value. The selected storage branch remains unknown without runtime state or a complete view of the LK-managed memory containing that address. See `work/device-readonly-review/lk-storage-flag-2026-12-01.txt`.

## Fail-closed build behavior (2026-12-01)

`mtkloader.c` now rejects every explicit `CHOPIN_TARGET` build unless `CHOPIN_SMOKE` is selected. The guard has no opt-in macro that could accidentally claim an unimplemented platform provider. `tools/build_chopin_smoke.sh` passes both `CHOPIN_TARGET` and `CHOPIN_SMOKE`. This prevents the Chopin target from silently selecting the legacy MSDC/eMMC path. The host-tested UFS transport/provider is still not wired to Chopin MMIO/DMA/cache operations; the full port remains blocked on target integration and unresolved pre-kernel handoff state.

## Chopin system-image storage gate

The saved Chopin by-name inventory has no `xnusys` partition. The local full `system.apfs` review artifact is 2,476,732,416 bytes; `cust` is only 1,073,741,824 bytes, and `super` is the Android dynamic-partition container rather than free raw space. The large `userdata` partition is 243,194,101,760 bytes, but creating a separate HakiOS partition there requires a GPT/data-layout change and a recovery plan. No such change was made, and the full image is not on the phone. Thus a UFS reader alone cannot make the current smoke image boot the full system; a reviewed storage-provisioning plan and later explicitly authorized device write are also prerequisites.

The offline `tools/gpt-carve.py` was changed to require the measured logical block size (512 or 4096) and an explicit new-partition size in bytes. It validates primary and secondary header and entry-array CRCs and writes only sibling `.new` files. This removes its former implicit X6826B assumptions of 512-byte sectors and a 4-GiB partition. No Chopin GPT output was generated: the saved inventory has sizes/names, but no primary/secondary GPT fragment for the UFS user LUN, and the phone is not connected.

## Full APFS staging arithmetic

With the current source's `SYSTEM_PA = XNU_PHYS_BASE + 0x08000000`, `XNU_PHYS_BASE = 0x140000000`, 16-KiB `PAGE_SIZE_MAX`, and local full APFS size 2,476,732,416 bytes, the rounded system span is `0x93A00000`. It would occupy `[0x148000000,0x1DBA00000)`, inside the configured XNU window `[0x140000000,0x21AFD0000)`, leaving `0x3F5D0000` bytes after it for the final DT and boot arguments. The kernel high-water and smoke ramdisk end at `0x144A8A000`, below the system start. This proves only the static arithmetic from current loader constants and the local APFS file size; it does not establish live DRAM ownership, UFS reads, a `xnusys` GPT entry, or successful APFS root mounting.

## Offline build audit (2026-12-01)

The non-smoke root-image path was compiled and linked in `work/chopin-storage-reader-compile/` with `XNU_ROOT_EMMC=0`; the resulting AArch64 ELF is 187,636 bytes (`text=146,976`, `data=1,496`, `bss=39,164`), with `_start` at `0x40080000` and `__loader_end` at `0x400AE900`. This verifies that the generalized block-storage API and APFS-loading path link as an ELF. It does **not** verify Chopin UFS: this configuration still uses the MSDC/eMMC provider, and an explicit `CHOPIN_TARGET` non-smoke build is intentionally rejected at compile time.

The existing XNU 12377 smoke candidate was independently rechecked against the local HyperOS 2.0.205.0 `boot.img` and the exact built loader/payload. The verifier confirmed the Android v2 non-kernel header fields, stock Android ramdisk/second/recovery-DTBO/DTB, and decompressed Android kernel are unchanged; the embedded loader, XNUP Mach-O and 4-MiB smoke APFS image match their source files byte-for-byte. Candidate SHA-256: `93ac4285e7519cee7470ab71c96764aa5cbf0fefc3228d62a020e246583b7b3c`. This remains a **smoke-only local artifact**: it does not load the full APFS system from UFS and has not been run on the phone.

The fail-closed guard was exercised directly: compiling `mtkloader.c` with `CHOPIN_TARGET` and without `CHOPIN_SMOKE` fails at the intended UFS-provider `#error`. The diagnostic is saved in `work/chopin-storage-reader-compile/chopin_full_guard.log`.

## Existing XNU UFSHCI implementation: compatibility audit

The separate local `hakios-main-review/drivers/board/ufshc.c` contains a guarded UFSHCI/SCSI read path. It is useful as a protocol-level design reference, but it is **not a Chopin/LK-ready provider**:

| Existing source behavior | Reusable for Chopin | Chopin-specific mismatch or proof needed |
|---|---|---|
| Standard UFSHCI register offsets and reads of CAP, VER, HCS, HCE, UTRL state | The register-level checks and “refuse unless host/link/list are ready” pattern | Chopin's live FDT places UFSHCI at `0x11270000` with resource size `0x2300`; the reference source maps `0x3000` and obtains the base from its own loader page. Only Chopin-derived base/size may be configured. |
| SCSI CDB whitelist that allows reads and rejects WRITE, UNMAP, FORMAT, reset and query/task commands | The command-allowlist approach and byte-count/CDB consistency checks | The source defaults to LUN 0. Chopin's saved Linux enumeration maps `sda` and `sdb` to 4-MiB LUNs and `sdc` to LUN 2; a system-image read must use a Chopin-verified user LUN, not the source default. |
| `BLOCK=4096` and READ(10)/READ(16) request formatting | The block-size and request-format approach is consistent with Chopin's saved Linux report of 4096-byte logical blocks | Capacity, LUN identity, device-readiness and READ(16) behavior still need validation against the actual Chopin controller/device. |
| One UFSHCI transfer-list slot, UTRD/UCD/PRDT construction, DMA completion polling, and cache handling | Descriptor layout, strict state checks, and whitelist revalidation before ringing a doorbell | The source is designed to temporarily replace a Qualcomm UEFI `UFSDxe` list, including its addresses and takeover/restore contract. Chopin uses MediaTek LK; its list ownership, DMA address width/aperture, coherent mapping and reset/interrupt state are not proven. |
| Controller/link/clock/reset state is observed; the code intentionally avoids controller reset, UIC, clocks and power changes | Requiring inherited initialized state could avoid recreating MTK PHY/clock setup | LK's UFS startup path is present in static disassembly, but the final UFSHCI state at LK's kernel jump is unknown. A boot image being loaded from UFS is evidence of earlier UFS use, not proof that the current list and DMA state can be safely reused. |

No code from that implementation was copied into `mtkloader`. The current loader still has no UFS provider; this audit narrows a possible future implementation to a Chopin-specific, read-only request path with verified inherited controller state and a separate, bounded staging buffer. It does not close the missing `xnusys`/GPT input or pre-kernel memory-ownership blockers.

## Mailbox service architecture found offline (2026-12-01)

A source-to-source review found a viable architectural bridge for the current XNU UFS block layer, separate from the still-missing MT6891 transport:

- `D:\HakiOS\work\hakios-main-review\arch\arm64\boot\src\ufs_block.c` defines an 8-KiB-aligned shared page, partition inventory and one bounded shared buffer. `ufs_service.c:348-470` polls a sequence-numbered request, validates partition/range/count, copies or reads data, and publishes status after a barrier/cache maintenance.
- The firmware implementation is not an interrupt-driven callback. `othercore_start.c:183-200` calls `block_poll()` repeatedly from a dedicated core while the main core runs XNU. The I/O path completes synchronously from XNU's perspective.
- Chopin `mtkloader.c` already has a secondary-core watcher entry and an MMU map: `watcher_main()` maps the UFS MMIO page in the low 1-GiB device region and DRAM as cacheable (`mtkloader.c:2035-2049`); PSCI starts it in `watcher_start()` (`2211-2219`). However, the watcher is compiled out of the smoke configuration and is currently a bounded diagnostic/reset loop, not a persistent storage worker (`2020-2202`, `2682-2689`).
- This proves that an asynchronous mailbox is feasible as a later service architecture, but it adds worker lifetime, PSCI and cache-sharing dependencies. The first full boot should use the existing loader path to read the complete system APFS image into the XNU memory window and present it as `md0`; that removes kernel-time UFS service from the first milestone. The mailbox worker remains an optimization if whole-image staging later proves too slow or memory-constrained. Both approaches still need the same Chopin-specific UFSHCI read transport and validated LK-inherited state or a reviewed initialization path.

Before this architecture can be enabled, all of the following remain required:

1. Establish whether PSCI `CPU_ON` is available and whether its SMC call is valid from the actual loader EL/security state. The current loader's SMC call and core affinity are source facts, not verified runtime Chopin behavior.
2. Implement the shared-page ABI in one authoritative header or prove both copies with size/offset assertions and a generated ABI check. Avoid hand-maintained drift between the XNU driver and mtkloader.
3. Bound and whitelist reads in both sides. The Chopin service must reject writes, unknown opcodes, out-of-range LBA/count, invalid partition IDs, overlapping requests and stale sequence numbers; it must never call reset/erase/task-management paths as an implicit recovery.
4. Use a distinct physical request page, transfer buffer, UTRL and descriptor area that are aligned, cache-maintained and outside LK/XNU/kernel/ramoops/reserved-memory ranges. Runtime availability is not proven by Linux `/proc/iomem`.
5. Make the service loop continue for the entire XNU run and stop only after an explicit return/teardown handshake. The present `XNU_WATCH_SECONDS` expiry takes a diagnostic snapshot and resets; it cannot simply be reused as the disk worker lifetime.
6. Define how the XNU kernel can mount a full HakiOS root. The saved GPT inventory has no `xnusys` partition, and current `userdata` is not a raw, unencrypted partition suitable for an early loader read. No safe system-image location has been provisioned.

This finding changes the implementation direction: adapt the existing mailbox design and watcher-core model instead of wiring the Qualcomm UEFI controller driver directly into the Chopin kernel. It does not make the current artifact a full port and does not remove the UFS-state, memory-ownership, LK handoff or storage-layout gates.

## Live-FDT memory guard added (2026-12-01)

The Chopin build now parses the LK-supplied FDT before loading XNU and fails back to Android unless the configured XNU interval is fully contained in a single top-level `device_type = "memory"` range and no fixed child `reg` under `/reserved-memory` intersects it. The parser validates FDT v17 header bounds, structure/string offsets, token nesting, cell widths, tuple lengths, and address-plus-size overflow. It logs the containing RAM interval only after those checks pass. The guard is compiled for `CHOPIN_TARGET`, including the smoke candidate.

This guard does not infer dynamic `size`-only nodes as fixed allocations, validate LK's private heaps/stacks, or prove what the SMC/ATF/TEE reserved before the Android kernel. The FDT it receives is the runtime tree, but this code has only been compiled and statically reviewed; it has not run on the device. The fixed address `XNU_PHYS_BASE=0x140000000` and size `XNU_MEM_SIZE=0xDAFD0000` remain constants, so any mismatch causes fallback rather than selecting a different range.

## Root-image strategy decision

For the first complete Chopin boot, prefer reading the whole verified HakiOS APFS system partition into the XNU DRAM window before handoff, using the existing `load_system_image()` path with `XNU_ROOT_EMMC=0` semantics, rather than starting with an asynchronous UFS mailbox service. The saved APFS image is 2,476,732,416 bytes; the selected XNU window is 3,425,091,584 bytes, so the image plus the current kernel/ramdisk/DT/boot-args arithmetic fits on paper with about 1.0 GB remaining before accounting for runtime reservations. The earlier 16-KiB rounded system span is `0x93A00000` at `[0x148000000,0x1DBA00000)`, and the system partition would be presented as `md0`.

This is a lower-complexity initial storage path: UFS is used only by the loader's synchronous read loop, so the kernel need not transfer UFS ownership or poll a second-core service while mounting root. It still requires a Chopin read-only UFS backend, a `xnusys` partition and GPT plan, validated DMA/controller state, and runtime-safe DRAM ownership. The arithmetic is not a claim that the available range is safe. If whole-image staging is too slow or runtime memory is insufficient, the mailbox design remains a later optimization after the basic read path is proven.


## Follow-up: LK mblock table decoded from Chopin (2026-12-01)

The live FDT `memory/mblock_info` property was decoded against static analysis of the working LK copy. `FUN_4824a408` writes that property from boot-argument offset `+0x48`, length `0x5818`; `FUN_4824924c` walks the table from byte offset 8 with a 24-byte (six-u32) record stride; and the boot-image address selector `FUN_482296f0` passes the same `+0x48` object to allocator `FUN_48248bf4` (call sites `0x482297c4`, `0x482297fa`, `0x48229828`). The live capture reports 28 entries. Record 28, rank 1, is `[0x140000000,0x23ffff000)`, which contains the full configured XNU interval `[0x140000000,0x21afd0000)`. Record 1, rank 0, is `[0x40000000,0x40080000)`, containing the planned stack and chain stub. This resolves the earlier lack of any LK allocator-map evidence for those intervals. It does not prove that no additional non-mblock firmware reservation or runtime mutation exists, so the availability interpretation remains an evidence-backed inference pending a complete LK ownership trace.

The full port remains **not ready**: no integrated Chopin UFS provider or provisioned `xnusys` image exists; EL and final DTB pointer/relocation remain unknown; and the non-smoke profile still contains legacy non-Chopin behavior. This update is offline analysis only; it does not authorize or perform a device test.


### Runtime mblock guard in the current smoke candidate

The current `CHOPIN_SMOKE` loader now parses the live `memory/mblock_info` property before entering XNU and requires one LK mblock interval to contain the entire configured XNU window. A malformed or absent property, invalid interval, or non-containing table returns control to Android. The check is tied to the captured Chopin record layout and exact LK property/allocator trace; it does not establish every firmware carveout or UFS state. The refreshed candidate was built and structurally verified offline only. See the dated candidate review in the workspace outputs.

The offline allocator trace was extended to `FUN_48248bf4`: it searches the counted mblock entries for a fitting interval, then consumes/splits or shrinks that interval and returns its allocated physical address. This supports reading the captured record 28 as the high memory still available in LK's mblock allocator when the FDT property is copied. Remaining uncertainty is limited to non-mblock firmware reservations or later secure-stage changes; the low and high ranges are no longer being treated as opaque address guesses.

## Current live Android memory capture (2026-12-01 20:34)

A sanitized evidence capture was collected from Android with read-only ADB. The phone reports HyperOS 2.0.205.0 / Android 15, slot _a, flash.locked=1, and verifiedbootstate=green. su was available for the requested reads. This is a separate current-state capture; it does not imply the earlier unlocked/orange state was the same boot.

Memory reg decodes to [0x40000000,0x240000000). The FDT has 32 fixed reserved-memory reg ranges and 14 size-only dynamic requests. The Linux /proc/iomem view calls [0x40000000,0x48080000) System RAM and calls [0x140000000,0x23fffd000) System RAM; both statements describe Android after boot, not which bytes were free at LK handoff.

Alloc-ranges for several size-only requests include the planned loader window, and SSMR/CMA requests include the planned XNU window. The requested sizes are small relative to those allowed bounds, but their selected addresses are not present in the live tree. These alloc-ranges are placement constraints for later OS allocation, not evidence those ranges were consumed by LK. Because HakiOS does not run Android reserved-memory consumers, this is a documented uncertainty, not a proven collision. The LK mblock allocator property independently contains the planned XNU range at capture time.

Dmesg and pstore dmesg-ramoops were readable but had no started-at-EL line or early PSCI/GIC/arch_timer/mblock boot trace. /proc/last_kmsg was empty; pstore contained dmesg-ramoops-0 and pmsg-ramoops-0. Entry EL and final DTB pointer/relocation remain unknown.

Read-only capture archive and full decoded table are in the Codex review outputs. The latest report remains NOT READY for a device test until the full Chopin profile, UFS read path/storage layout, and LK-to-kernel handoff unknowns are resolved or bounded. No device mode change, command execution, or write occurred.

## Rebuilt current smoke candidate (2026-12-01)

The offline build was rerun from the current local HyperOS 2.0.205.0 boot image after the LK mblock guard changes. The full Chopin smoke build script completed and its structural verifier passed. Candidate size is 64,370,688 bytes; SHA-256 is 5f70919f4ad9bcce81aae59d3814972f49009e8084d34c9d8a828f845fe2defe.

The verifier confirmed unchanged Android v2 header fields except kernel size/digest, byte-identical Android ramdisk/second/recovery-DTBO/DTB, byte-identical decompressed Android Image, exact loader bytes, and exact XNUP Mach-O plus 4-MiB smoke APFS image. The local candidate is copied to the Codex outputs folder for review. This is not the full system boot image and was not run on the phone.

The smoke build emits 18 unused-function/unused-variable warnings because the minimal smoke profile compiles out display, eMMC root loading, GIC patching, touch, CPU-clock, and other full-profile paths. No warning came from the new FDT/mblock parser. The warnings are non-fatal, but they reflect that this build is intentionally not the complete Chopin profile.

Readiness remains NOT READY: standalone Chopin UFS reads, xnusys storage/GPT provision, full-target profile, actual runtime reservations, final DTB pointer, and entry EL/cache/MMU handoff are not proven.

## Storage provisioning gate (2026-12-01)

The full APFS image is 2,476,732,416 bytes (604,671 blocks at 4 KiB). The saved user LUN inventory reports 62,480,384 blocks and maps userdata to sdc75, super to sdc61, and cust to sdc73. It contains no xnusys partition. A sanitized read-only sysfs capture maps start and size for all 76 sdc partitions; all starts/sizes align to 4-KiB LBA units, named partition sizes match the by-name inventory, and the intervals do not overlap. Read-only `lpdump` of slot A reports 7,450,214,400 bytes allocated to five logical partitions inside the 9,126,805,504-byte super device, leaving at most 1,676,591,104 gross bytes. That is at least 800,141,312 bytes below the full APFS image, before metadata and alignment overhead, so the current super layout cannot store the full image. The primary and backup GPT headers and arrays were then read-only captured: all CRCs validate, the arrays match byte-for-byte, and all 76 entries match the sysfs map. One existing inconsistency remains: `first_usable_lba=34`, while `misc` starts at LBA 8. The `/data` mount is F2FS over device-mapper with `inlinecrypt`; read-only `df` reports 19% use, but that does not prove a safe shrink. The repository's F2FS resize helper had an incorrect arm64 `O_DIRECTORY` flag, now corrected and compiled locally; it was not run. An Android common 4.19 branch has the resize ioctl, but the device's custom kernel implementation is unverified. Sanitized GPT outputs, the sysfs map, hypothetical userdata-tail arithmetic, and the super summary are in review outputs. No phone data was changed. See docs/chopin-storage-provisioning-gate.md.
