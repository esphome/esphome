"""Tests for the build-time checks of espdl_runtime."""

from pathlib import Path
import struct

import pytest

from esphome.components import espdl_runtime
import esphome.config_validation as cv


def _model(payload: bytes) -> bytes:
    """A second format version header around a payload."""
    return b"EDL2" + bytes(4) + len(payload).to_bytes(4, "little") + bytes(4) + payload


def _export(chip: str) -> bytes:
    """One of the esp-ppq exports of the build tests."""
    models = Path(__file__).parents[2] / "components" / "espdl_runtime"
    return (models / f"model_{chip}.espdl").read_bytes()


def _flatbuffer(value: dict | list | str) -> tuple[bytes, int]:
    """Lay out a table (field index to value), a vector or a string.

    Returns the bytes and where in them the value starts.
    """
    if isinstance(value, str):
        return struct.pack("<I", len(value)) + value.encode() + b"\0", 0
    if isinstance(value, list) and not (value and isinstance(value[0], dict)):
        return struct.pack(f"<I{len(value)}q", len(value), *value), 0
    if isinstance(value, list):
        head = bytearray(struct.pack("<I", len(value)) + bytes(4 * len(value)))
        start, slots = 0, [(4 + 4 * i, child) for i, child in enumerate(value)]
    else:
        fields = sorted(value)
        vtable = bytearray(4 + 2 * (fields[-1] + 1))
        struct.pack_into("<HH", vtable, 0, len(vtable), 4 + 4 * len(fields))
        for i, index in enumerate(fields):
            struct.pack_into("<H", vtable, 4 + 2 * index, 4 + 4 * i)
        head = vtable + struct.pack("<i", len(vtable)) + bytes(4 * len(fields))
        start = len(vtable)
        slots = [(start + 4 + 4 * i, value[f]) for i, f in enumerate(fields)]
    for pos, child in slots:
        data, child_start = _flatbuffer(child)
        struct.pack_into("<I", head, pos, len(head) + child_start - pos)
        head += data
    return bytes(head), start


def _exported(
    exponents: int = 1, target: str | None = None, layout: str = "(N/16)HWC16"
) -> bytes:
    """A model file with one weight, and the target in its metadata."""
    weight = {7: f"layout ==> {layout}", 13: [-7] * exponents}
    model = {7: {2: [weight]}}
    if target is not None:
        model[8] = [{0: "other", 1: "value"}, {0: "espdl_target", 1: target}]
    data, start = _flatbuffer(model)
    return _model(struct.pack("<I", 4 + start) + data)


BLOCK = _exported()
PLAIN = _exported(layout="NHWC")


@pytest.mark.parametrize("magic", [b"EDL1", b"EDL2"])
def test_check_header_accepts_a_model(magic: bytes) -> None:
    espdl_runtime._check_header(magic + bytes(12))


@pytest.mark.parametrize(
    ("data", "match"),
    [
        (b"TFL3" + bytes(12), "Not an ESP-DL model"),
        (b"PDL2" + bytes(12), "Not an ESP-DL model"),
        (b"EDL2", "Not an ESP-DL model"),
        (b"EDL2\x01" + bytes(11), "Encrypted"),
    ],
)
def test_check_header_rejects(data: bytes, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime._check_header(data)


@pytest.mark.parametrize(
    ("data", "variant"), [(BLOCK, "ESP32S3"), (BLOCK, "ESP32P4"), (PLAIN, "ESP32")]
)
def test_check_chip_accepts_a_matching_export(data: bytes, variant: str) -> None:
    espdl_runtime._check_chip(data, variant)


@pytest.mark.parametrize(
    ("data", "variant", "match"),
    [
        (PLAIN, "ESP32S3", "such as the ESP32, not for the ESP32S3"),
        (BLOCK, "ESP32", "for the ESP32-S3 or ESP32-P4, not for the ESP32"),
        (PLAIN, "ESP32H2", "does not support"),
    ],
)
def test_check_chip_rejects(data: bytes, variant: str, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime._check_chip(data, variant)


@pytest.mark.parametrize("header_size", [12, 16])
def test_payload_is_the_declared_length(header_size: int) -> None:
    magic = b"EDL1" if header_size == 12 else b"EDL2"
    header = magic + bytes(4) + (16).to_bytes(4, "little") + bytes(header_size - 12)

    assert espdl_runtime._payload(header + b"x" * 20) == b"x" * 16
    assert espdl_runtime._payload(header + b"x" * 16) == b"x" * 16
    with pytest.raises(cv.Invalid, match="15 bytes follow .* declares 16"):
        espdl_runtime._payload(header + b"x" * 15)


@pytest.mark.parametrize("data", [_model(b""), _export("esp32s3")[:-1]])
def test_payload_rejects_empty_and_truncated(data: bytes) -> None:
    with pytest.raises(cv.Invalid, match="empty or truncated"):
        espdl_runtime._payload(data)


@pytest.mark.parametrize(
    ("chip", "variant"),
    [("esp32", "ESP32"), ("esp32s3", "ESP32S3")],
)
def test_check_chip_accepts_an_export(chip: str, variant: str) -> None:
    espdl_runtime._check_chip(_export(chip), variant)


@pytest.mark.parametrize(
    ("exponents", "variant", "warns"),
    [(1, "ESP32P4", True), (4, "ESP32P4", False), (1, "ESP32S3", False)],
)
def test_check_chip_warns_about_a_possible_esp32s3_export(
    caplog: pytest.LogCaptureFixture, exponents: int, variant: str, warns: bool
) -> None:
    espdl_runtime._check_chip(_exported(exponents), variant)

    assert ("one exponent per tensor" in caplog.text) is warns


@pytest.mark.parametrize(
    ("target", "variant"),
    [
        ("esp32s3", "ESP32S3"),
        ("esp32p4", "ESP32P4"),
        ("ESP32P4", "ESP32S31"),
        ("c", "ESP32"),
        ("esp32", "ESP32"),
    ],
)
def test_check_chip_accepts_a_recorded_target(
    caplog: pytest.LogCaptureFixture, target: str, variant: str
) -> None:
    layout = "NHWC" if variant == "ESP32" else "(N/16)HWC16"

    espdl_runtime._check_chip(_exported(target=target, layout=layout), variant)

    assert not caplog.text


@pytest.mark.parametrize(
    ("target", "variant"),
    [("esp32s3", "ESP32P4"), ("esp32p4", "ESP32S3"), ("c", "ESP32S3")],
)
def test_check_chip_rejects_another_recorded_target(target: str, variant: str) -> None:
    with pytest.raises(cv.Invalid, match=f"target '{target}', not for the {variant}"):
        espdl_runtime._check_chip(_exported(target=target), variant)


@pytest.mark.parametrize(
    ("name", "variant"),
    [
        ("digit_recognizer_v43_esp32.espdl", "ESP32"),
        ("digit_recognizer_v43_esp32.espdl", "ESP32S2"),
        ("digit_recognizer_v43_esp32.espdl", "ESP32C6"),
        ("digit_recognizer_v43_esp32s3.espdl", "ESP32S3"),
        ("digit_recognizer_v43_esp32p4.espdl", "ESP32P4"),
        ("digit_recognizer_v43_esp32p4.espdl", "ESP32S31"),
        ("ESP32S3.espdl", "ESP32S3"),
        # No target at the end of the name, so nothing to tell from it
        ("esp32p4_digits.espdl", "ESP32S3"),
    ],
)
def test_check_chip_accepts_a_file_name(name: str, variant: str) -> None:
    plain = variant in espdl_runtime.PLAIN_LAYOUT_VARIANTS
    data = PLAIN if plain else BLOCK

    espdl_runtime._check_chip(data, variant, name)


@pytest.mark.parametrize(
    ("name", "variant", "target"),
    [
        ("digits_esp32p4.espdl", "ESP32S3", "esp32p4"),
        ("digits_esp32s3.espdl", "ESP32P4", "esp32s3"),
        ("digits-ESP32.espdl", "ESP32S3", "esp32"),
    ],
)
def test_check_chip_rejects_a_file_name(name: str, variant: str, target: str) -> None:
    with pytest.raises(cv.Invalid, match=f"file name target '{target}'"):
        espdl_runtime._check_chip(_exported(), variant, name)


def test_recorded_target_wins_over_the_file_name() -> None:
    data = _exported(target="esp32s3")

    espdl_runtime._check_chip(data, "ESP32S3", "digits_esp32p4.espdl")


@pytest.mark.parametrize(
    "payload",
    [
        b" layout ==> NHWC ",  # not a flatbuffer
        bytes(8),  # no graph
        struct.pack("<I", 999),  # points past the end
        struct.pack("<Ii", 4, 1000),  # points before the start
        BLOCK[16:56],  # an export cut short, with a header that agrees
    ],
)
def test_check_chip_rejects_a_damaged_model(payload: bytes) -> None:
    with pytest.raises(cv.Invalid, match="damaged"):
        espdl_runtime._check_chip(_model(payload), "ESP32S3")


@pytest.mark.parametrize(
    ("exponents", "variant", "name", "warns"),
    [
        (1, "ESP32", "digits.espdl", True),
        (1, "ESP32S3", "digits.espdl", True),
        (1, "ESP32P4", "digits.espdl", True),
        # Per-channel weights are what an ESP32-P4 export looks like
        (4, "ESP32P4", "digits.espdl", False),
        (1, "ESP32S3", "digits_esp32s3.espdl", False),
    ],
)
def test_check_chip_warns_when_it_cannot_tell_the_target(
    caplog: pytest.LogCaptureFixture,
    exponents: int,
    variant: str,
    name: str,
    warns: bool,
) -> None:
    data = _exported(exponents, layout="something new")

    espdl_runtime._check_chip(data, variant, name)

    assert ("Could not verify" in caplog.text) is warns
    assert len(caplog.records) == int(warns)


def test_check_chip_rejects_per_channel_weights_on_the_esp32s3() -> None:
    espdl_runtime._check_chip(_exported(1), "ESP32S3")
    espdl_runtime._check_chip(_exported(4), "ESP32P4")
    with pytest.raises(cv.Invalid, match="such as the ESP32-P4, not for the ESP32S3"):
        espdl_runtime._check_chip(_exported(4), "ESP32S3")


@pytest.mark.parametrize(
    ("source_type", "idf", "match"),
    [
        ("filesystem", cv.Version(5, 5, 0), "filesystem is not supported"),
        ("local", cv.Version(5, 3, 0), "requires ESP-IDF 5.4"),
        ("local", cv.Version(5, 5, 0), None),
    ],
)
def test_final_validate(
    monkeypatch: pytest.MonkeyPatch,
    source_type: str,
    idf: cv.Version,
    match: str | None,
) -> None:
    monkeypatch.setattr(espdl_runtime.esp32, "idf_version", lambda: idf)
    monkeypatch.setattr(espdl_runtime.esp32, "get_esp32_variant", lambda: "ESP32S3")
    monkeypatch.setattr(
        espdl_runtime, "resolve_model_source", lambda _: (Path("model.espdl"), BLOCK)
    )
    config = {"model": {"type": source_type}}

    if match is None:
        espdl_runtime.final_validate(config)
        return
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime.final_validate(config)
