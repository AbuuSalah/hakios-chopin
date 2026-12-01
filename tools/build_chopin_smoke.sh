#!/usr/bin/env bash
# Offline-only reproducible build and structural checks for the Chopin smoke candidate.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HAKIOS_ROOT="$(cd "$ROOT/../.." && pwd)"
OUT="$ROOT/work/chopin-smoke-xnu12377"
AVBTOOL="${AVBTOOL:-$ROOT/work/avbtool-aosp.py}"
STOCK="$HAKIOS_ROOT/root/hyperos-2.0.205.0-v1.1/images/boot.img"
XNU_REPO="$HAKIOS_ROOT/work/hakios-main-review"
XNU_SRC="$HAKIOS_ROOT/work/xnu-12377-hakios"
XNUDEPS="$HAKIOS_ROOT/work/xnu-12377-hakios-deps"
MACH="$XNU_SRC/BUILD/obj/DEVELOPMENT_ARM64_CHOPIN/mach.development.chopin"
ROOTFS="$HAKIOS_ROOT/work/hakios-chopin-port/userland/root"
ROOT_IMAGE="$OUT/hakios-minimal-root.apfs"
DARWIN_RENOIR="$HAKIOS_ROOT/work/hakios-chopin-port"
DARWIN_SDK="$XNUDEPS/sdk/iPhoneOS16.5.xnu.sdk"
THEOS="$HAKIOS_ROOT/work/toolchain/theos-bootstrap"

DARWIN_RENOIR="$DARWIN_RENOIR" DARWIN_SDK="$DARWIN_SDK" THEOS="$THEOS" \
  BUILD_CONFIG=build.config.chopin XNU_SRC="$XNU_SRC" XNUDEPS="$XNUDEPS" JOBS="${JOBS:-8}" \
  "$XNU_REPO/kernel/build.sh" "-j${JOBS:-8}"
[ -f "$MACH" ] || { echo "missing Chopin XNU kernel: $MACH" >&2; exit 1; }
[ -f "$AVBTOOL" ] || { echo "missing AOSP avbtool: $AVBTOOL (set AVBTOOL to an existing local copy)" >&2; exit 1; }
[ -d "$ROOTFS" ] || { echo "missing local HakiOS root tree: $ROOTFS" >&2; exit 1; }
python3 "$ROOT/tools/apfs/mkapfs.py" -z -o "$ROOT_IMAGE" "hakios=$ROOTFS"
python3 "$ROOT/tools/apfs/verify.py" sample "$ROOT_IMAGE" "$ROOTFS"
python3 "$ROOT/xnuloader/mkpayload.py" -o "$OUT/chopin-xnu12377-kernel-ramdisk.xnup" \
  "kernel=$MACH" "ramdisk=$ROOT_IMAGE"

"$ROOT/mtkloader/build.sh" -DCHOPIN_TARGET -DCHOPIN_SMOKE
ld.lld -T "$ROOT/mtkloader/link.ld" \
  "$ROOT/mtkloader/start.o" "$ROOT/mtkloader/mtkloader.o" \
  -o "$OUT/mtkloader.elf"
python3 "$ROOT/tools/chainboot_chopin.py" \
  "$STOCK" "$ROOT/mtkloader/mtkloader.bin" \
  "$OUT/chopin-smoke-xnu12377-candidate.img" \
  "$OUT/chopin-xnu12377-kernel-ramdisk.xnup"
# The stock image is a 128 MiB boot partition image with an AVB hash footer.
# Rebuild an unsigned, deterministic hash footer for this modified image. This
# is suitable only for the already-unlocked development device, never for a
# locked/release device. Keep the Android boot image's own SHA-1 header intact.
python3 "$AVBTOOL" add_hash_footer \
  --image "$OUT/chopin-smoke-xnu12377-candidate.img" \
  --partition_size "$(stat -c %s "$STOCK")" \
  --partition_name boot --algorithm NONE --hash_algorithm sha256 \
  --salt 68616b696f732d63686f70696e2d6176622d7265766965772d323032362d31322d3032
cp "$OUT/chopin-smoke-xnu12377-candidate.img" "$OUT/boot.img"
python3 "$AVBTOOL" verify_image --image "$OUT/boot.img"
python3 "$ROOT/tools/verify_chopin_candidate.py" \
  --stock "$STOCK" --candidate "$OUT/chopin-smoke-xnu12377-candidate.img" \
  --loader "$ROOT/mtkloader/mtkloader.bin" \
  --payload "$OUT/chopin-xnu12377-kernel-ramdisk.xnup" \
  --kernel "$MACH" --ramdisk "$ROOT_IMAGE"
python3 "$OUT/inspect_xnu.py"
llvm-nm -n "$OUT/mtkloader.elf" | \
  grep -E '(_start$|chain_stub$|chain_stub_end$|__bss_start$|__bss_end$|__loader_end$)'
