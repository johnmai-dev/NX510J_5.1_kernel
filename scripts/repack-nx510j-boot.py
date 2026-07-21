#!/usr/bin/env python3
"""Repack an NX510J Android boot image while preserving its proven layout."""

import argparse
import hashlib
import os
import pathlib
import struct
import tempfile

ANDROID_MAGIC = b"ANDROID!"
ARM64_MAGIC = 0x644D5241
HEADER_SIZE = 608


def roundup(value: int, align: int) -> int:
    return (value + align - 1) // align * align


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Replace only the fixed-size kernel slot in a proven NX510J boot image"
    )
    parser.add_argument("--template", required=True, type=pathlib.Path)
    parser.add_argument("--image", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    parser.add_argument(
        "--keep-arm64-header",
        action="store_true",
        help="do not zero arm64 Image image_size/flags fields at offsets 16/24",
    )
    args = parser.parse_args()

    template = args.template.read_bytes()
    image = bytearray(args.image.read_bytes())

    if len(template) < HEADER_SIZE or template[:8] != ANDROID_MAGIC:
        raise SystemExit(f"{args.template}: not a legacy Android boot image")
    if len(image) < 64:
        raise SystemExit(f"{args.image}: too small to be an arm64 Image")
    if struct.unpack_from("<I", image, 56)[0] != ARM64_MAGIC:
        raise SystemExit(f"{args.image}: arm64 Image magic missing at offset 56")

    (
        kernel_slot,
        kernel_addr,
        ramdisk_size,
        ramdisk_addr,
        second_size,
        second_addr,
        tags_addr,
        page_size,
        dt_size,
        unused,
    ) = struct.unpack_from("<10I", template, 8)

    if page_size == 0 or page_size & (page_size - 1):
        raise SystemExit(f"invalid boot page size: {page_size}")
    kernel_offset = page_size
    ramdisk_offset = kernel_offset + roundup(kernel_slot, page_size)
    second_offset = ramdisk_offset + roundup(ramdisk_size, page_size)
    dt_offset = second_offset + roundup(second_size, page_size)
    expected_minimum = dt_offset + dt_size

    if len(template) < expected_minimum:
        raise SystemExit(
            f"template truncated: {len(template)} bytes, expected at least {expected_minimum}"
        )
    if len(image) > kernel_slot:
        raise SystemExit(
            f"Image is {len(image)} bytes but template kernel slot is {kernel_slot} bytes"
        )

    # NX510J aboot-compatible images used during bring-up have these fields zero.
    if not args.keep_arm64_header:
        struct.pack_into("<Q", image, 16, 0)
        struct.pack_into("<Q", image, 24, 0)

    output = bytearray(template)
    output[kernel_offset : kernel_offset + kernel_slot] = (
        image + bytes(kernel_slot - len(image))
    )

    # Keep every boot header byte, including the legacy/stale ID, identical to
    # the proven template. The NX510J bootloader accepts this exact convention.
    if output[:page_size] != template[:page_size]:
        raise SystemExit("internal error: Android boot header changed")
    if output[ramdisk_offset:] != template[ramdisk_offset:]:
        raise SystemExit("internal error: ramdisk/second/dt tail changed")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary_name = tempfile.mkstemp(
        prefix=args.output.name + ".", suffix=".tmp", dir=args.output.parent
    )
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(output)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary_name, args.output)
    except BaseException:
        try:
            os.unlink(temporary_name)
        except FileNotFoundError:
            pass
        raise

    print(f"template={args.template}")
    print(f"image={args.image}")
    print(f"output={args.output}")
    print(f"page_size={page_size}")
    print(f"kernel_slot={kernel_slot}")
    print(f"input_image_size={len(image)}")
    print(f"ramdisk_size={ramdisk_size} ramdisk_offset={ramdisk_offset}")
    print(f"second_size={second_size} second_addr=0x{second_addr:x}")
    print(f"dt_size={dt_size} dt_offset={dt_offset}")
    print(f"output_size={len(output)}")
    print(f"output_sha256={sha256(output)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
