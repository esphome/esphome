"""Build an esp_delta_ota patch for `esphome upload --delta-from`.

The format is Espressif's esp_delta_ota one (esp_delta_ota_patch_gen.py): a 64-byte header, then a detools
sequential patch with heatshrink compression::

    0   4   magic 0xfccdde10, little endian
    4   32  SHA-256 of the base app image (the device compares it with its running app)
    36  16  MD5 of the new app image (ESPHome's addition, in the reserved bytes: the upload's checksum)
    52  12  reserved, zero

The device rebuilds the new image from its running app and the patch, writes it to the update slot, and checks the
MD5 of what it wrote before it switches to it.

The detools patch is written here from bsdiff4's matches rather than by detools, which is published only as source::

    1 byte   patch type 0 (sequential) << 4 | compression 4 (heatshrink)
    size     length of the new image
    rest     heatshrink stream (one byte window_sz2 - 4 << 4 | lookahead_sz2 - 3, then the data) of:
               size 0 (no data format), then records until the new image is complete:
               size n, n diff bytes added to the base; size m, m extra bytes; size s, base offset adjustment

A size is a little-endian base-128 number: the first byte has a continuation bit, a sign bit and 6 value bits,
the following bytes a continuation bit and 7 value bits.
"""

from __future__ import annotations

import hashlib
from pathlib import Path

from esphome.core import EsphomeError
from esphome.ota_image import ESP_IMAGE_HEADER_MAGIC

DELTA_MAGIC = 0xFCCDDE10
HEADER_SIZE = 64
BASE_SHA_OFFSET = 4
NEW_MD5_OFFSET = 36
NOT_AN_APP_IMAGE = "The base is not an ESP32 app image with an appended SHA-256"
PATCH_TYPE_SEQUENTIAL_HEATSHRINK = 0x04
# detools' heatshrink defaults, which esp_delta_ota decodes
HEATSHRINK_WINDOW_SZ2 = 8
HEATSHRINK_LOOKAHEAD_SZ2 = 7


def _pack_size(value: int) -> bytes:
    sign = value < 0
    value = abs(value)
    byte = (value & 0x3F) | (0x40 if sign else 0)
    value >>= 6
    out = bytearray()
    while value:
        out.append(byte | 0x80)
        byte = value & 0x7F
        value >>= 7
    out.append(byte)
    return bytes(out)


def _unpack_size(data: bytes, pos: int) -> tuple[int, int]:
    if pos >= len(data):
        raise EsphomeError("The delta patch is truncated")
    byte = data[pos]
    sign = byte & 0x40
    value = byte & 0x3F
    shift = 6
    pos += 1
    while byte & 0x80:
        if pos >= len(data):
            raise EsphomeError("The delta patch is truncated")
        byte = data[pos]
        value |= (byte & 0x7F) << shift
        shift += 7
        pos += 1
    return (-value if sign else value), pos


def _offtin(raw: bytes) -> int:
    """Bsdiff's sign-magnitude 64-bit integer."""
    value = int.from_bytes(raw, "little") & ~(1 << 63)
    return -value if raw[7] & 0x80 else value


def _add_bytes(diff: bytes | memoryview, base: bytes | memoryview) -> bytes:
    """Add two equal-length byte strings byte by byte, modulo 256, as whole integers.

    The low 7 bits of each byte are added without a carry into the next byte; the top bit is the XOR of both top
    bits and that carry.
    """
    size = len(diff)
    if len(base) != size:
        raise EsphomeError("The delta patch is corrupt")
    low = int.from_bytes(b"\x7f" * size, "little")
    high = int.from_bytes(b"\x80" * size, "little")
    a = int.from_bytes(diff, "little")
    b = int.from_bytes(base, "little")
    total = ((a & low) + (b & low)) ^ ((a ^ b) & high)
    return total.to_bytes(size, "little")


def create_patch(base: bytes, new: bytes) -> bytes:
    """The detools sequential heatshrink patch from base to new (without the esp_delta_ota header)."""
    import bsdiff4.core
    import heatshrink2

    control, diff, extra = bsdiff4.core.diff(base, new)
    records = bytearray(_pack_size(0))
    diff_pos = extra_pos = 0
    diff_view = memoryview(diff)
    extra_view = memoryview(extra)
    for i in range(0, len(control), 24):
        diff_len = _offtin(control[i : i + 8])
        extra_len = _offtin(control[i + 8 : i + 16])
        records += _pack_size(diff_len)
        records += diff_view[diff_pos : diff_pos + diff_len]
        records += _pack_size(extra_len)
        records += extra_view[extra_pos : extra_pos + extra_len]
        records += _pack_size(_offtin(control[i + 16 : i + 24]))
        diff_pos += diff_len
        extra_pos += extra_len
    compressed = heatshrink2.compress(
        records,
        window_sz2=HEATSHRINK_WINDOW_SZ2,
        lookahead_sz2=HEATSHRINK_LOOKAHEAD_SZ2,
    )
    return (
        bytes([PATCH_TYPE_SEQUENTIAL_HEATSHRINK])
        + _pack_size(len(new))
        + bytes([(HEATSHRINK_WINDOW_SZ2 - 4) << 4 | (HEATSHRINK_LOOKAHEAD_SZ2 - 3)])
        + compressed
    )


def apply_patch(base: bytes, patch: bytes) -> bytearray:
    """Rebuild the new image from base and a detools sequential heatshrink patch, as the device does."""
    import heatshrink2

    if len(patch) < 3 or patch[0] != PATCH_TYPE_SEQUENTIAL_HEATSHRINK:
        raise EsphomeError("Not a detools sequential heatshrink patch")
    to_size, pos = _unpack_size(patch, 1)
    if pos >= len(patch):
        raise EsphomeError("The delta patch is truncated")
    window = (patch[pos] >> 4) + 4
    lookahead = (patch[pos] & 0x0F) + 3
    records = heatshrink2.decompress(
        patch[pos + 1 :], window_sz2=window, lookahead_sz2=lookahead
    )
    data_format, pos = _unpack_size(records, 0)
    if data_format != 0:
        raise EsphomeError("Delta patches with a data format are not supported")
    out = bytearray()
    records_view = memoryview(records)
    base_view = memoryview(base)
    from_pos = 0
    while len(out) < to_size:
        diff_len, pos = _unpack_size(records, pos)
        if diff_len < 0 or from_pos < 0 or from_pos + diff_len > len(base):
            raise EsphomeError("The delta patch reads outside the base")
        if pos + diff_len > len(records):
            raise EsphomeError("The delta patch is truncated")
        out += _add_bytes(
            records_view[pos : pos + diff_len],
            base_view[from_pos : from_pos + diff_len],
        )
        pos += diff_len
        from_pos += diff_len
        extra_len, pos = _unpack_size(records, pos)
        if extra_len < 0:
            raise EsphomeError("The delta patch is corrupt")
        out += records_view[pos : pos + extra_len]
        pos += extra_len
        adjust, pos = _unpack_size(records, pos)
        from_pos += adjust
    if len(out) != to_size or pos != len(records):
        raise EsphomeError("The delta patch is corrupt")
    return out


def _image_sha256(image: bytes) -> bytes:
    """The SHA-256 an ESP32 app image carries after its segments (esp_partition_get_sha256 returns it).

    Found by walking the segments rather than taken from the end of the file: a signed image has padding and a
    signature block after the digest.
    """
    if len(image) < 24 or image[0] != ESP_IMAGE_HEADER_MAGIC or image[23] != 1:
        raise EsphomeError(NOT_AN_APP_IMAGE)
    offset = 24
    for _ in range(image[1]):
        if offset + 8 > len(image):
            raise EsphomeError("The base image is truncated")
        offset += 8 + int.from_bytes(image[offset + 4 : offset + 8], "little")
    offset += 16 - offset % 16
    digest = image[offset : offset + 32]
    if len(digest) != 32 or hashlib.sha256(image[:offset]).digest() != digest:
        raise EsphomeError(NOT_AN_APP_IMAGE)
    return digest


def make_patch(base: Path, new: Path) -> bytes:
    try:
        base_img = base.read_bytes()
        new_img = new.read_bytes()
    except OSError as err:
        raise EsphomeError(f"Cannot read {err.filename}: {err.strerror}") from err
    base_sha = _image_sha256(base_img)
    body = create_patch(base_img, new_img)
    if apply_patch(base_img, body) != new_img:
        raise EsphomeError("The delta patch does not rebuild the new image")
    return make_header(base_sha, hashlib.md5(new_img).digest()) + body


def make_header(base_sha: bytes, new_md5: bytes) -> bytes:
    """The 64-byte esp_delta_ota header with ESPHome's MD5 of the new image."""
    header = bytearray(HEADER_SIZE)
    header[0:4] = DELTA_MAGIC.to_bytes(4, "little")
    header[BASE_SHA_OFFSET : BASE_SHA_OFFSET + 32] = base_sha
    header[NEW_MD5_OFFSET : NEW_MD5_OFFSET + 16] = new_md5
    return bytes(header)


def new_image_md5(patch: bytes) -> str:
    """The MD5 the device must end up with, as hex (what the upload sends as its checksum)."""
    if len(patch) < HEADER_SIZE or int.from_bytes(patch[0:4], "little") != DELTA_MAGIC:
        raise EsphomeError("Not an ESPHome delta patch")
    return patch[NEW_MD5_OFFSET : NEW_MD5_OFFSET + 16].hex()


def main(argv: list[str] | None = None) -> int:
    """Python -m esphome.delta_patch BASE NEW OUT: write the patch, print the base SHA-256 and the patch MD5.

    For publishing a patch beside a full image in an http_request update manifest ("delta" in the ota object).
    """
    import sys

    args = sys.argv[1:] if argv is None else argv
    if len(args) != 3:
        print("usage: python -m esphome.delta_patch BASE NEW OUT", file=sys.stderr)
        return 2
    base, new, out = (Path(a) for a in args)
    try:
        patch = make_patch(base, new)
        out.write_bytes(patch)
    except (EsphomeError, OSError) as err:
        print(f"error: {err}", file=sys.stderr)
        return 1
    print(
        patch[BASE_SHA_OFFSET : BASE_SHA_OFFSET + 32].hex(),
        hashlib.md5(patch).hexdigest(),
        len(patch),
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
