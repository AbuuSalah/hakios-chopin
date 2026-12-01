#!/usr/bin/env python3
"""Chopin-only chainboot entry using the size of the supplied stock boot image."""
import os
import sys
import chainboot

if len(sys.argv) < 4:
    raise SystemExit("usage: chainboot_chopin.py STOCK_BOOT LOADER OUT [XNUP_PAYLOAD]")

# Stock HyperOS boot.img is the pre-sized 128 MiB boot partition image for this ROM.
chainboot.BOOT_PARTITION = os.path.getsize(sys.argv[1])
chainboot.main()
