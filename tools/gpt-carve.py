#!/usr/bin/env python3
"""Create offline primary/secondary GPT edits from captured image fragments.

Usage:
  gpt-carve.py PRIMARY_FRAGMENT SECONDARY_FRAGMENT TOTAL_LBAS \
    --logical-block-size 512|4096 --new-size-bytes BYTES

The input fragments and the resulting .new files are local files. This program never opens a
device. All storage geometry and the new partition size are mandatory inputs: older releases
silently assumed the X6826B's 512-byte eMMC sectors and 4-GiB xnusys partition, which must not be
carried over to Chopin's 4096-byte UFS or any other device. The secondary fragment must be a tail
ending at the declared final LBA; its entry-array location comes from the backup header, so any
gap between that array and the backup header is preserved.
"""
import argparse
import binascii
import struct
import uuid
from pathlib import Path


NEW_TYPE = uuid.UUID("7c3457ef-0000-11aa-aa11-00306543ecac")  # Apple APFS container


def crc32(data):
    return binascii.crc32(data) & 0xffffffff


def name_of(entry):
    return entry[56:128].decode("utf-16-le").rstrip("\0")


def parse_header(block):
    if len(block) < 92:
        raise ValueError("GPT header block is too short")
    sig, rev, hsize, hcrc, _, mylba, altlba, first, last = struct.unpack_from(
        "<8sIIIIQQQQ", block, 0
    )
    if sig != b"EFI PART":
        raise ValueError("not a GPT header")
    if hsize < 92 or hsize > len(block):
        raise ValueError(f"invalid GPT header size {hsize}")
    if struct.unpack_from("<I", block, 20)[0] != 0:
        raise ValueError("GPT header reserved field is not zero")
    guid = block[56:72]
    entlba, nent, entsize, entcrc = struct.unpack_from("<QIII", block, 72)
    checked = bytearray(block[:hsize])
    struct.pack_into("<I", checked, 16, 0)
    if crc32(checked) != hcrc:
        raise ValueError("GPT header checksum mismatch")
    if nent == 0 or entsize < 128 or entsize % 8:
        raise ValueError("invalid GPT entry geometry")
    return dict(rev=rev, hsize=hsize, mylba=mylba, altlba=altlba, first=first,
                last=last, guid=guid, entlba=entlba, nent=nent, entsize=entsize,
                hcrc=hcrc, entcrc=entcrc, raw=bytes(block[:hsize]))


def build_header(h, entries, sector_size, mylba, altlba, entlba):
    # Preserve any vendor extension bytes beyond the standard 92-byte header.
    out = bytearray(h["raw"])
    struct.pack_into("<I", out, 16, 0)
    struct.pack_into("<QQQQ", out, 24, mylba, altlba, h["first"], h["last"])
    out[56:72] = h["guid"]
    struct.pack_into("<QIII", out, 72, entlba, h["nent"], h["entsize"], crc32(entries))
    struct.pack_into("<I", out, 16, crc32(out))
    return bytes(out).ljust(sector_size, b"\0")


def read_entries(fragment, header, sector_size, label, fragment_start_lba=0):
    count = header["nent"] * header["entsize"]
    start = (header["entlba"] - fragment_start_lba) * sector_size
    end = start + count
    if header["entlba"] < fragment_start_lba or start < 0 or end > len(fragment):
        raise ValueError(f"{label} entry array is outside the supplied fragment")
    entries = bytes(fragment[start:end])
    if crc32(entries) != header["entcrc"]:
        raise ValueError(f"{label} GPT entry-array checksum mismatch")
    return entries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("primary_fragment", type=Path)
    parser.add_argument("secondary_fragment", type=Path)
    parser.add_argument("total_lbas", type=int)
    parser.add_argument("--logical-block-size", type=int, choices=(512, 4096), required=True,
                        help="logical sector size measured for this exact target")
    parser.add_argument("--new-size-bytes", type=int, required=True,
                        help="target partition size in bytes, derived from the local image and policy")
    parser.add_argument("--first-usable-lba", type=int,
                        help="lower an out-of-range existing partition into GPT's usable range (offline candidate only)")
    parser.add_argument("--shrink-partition", default="userdata")
    parser.add_argument("--new-name", default="xnusys")
    parser.add_argument("--align-bytes", type=int, default=1024 * 1024)
    args = parser.parse_args()

    sector = args.logical_block_size
    if args.total_lbas < 4 or args.total_lbas >= 1 << 64:
        parser.error("total_lbas is outside the supported range")
    if args.new_size_bytes <= 0 or args.new_size_bytes % sector:
        parser.error("new-size-bytes must be positive and divisible by the logical block size")
    if args.align_bytes < sector or args.align_bytes % sector:
        parser.error("align-bytes must be at least one logical block and block-aligned")
    align_lbas = args.align_bytes // sector
    if align_lbas & (align_lbas - 1):
        parser.error("align-bytes / logical-block-size must be a power of two")
    new_lbas = args.new_size_bytes // sector

    pri = bytearray(args.primary_fragment.read_bytes())
    sec = bytearray(args.secondary_fragment.read_bytes())
    if len(pri) < 2 * sector or len(pri) % sector or len(sec) < 2 * sector or len(sec) % sector:
        parser.error("primary and secondary fragments must contain whole logical blocks")

    if pri[sector:sector + 8] == b"EFI PART":
        primary_start_lba = 0
        primary_header_offset = sector
    elif pri[:8] == b"EFI PART":
        primary_start_lba = 1
        primary_header_offset = 0
    else:
        parser.error("primary fragment must start at LBA 0 or LBA 1 and contain the primary GPT header")
    primary_header = parse_header(pri[primary_header_offset:primary_header_offset + sector])
    if primary_header["mylba"] != 1 or primary_header["altlba"] != args.total_lbas - 1:
        parser.error("primary GPT header LBAs do not match total_lbas")
    original_first_usable = primary_header["first"]
    if args.first_usable_lba is not None:
        if not (2 <= args.first_usable_lba <= original_first_usable):
            parser.error("first-usable-lba may only lower the existing value and must be at least LBA 2")
        primary_header["first"] = args.first_usable_lba
    if not (2 <= primary_header["first"] <= primary_header["last"] < args.total_lbas - 1):
        parser.error("GPT usable-LBA range is invalid")
    entries_raw = read_entries(pri, primary_header, sector, "primary", primary_start_lba)

    backup_header = parse_header(sec[-sector:])
    if backup_header["mylba"] != args.total_lbas - 1 or backup_header["altlba"] != 1:
        parser.error("secondary GPT header LBAs do not match total_lbas")
    for key in ("rev", "hsize", "last", "nent", "entsize", "guid"):
        if backup_header[key] != primary_header[key]:
            parser.error(f"primary and secondary GPT {key} differs")
    if backup_header["first"] != original_first_usable:
        parser.error("primary and secondary GPT first usable LBA differs")
    backup_header["first"] = primary_header["first"]
    primary_entry_bytes = primary_header["nent"] * primary_header["entsize"]
    primary_entry_sectors = (primary_entry_bytes + sector - 1) // sector
    if (primary_header["entlba"] < 2 or
            primary_header["entlba"] + primary_entry_sectors > primary_header["first"]):
        parser.error("primary GPT entry array overlaps the header or usable-LBA range")
    entry_bytes = backup_header["nent"] * backup_header["entsize"]
    entry_sectors = (entry_bytes + sector - 1) // sector
    secondary_base_lba = args.total_lbas - len(sec) // sector
    if len(sec) // sector > args.total_lbas:
        parser.error("secondary fragment is larger than the declared disk")
    if backup_header["entlba"] < secondary_base_lba:
        parser.error("backup GPT entry array begins before the supplied secondary fragment")
    backup_entries_offset = (backup_header["entlba"] - secondary_base_lba) * sector
    if backup_entries_offset + entry_bytes > len(sec) - sector:
        parser.error("backup GPT entry array is outside the supplied secondary fragment")
    backup_entries_raw = bytes(sec[backup_entries_offset:backup_entries_offset + entry_bytes])
    if crc32(backup_entries_raw) != backup_header["entcrc"]:
        parser.error("secondary GPT entry-array checksum mismatch")
    if backup_header["entlba"] + entry_sectors > args.total_lbas - 1:
        parser.error("secondary GPT entry array overlaps the backup header")
    if backup_entries_raw != entries_raw:
        parser.error("primary and secondary GPT entry arrays differ")

    entry_size = primary_header["entsize"]
    entries = [bytearray(entries_raw[i * entry_size:(i + 1) * entry_size])
               for i in range(primary_header["nent"])]
    used = []
    unique_guids = set()
    for e in entries:
        if e[:16] == b"\0" * 16:
            continue
        name = name_of(e)
        unique_guid = bytes(e[16:32])
        start, end = struct.unpack_from("<QQ", e, 32)
        if unique_guid == b"\0" * 16 or unique_guid in unique_guids:
            parser.error("GPT contains a zero or duplicate partition unique GUID")
        unique_guids.add(unique_guid)
        if start < primary_header["first"] or end > primary_header["last"] or end < start:
            parser.error(f"partition {name!r} lies outside the usable-LBA range")
        used.append((name, start, end))
    ordered = sorted(used, key=lambda item: item[1])
    for left, right in zip(ordered, ordered[1:]):
        if left[2] >= right[1]:
            parser.error(f"existing partitions {left[0]!r} and {right[0]!r} overlap")
    print(f"{len(used)} partitions; logical block size {sector} bytes; "
          f"usable LBAs {primary_header['first']}..{primary_header['last']}" +
          (f" (lowered from {original_first_usable} in this offline candidate)"
           if primary_header["first"] != original_first_usable else ""))

    victims = [i for i, e in enumerate(entries) if name_of(e) == args.shrink_partition]
    frees = [i for i, e in enumerate(entries) if e[:16] == b"\0" * 16]
    if len(victims) != 1:
        parser.error(f"expected one {args.shrink_partition!r} partition, found {len(victims)}")
    if any(name == args.new_name for name, _, _ in used):
        parser.error(f"partition name {args.new_name!r} already exists")
    if not frees:
        parser.error("GPT has no free partition entry")
    victim = victims[0]
    free = frees[0]
    vstart, vend = struct.unpack_from("<QQ", entries[victim], 32)
    if vstart < primary_header["first"] or vend > primary_header["last"] or vend < vstart:
        parser.error("shrink partition lies outside the GPT usable-LBA range")

    new_start = (vend + 1 - new_lbas) & ~(align_lbas - 1)
    new_end = vend
    if new_start <= vstart + align_lbas:
        parser.error("not enough room in the shrink partition after alignment")
    for name, start, end in used:
        if name != args.shrink_partition and not (end < new_start or start > new_end):
            parser.error(f"{name} overlaps the proposed range {new_start}..{new_end}")

    struct.pack_into("<QQ", entries[victim], 32, vstart, new_start - 1)
    new_entry = entries[free]
    new_entry[:16] = NEW_TYPE.bytes_le
    new_guid = uuid.uuid4()
    while new_guid.bytes_le in unique_guids:
        new_guid = uuid.uuid4()
    new_entry[16:32] = new_guid.bytes_le
    struct.pack_into("<QQQ", new_entry, 32, new_start, new_end, 0)
    encoded_name = args.new_name.encode("utf-16-le")
    if len(encoded_name) > 72:
        parser.error("new partition name exceeds GPT's 36 UTF-16 code units")
    new_entry[56:128] = encoded_name.ljust(72, b"\0")

    print(f"{args.shrink_partition}: {vstart}..{new_start - 1}")
    print(f"{args.new_name}: {new_start}..{new_end} ({(new_end - new_start + 1) * sector} bytes)")

    new_entries = b"".join(bytes(e) for e in entries)
    pri_entries_start = (primary_header["entlba"] - primary_start_lba) * sector
    pri[pri_entries_start:pri_entries_start + len(new_entries)] = new_entries
    pri[primary_header_offset:primary_header_offset + sector] = build_header(
        primary_header, new_entries, sector, 1, args.total_lbas - 1, primary_header["entlba"])

    backup_entries_lba = backup_header["entlba"]
    sec[backup_entries_offset:backup_entries_offset + len(new_entries)] = new_entries
    sec[-sector:] = build_header(backup_header, new_entries, sector, args.total_lbas - 1,
                                 1, backup_entries_lba)

    pri_out = Path(str(args.primary_fragment) + ".new")
    sec_out = Path(str(args.secondary_fragment) + ".new")
    pri_out.write_bytes(pri)
    sec_out.write_bytes(sec)
    print(f"written local files: {pri_out} and {sec_out}")


if __name__ == "__main__":
    main()
