"""Unit tests for esphome.delta_patch."""

from __future__ import annotations

import hashlib
from pathlib import Path
import random
import runpy
import sys

import pytest

from esphome import delta_patch
from esphome.core import EsphomeError


def _app_image(body: bytes, signed: bool = False) -> tuple[bytes, bytes]:
    """A structurally valid ESP32 app image and its digest.

    Header, one segment, checksum padding, then the appended SHA-256. A signed image also has padding and a
    signature block after the digest, as secure boot v2 adds.
    """
    header = bytearray(24)
    header[0] = 0xE9
    header[1] = 1
    header[23] = 1
    image = bytes(header) + (0x3C000020).to_bytes(4, "little")
    image += len(body).to_bytes(4, "little") + body
    pad = 16 - len(image) % 16
    image += bytes(pad - 1) + bytes([0xEF])
    digest = hashlib.sha256(image).digest()
    image += digest
    if signed:
        image += bytes(-len(image) % 4096) + bytes(range(256)) * 4
    return image, digest


@pytest.fixture
def images(tmp_path: Path) -> tuple[Path, Path, bytes, bytes, bytes]:
    rng = random.Random(1)
    body = bytes(rng.getrandbits(8) for _ in range(64 * 1024))
    base, base_digest = _app_image(body)
    new, _ = _app_image(body[:30000] + b"new version string" + body[30018:])
    base_path = tmp_path / "base.bin"
    new_path = tmp_path / "new.bin"
    base_path.write_bytes(base)
    new_path.write_bytes(new)
    return base_path, new_path, base, new, base_digest


def test_make_patch_header_and_round_trip(
    images: tuple[Path, Path, bytes, bytes, bytes],
) -> None:
    base_path, new_path, base, new, base_digest = images

    patch = delta_patch.make_patch(base_path, new_path)

    assert int.from_bytes(patch[0:4], "little") == delta_patch.DELTA_MAGIC
    assert patch[4:36] == base_digest
    assert patch[36:52] == hashlib.md5(new).digest()
    assert patch[52:64] == bytes(12)
    assert len(patch) < len(new) // 4
    assert delta_patch.new_image_md5(patch) == hashlib.md5(new).hexdigest()

    assert delta_patch.apply_patch(base, patch[delta_patch.HEADER_SIZE :]) == new


# Made by detools 0.53.1 (create_patch, compression="heatshrink") from _reference_images()
DETOOLS_PATCH = bytes.fromhex(
    "04800a44806d20e81fe008f38a6cd78134b57a699ce9bca65960467f007f001e94402030281c120b"
    "0683c22130a85c321b0e87c42231289c522b168bc62331a8dc723b1e8fc82432291c924b2693c034"
    "9014864f2404"
)


def _reference_images() -> tuple[bytes, bytes]:
    rng = random.Random(7)
    base = bytes(rng.getrandbits(8) for _ in range(600))
    return base, base[:200] + b"esphome delta" + base[213:500] + bytes(
        range(40)
    ) + base[500:]


def test_apply_patch_reads_a_detools_patch() -> None:
    """The applier understands the format detools writes, which esp_delta_ota decodes."""
    base, new = _reference_images()
    assert delta_patch.apply_patch(base, DETOOLS_PATCH) == new


def test_create_patch_header_matches_detools() -> None:
    """Patch type, compression, image size and heatshrink parameters are written as detools writes them."""
    base, new = _reference_images()
    assert delta_patch.create_patch(base, new)[:4] == DETOOLS_PATCH[:4]


@pytest.mark.parametrize(
    "value", [0, 1, 63, 64, 8191, 8192, 7_246_960, -1, -64, -100_000]
)
def test_size_round_trip(value: int) -> None:
    packed = delta_patch._pack_size(value)
    assert delta_patch._unpack_size(packed, 0) == (value, len(packed))


@pytest.mark.parametrize(
    ("diff", "base"),
    [
        pytest.param(b"\xff\x01\x80\x7f", b"\x01\xff\x80\x81", id="wrap"),
        pytest.param(
            bytes(random.Random(5).getrandbits(8) for _ in range(4096)),
            bytes(random.Random(6).getrandbits(8) for _ in range(4096)),
            id="random",
        ),
        pytest.param(b"", b"", id="empty"),
    ],
)
def test_add_bytes_matches_bytewise_addition(diff: bytes, base: bytes) -> None:
    expected = bytes((a + b) & 0xFF for a, b in zip(diff, base, strict=True))
    assert delta_patch._add_bytes(diff, base) == expected
    assert delta_patch._add_bytes(memoryview(diff), memoryview(base)) == expected


def test_add_bytes_refuses_different_lengths() -> None:
    with pytest.raises(EsphomeError, match="corrupt"):
        delta_patch._add_bytes(b"\x01\x02", b"\x01")


def _patch(
    to_size: int, sizes: list[int], data: bytes = b"", tail: list[int] = ()
) -> bytes:
    """A sequential heatshrink patch whose records are the given sizes, then data, then tail sizes."""
    import heatshrink2

    records = b"".join(delta_patch._pack_size(v) for v in sizes) + data
    records += b"".join(delta_patch._pack_size(v) for v in tail)
    return (
        b"\x04"
        + delta_patch._pack_size(to_size)
        + b"\x44"
        + heatshrink2.compress(records, window_sz2=8, lookahead_sz2=7)
    )


@pytest.mark.parametrize(
    ("patch", "match"),
    [
        pytest.param(b"\x05\x01\x44", "Not a detools", id="other_compression"),
        pytest.param(DETOOLS_PATCH[:1], "Not a detools", id="too_short"),
        pytest.param(b"\x04\x80\x80", "truncated", id="truncated_size"),
        pytest.param(
            DETOOLS_PATCH[:-10], "corrupt|truncated|outside", id="truncated_stream"
        ),
        pytest.param(b"\x04\x80\x01", "truncated", id="no_compression_byte"),
        pytest.param(_patch(1, [1]), "data format", id="data_format"),
        pytest.param(_patch(1, [0, 1000]), "outside the base", id="reads_past_base"),
        pytest.param(_patch(1, [0, -1]), "outside the base", id="negative_diff"),
        pytest.param(_patch(20, [0, 10], b"abc"), "truncated", id="short_diff"),
        pytest.param(_patch(1, [0, 0, -1]), "corrupt", id="negative_extra"),
        pytest.param(_patch(1, [0, 0, 2], b"ab", [0]), "corrupt", id="too_long"),
    ],
)
def test_apply_patch_refuses_bad_patches(patch: bytes, match: str) -> None:
    with pytest.raises(EsphomeError, match=match):
        delta_patch.apply_patch(_reference_images()[0], patch)


def test_main_writes_patch_and_prints_hashes(
    images: tuple[Path, Path, bytes, bytes, bytes],
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    base_path, new_path, _, _, base_digest = images
    out = tmp_path / "out.delta.bin"

    assert delta_patch.main([str(base_path), str(new_path), str(out)]) == 0

    patch = out.read_bytes()
    sha, md5, size = capsys.readouterr().out.split()
    assert sha == base_digest.hex()
    assert md5 == hashlib.md5(patch).hexdigest()
    assert int(size) == len(patch)


def test_main_usage() -> None:
    assert delta_patch.main(["only-one"]) == 2


def test_run_as_module(monkeypatch: pytest.MonkeyPatch) -> None:
    """Python -m esphome.delta_patch exits with main()'s status."""
    monkeypatch.setattr(sys, "argv", ["delta_patch", "only-one"])
    with pytest.raises(SystemExit) as exc:
        runpy.run_module("esphome.delta_patch", run_name="__main__")
    assert exc.value.code == 2


def test_signed_base_uses_the_digest_before_the_signature(tmp_path: Path) -> None:
    """The device reports the app's digest, not the signature block's last bytes."""
    rng = random.Random(2)
    body = bytes(rng.getrandbits(8) for _ in range(8 * 1024))
    base, base_digest = _app_image(body, signed=True)
    new, _ = _app_image(body[:100] + b"changed" + body[107:], signed=True)
    (tmp_path / "base.bin").write_bytes(base)
    (tmp_path / "new.bin").write_bytes(new)

    patch = delta_patch.make_patch(tmp_path / "base.bin", tmp_path / "new.bin")

    assert patch[4:36] == base_digest
    assert patch[4:36] != base[-32:]


def _wrong_digest_base() -> bytes:
    base = bytearray(_app_image(b"x" * 1024)[0])
    base[-1] ^= 0xFF
    return bytes(base)


def _truncated_base() -> bytes:
    header = bytearray(24)
    header[0] = 0xE9
    header[1] = 3
    header[23] = 1
    return bytes(header)


@pytest.mark.parametrize(
    ("base", "match"),
    [
        pytest.param(b"\x00" * 1024, "appended SHA-256", id="no_appended_sha"),
        pytest.param(_wrong_digest_base(), "appended SHA-256", id="wrong_digest"),
        pytest.param(_truncated_base(), "truncated", id="truncated"),
    ],
)
def test_bad_base_is_refused(tmp_path: Path, base: bytes, match: str) -> None:
    (tmp_path / "base.bin").write_bytes(base)
    (tmp_path / "new.bin").write_bytes(_app_image(b"y" * 1024)[0])
    with pytest.raises(EsphomeError, match=match):
        delta_patch.make_patch(tmp_path / "base.bin", tmp_path / "new.bin")


def test_patch_that_does_not_rebuild_is_refused(
    images: tuple[Path, Path, bytes, bytes, bytes],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """The local check catches a patch that would rebuild the wrong image on the device."""
    base_path, new_path, *_ = images
    monkeypatch.setattr(delta_patch, "apply_patch", lambda base, patch: b"wrong")
    with pytest.raises(EsphomeError, match="does not rebuild"):
        delta_patch.make_patch(base_path, new_path)


def test_new_image_md5_rejects_other_files() -> None:
    with pytest.raises(EsphomeError, match="Not an ESPHome delta patch"):
        delta_patch.new_image_md5(b"\xe9" + bytes(100))
    with pytest.raises(EsphomeError, match="Not an ESPHome delta patch"):
        delta_patch.new_image_md5(b"short")


def test_unreadable_base_is_an_esphome_error(tmp_path: Path) -> None:
    (tmp_path / "new.bin").write_bytes(_app_image(b"y" * 1024)[0])
    with pytest.raises(EsphomeError, match="Cannot read"):
        delta_patch.make_patch(tmp_path / "missing.bin", tmp_path / "new.bin")


def test_main_reports_errors_without_a_traceback(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    out = tmp_path / "out.delta.bin"
    assert (
        delta_patch.main([str(tmp_path / "missing.bin"), str(tmp_path / "x"), str(out)])
        == 1
    )
    assert "Cannot read" in capsys.readouterr().err
    assert not out.exists()
