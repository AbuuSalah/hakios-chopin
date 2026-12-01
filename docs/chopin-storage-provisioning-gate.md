# Chopin UFS system-image partition gate

## Known quantities

The saved by-name inventory maps the user LUN to sdc and reports a 4,096-byte logical block size. The device exposes 62,480,384 logical blocks (255,919,652,864 bytes).

| Entry | Current mapping | Capacity | 4-KiB blocks |
|---|---|---:|---:|
| userdata | sdc75 | 243,194,101,760 bytes | 59,373,560 |
| super | sdc61 | 9,126,805,504 bytes | 2,228,224 |
| cust | sdc73 | 1,073,741,824 bytes | 262,144 |
| Full HakiOS system APFS image | local file only | 2,476,732,416 bytes | 604,671 |

The saved by-name inventory has no xnusys entry. The image size is a hard lower bound for a direct raw partition; filesystem slack and any update strategy would need additional space.

## What is established

- The full APFS system image is larger than cust and much larger than the remaining capacity of boot-related partitions.
- super is an Android dynamic-partition container. A read-only `lpdump` of slot A reports 7,450,214,400 bytes across its five logical partitions, leaving at most 1,676,591,104 gross bytes by subtraction from the 9,126,805,504-byte block device. The full APFS image needs 2,476,732,416 bytes, so slot A is short by at least 800,141,312 bytes before metadata and alignment overhead. `super` cannot hold the full image in its current layout.
- userdata is large enough in gross capacity, but it is the Android data partition. Its filesystem, encryption metadata, and remaining free extents are not a safe raw block-image location.
- Earlier printgpt attempts stopped while waiting for BROM/Preloader and produced no GPT table. A later read-only ADB capture obtained the primary and backup headers plus both complete entry arrays from the user LUN. The raw fragments remain in the private working folder; review outputs contain only sanitized metadata.
- The first read-only shell loop for sysfs start/size failed at Android shell parsing. A later single read-only `su -c cat` request successfully captured start and size for all 76 sdc partitions; no block contents were read and no data was written.
- The 512-byte sysfs sector values divide evenly by 8, matching the recorded 4-KiB logical block size. All named partition sizes match the independent by-name size inventory, and the resulting intervals do not overlap.
- Both GPT header CRCs and both entry-array CRCs validate; primary and backup headers agree on common fields and their entry arrays are byte-identical. All 76 used GPT entries exactly match the sysfs start/size map and none overlap.
- The GPT says `first_usable_lba=34`, but its existing `misc` partition starts at LBA 8. The 4-KiB-logical-block primary entry array occupies LBA 2..5, so lowering `first_usable_lba` to 8 yields a geometrically valid usable range that includes all existing entries. Offline parser compatibility with Chopin's LK/boot chain is still unverified.
- The CSV map and hypothetical userdata-tail arithmetic are available as `chopin-gpt-lba-map-2026-12-01.csv` and `chopin-gpt-offline-boundary-plan-2026-12-01.md` in the review outputs. The arithmetic is not a GPT image and contains no unique GUIDs.
- Read-only `lpdump --slot=0 --json /dev/block/by-name/super` confirms the slot-A logical partition sizes; a sanitized summary is saved as `chopin-super-lpdump-slot-a-2026-12-01.md` in the review outputs. Its subtraction is an upper bound on free space because metadata, alignment and reserved regions consume additional capacity.
- Read-only `/proc/mounts` and `df -k /data` show `/data` on `/dev/block/dm-43`, F2FS with `inlinecrypt`, 237,492,192 KiB total, 43,115,412 KiB used, and 193,904,668 KiB available (19% used). This free-space count does not prove that an F2FS shrink, encryption mapping, or GPT change is recoverable.
- An offline scan of the uncompressed Linux Image from the local HyperOS 2.0.205.0 boot image confirms the ARM64 Image header and F2FS-related strings, including two `resize_fs` occurrences. It did not find the complete `F2FS_IOC_RESIZE_FS` immediate byte pattern or resize diagnostics. A stripped-kernel byte scan cannot establish whether the ioctl is implemented, how this custom kernel handles it, or whether encrypted `/data` can be safely shrunk. The sanitized scan report is `chopin-kernel-f2fs-binary-audit-2026-12-01.md` in review outputs.
- The pinned `xiaomi-mt6893-dev/kernel_xiaomi_mt6893` source tree (commit `aeb1327b1c73dfe71c4d0e184e5c1c419ee7291f`) targets Chopin/MT6891 and has `F2FS_IOC_RESIZE_FS` dispatch in `fs/f2fs/file.c`. Its `fs/f2fs/gc.c` shrink path requires section alignment, frees trailing segments, freezes the filesystem, then updates superblock/checkpoint metadata; failures in the later phase can mark the filesystem as needing fsck. This is useful source evidence, but it does not establish that the installed HyperOS kernel binary is built from this commit or that the required feature/configuration is present.
- `tools/android/f2fs-resize.c` issues the mutating `F2FS_IOC_RESIZE_FS` for a numeric target. Static review found and fixed its arm64 `O_DIRECTORY` constant (from `040000` to `00200000`); the tool compiles locally as static AArch64 and was not run on the phone. Android common's 4.19 F2FS source has a resize implementation that rejects a target larger than the current filesystem before its write path, but the phone's custom 4.19.357 kernel has not been proven identical. This is not authorization to run the helper.

## Offline GPT candidate and why it is not ready to apply

An offline candidate has now been generated from the private GPT capture fragments. It lowers `first_usable_lba` to 8, shrinks the userdata entry at its tail, and adds a 2,685,370,368-byte `xnusys` entry. Its usable range includes all 77 entries; the primary/backup arrays match and all header and array CRCs validate. The APFS image fits with about 199 MB of slack. The `.new` raw fragments stay in the private working folder; the sanitized geometry and checks are in `chopin-gpt-xnusys-offline-candidate-review-2026-12-01.md` in review outputs.

This is an offline review candidate, not a ready-to-apply GPT edit. The candidate shortens `/data`, which is mounted as F2FS over device-mapper with `inlinecrypt`. The exact installed-kernel F2FS implementation/configuration, section geometry, device-mapper/encryption behavior during shrink, a complete userdata backup, and a proven rollback are still missing. LK/boot-chain behavior with a corrected `first_usable_lba` also remains unknown. No filesystem, partition, or GPT on the phone was changed.

## Read-only inputs required to close this gate

Before considering a GPT candidate for any later review, close these remaining items:

1. Establish that Chopin's boot-chain GPT parsers accept `first_usable_lba=8` for this 4-KiB logical-block layout.
2. Verify the exact F2FS resize implementation and configuration in the installed kernel, its section size and the `/data` mapping; design a recoverable shrink/rollback for `/data`, or identify another image location with at least 604,671 4-KiB blocks.
3. The current slot-A `super` layout is already ruled out by its gross-capacity upper bound; it is at least 800,141,312 bytes too small.
4. The offline candidate is already generated and structurally validated. Do not apply it until the preceding kernel, filesystem, boot-chain and recovery gates are closed.

Until those items are resolved, the full system cannot be provisioned for the current loader design. UFS transport is also still unimplemented. The current smoke image remains only a local review artifact, and device-test readiness remains NOT READY.
