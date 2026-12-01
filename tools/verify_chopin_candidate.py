#!/usr/bin/env python3
"""Verify a local Chopin chainboot image and its XNUP kernel/ramdisk payload."""
import argparse
import gzip
import hashlib
import struct
from pathlib import Path


def sha(data):
    return hashlib.sha256(data).hexdigest()


def parse_boot(path):
    data = Path(path).read_bytes()
    if data[:8] != b"ANDROID!":
        raise ValueError(f"{path}: missing Android boot magic")
    kernel_size = struct.unpack_from("<I", data, 8)[0]
    ramdisk_size = struct.unpack_from("<I", data, 16)[0]
    second_size = struct.unpack_from("<I", data, 24)[0]
    page, version = struct.unpack_from("<II", data, 36)
    if version != 2 or page < 2048:
        raise ValueError(f"{path}: expected Android boot header v2")
    rdo_size = struct.unpack_from("<I", data, 1632)[0]
    dtb_size = struct.unpack_from("<I", data, 1648)[0]
    align = lambda n: (n + page - 1) // page * page
    off = page
    sections = {}
    for name, size in (("kernel", kernel_size), ("ramdisk", ramdisk_size),
                       ("second", second_size), ("rdo", rdo_size), ("dtb", dtb_size)):
        sections[name] = data[off:off + size]
        if len(sections[name]) != size:
            raise ValueError(f"{path}: truncated {name} section")
        off += align(size)
    return data, page, sections


def parse_xnup(payload):
    if len(payload) < 32 or struct.unpack_from("<I", payload)[0] != 0x50554E58:
        raise ValueError("XNUP magic is invalid")
    if struct.unpack_from("<I", payload, 4)[0] != len(payload) - 8:
        raise ValueError("XNUP length does not cover its data")
    entries = {}
    pos = 8
    while pos + 24 <= len(payload):
        header = payload[pos:pos + 24]
        if not any(header):
            if pos + 24 != len(payload):
                raise ValueError("XNUP has data after its terminator")
            return entries
        raw_name = header[:16]
        name = raw_name.split(b"\0", 1)[0].decode("ascii")
        size, reserved = struct.unpack_from("<II", header, 16)
        if not name or name in entries or reserved != 0:
            raise ValueError(f"XNUP entry header is invalid at {pos:#x}")
        start = pos + 24
        end = start + size
        if end > len(payload):
            raise ValueError(f"XNUP entry {name} is truncated")
        entries[name] = payload[start:end]
        pos = start + ((size + 15) & ~15)
    raise ValueError("XNUP terminator is absent")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--stock", required=True)
    ap.add_argument("--candidate", required=True)
    ap.add_argument("--loader", required=True)
    ap.add_argument("--payload", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--ramdisk", required=True)
    args = ap.parse_args()

    stock, stock_page, stock_sections = parse_boot(args.stock)
    candidate, page, candidate_sections = parse_boot(args.candidate)
    if page != stock_page:
        raise ValueError("boot page size changed")
    header = bytearray(candidate[:page])
    stock_header = bytearray(stock[:stock_page])
    header[8:12] = stock_header[8:12]
    header[576:608] = stock_header[576:608]
    if header != stock_header:
        raise ValueError("a boot-header field besides kernel size/SHA changed")
    for name in ("ramdisk", "second", "rdo", "dtb"):
        if candidate_sections[name] != stock_sections[name]:
            raise ValueError(f"stock Android {name} bytes changed")
    digest = hashlib.sha1()
    for name in ("kernel", "ramdisk", "second", "rdo", "dtb"):
        part = candidate_sections[name]
        digest.update(part)
        digest.update(struct.pack("<I", len(part)))
    if candidate[576:608] != digest.digest() + bytes(12):
        raise ValueError("Android boot image SHA-1 header does not match")

    blob = gzip.decompress(candidate_sections["kernel"])
    original_image = gzip.decompress(stock_sections["kernel"])
    android_size = struct.unpack_from("<Q", blob, 0x28)[0]
    payload_off = struct.unpack_from("<Q", blob, 0x30)[0]
    linux_image = blob[0x40000:0x40000 + android_size]
    if android_size != len(linux_image) or linux_image != original_image:
        raise ValueError("embedded Android Image is not byte-identical to stock")
    if payload_off != 0x40000 + ((len(linux_image) + 15) & ~15):
        raise ValueError("XNUP offset does not follow the original Image")
    loader = Path(args.loader).read_bytes()
    if (blob[:0x10] != loader[:0x10] or blob[0x18:0x28] != loader[0x18:0x28]
            or blob[0x38:len(loader)] != loader[0x38:]):
        raise ValueError("loader bytes differ from the built loader")
    if blob[len(loader):0x40000] != bytes(0x40000 - len(loader)):
        raise ValueError("loader padding is not zero-filled")
    payload = Path(args.payload).read_bytes()
    if blob[payload_off:payload_off + len(payload)] != payload:
        raise ValueError("XNUP bytes differ from the packed payload")
    if struct.unpack_from("<Q", blob, 8)[0] != 0x80000:
        raise ValueError("loader ARM64 text_offset changed")
    if struct.unpack_from("<Q", blob, 0x10)[0] < payload_off + len(payload):
        raise ValueError("loader Image size does not cover XNUP")

    entries = parse_xnup(payload)
    if set(entries) != {"kernel", "ramdisk"}:
        raise ValueError(f"unexpected XNUP entries: {sorted(entries)}")
    xnu = Path(args.kernel).read_bytes()
    ramdisk = Path(args.ramdisk).read_bytes()
    if entries["kernel"] != xnu or xnu[:4] != b"\xcf\xfa\xed\xfe":
        raise ValueError("XNUP kernel does not match the built ARM64 Mach-O")
    if entries["ramdisk"] != ramdisk:
        raise ValueError("XNUP ramdisk does not match the APFS image")
    if len(candidate) > len(stock):
        raise ValueError("candidate exceeds the stock boot image size")

    print(f"Android v2 header: page={page}; non-kernel fields unchanged")
    print("Stock Android ramdisk, second, recovery DTBO and DTB: byte-identical")
    print(f"Stock Android kernel Image: byte-identical after decompression ({len(original_image)} bytes)")
    print(f"Loader: exact built copy ({len(loader)} bytes); XNUP offset={payload_off:#x}")
    print(f"XNUP: exact Mach-O ({len(xnu)} bytes) plus APFS ramdisk ({len(ramdisk)} bytes)")
    print(f"Candidate: {len(candidate)} bytes; SHA-256 {sha(candidate)}")
    print(f"Mach-O SHA-256 {sha(xnu)}; APFS SHA-256 {sha(ramdisk)}")


if __name__ == "__main__":
    main()
