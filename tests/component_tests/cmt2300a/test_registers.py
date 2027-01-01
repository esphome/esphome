"""Tests for the CMT2300A register values against register sets that others published."""

import pytest

from esphome.components.cmt2300a import registers

# Frequency, bitrate, deviation, register 0x04, registers 0x18 to 0x37; all for crystals of 20 ppm on both sides
PUBLISHED = [
    (196e6, 2400, 20e3, 0xF0, "3c7b50263c4eec6432180099e19b19099f392929c0512a530000b40000010000"),
    # From the maker's application note AN142
    (433.92e6, 2400, 4800, 0xF0, "4271ce1c425b1c1c32180099c19b060a9f392929c0512a530000b40000010000"),
    (433.92e6, 2400, 5e3, 0xF0, "4271ce1c425b1c1c32180099c19b060a9f392929c0512a530000b40000010000"),
    (433.92e6, 2400, 20e3, 0xF0, "4271ce1c425b1c1c32181099e19b190a9f392929c0512a530000b40000010000"),
    (433.92e6, 5000, 20e3, 0xF0, "4271ce1c425b1c1c69321066e169190a9f392929c05014530800b40000010000"),
    (433.92e6, 9600, 20e3, 0xF0, "4271ce1c425b1c1cca601033e136190a9f382929c0940a530800b40000010000"),
    (433.92e6, 10000, 10e3, 0xF0, "4271ce1c425b1c1cd3641033d1350c0a9f4b2929c0280a530800b40000010000"),
    (433.92e6, 100000, 50e3, 0x70, "4271ce1c425b1c1c3ff0631063120f0a9f6c2929c00401532000b40000010000"),
    (434e6, 100000, 30e3, 0x70, "42db001d42c44e1c3ff023106312090a9f6c2929c00401532000b40000010000"),
    # Those that OpenDTU uses
    (860e6, 20000, 20e3, 0x70, "4232cf8242277612a6c92020d2350c0a9f4b2929c01405531000b40000010000"),
    (900e6, 20000, 20e3, 0x70, "45460a84453bb113a6c92020d2350c0b9f4b2929c01405531000b40000010000"),
    (868e6, 2400, 5e3, 0xF0, "42cfa78c42c44e1c32181099c19b060a9f392929c0512a530000b40000010000"),
    (868e6, 2400, 35e3, 0x70, "42cfa78c42c44e1c32182099dabd160a9f262929c0512a530000b40000010000"),
    (868e6, 40000, 20e3, 0x70, "42cfa78c42c44e1c4c932110a2120c0a9f5a2929c08a02531800b40000010000"),
    (868.35e6, 2400, 20e3, 0xF0, "4216168d420bbd1c32181099d2bd0c0a9f262929c0512a530000b40000010000"),
    (915e6, 100000, 20e3, 0x70, "466d8086466227163ff023105b12060b9f6c2929c00401532000b40000010000"),
]  # fmt: skip


def _config(**options: object) -> bytes:
    return registers.config_registers(
        **{
            "frequency": 868.3e6,
            "bitrate": 9993,
            "deviation": 19e3,
            "tolerance_ppm": 20,
            "preamble_size": 4,
            "sync_value": [0xE9, 0xCA, 0xE9, 0xCB],
            "payload_length": 0,
            "crc": True,
            "whitening": True,
            "power": None,
            **options,
        }
    )


@pytest.mark.parametrize(
    ("frequency", "bitrate", "deviation", "gain", "expected"), PUBLISHED
)
def test_published_sets(
    frequency: float, bitrate: int, deviation: float, gain: int, expected: str
) -> None:
    """The formulas give the published values."""
    values = _config(frequency=frequency, bitrate=bitrate, deviation=deviation)
    assert values[0x04] == gain
    assert values[0x18:0x38] == bytes.fromhex(expected)


def test_all_registers() -> None:
    """The whole table, so that no value changes unnoticed."""
    assert _config(power=10) == bytes.fromhex(
        "0066ec1cf080140811020200aee0350000f410e2422012814255068d424aad1c"
        "c1641033d2690b0a9f392929c0290a530800b40000010000120400aa06000000"
        "00cbe9cae9013f000000000003ffff4cff00001f1050fc05000f700039063f7f"
    )


def test_transmit_registers() -> None:
    """As in a published set for 868 MHz, 40 kbit/s and -10 dBm, except for the power."""
    values = _config(frequency=868e6, bitrate=40000, deviation=20e3, power=-10)
    assert values[0x55:] == bytes.fromhex("504d060003300005013f7f")
    assert values[0x03] == 0x1C


@pytest.mark.parametrize("band", registers.BANDS)
@pytest.mark.parametrize(
    "bitrate", [registers.MIN_BITRATE, 9600, 38400, registers.MAX_BITRATE]
)
@pytest.mark.parametrize(
    "tolerance", [registers.MIN_TOLERANCE_PPM, registers.MAX_TOLERANCE_PPM]
)
def test_values_fit_everywhere(
    band: registers.Band, bitrate: int, tolerance: float
) -> None:
    """No value overflows its register at these limits, even if the signal gets too wide."""
    for deviation in registers.deviation_range(bitrate):
        middle = max(band.low, registers.OSCILLATOR_SPLIT / band.divider)
        for frequency in (band.low, middle - 1, middle, band.high - 1):
            values = _config(
                frequency=frequency,
                bitrate=bitrate,
                deviation=deviation,
                tolerance_ppm=tolerance,
            )
            assert len(values) == 0x60


@pytest.mark.parametrize(
    ("options", "register", "expected"),
    [
        # The offset limits the tracking, or else the next multiple of the crystal below or above
        ({"tolerance_ppm": 2.5}, 0x27, "01"),
        ({"tolerance_ppm": 40}, 0x24, "c39b0515"),
        ({"frequency": 857.75e6}, 0x27, "09"),
        ({"frequency": 857.69e6}, 0x27, "08"),
        # Correction of the signal strength
        ({"frequency": 509.9e6}, 0x08, "910202d0"),
        ({"frequency": 758e6}, 0x08, "11020200"),
        # Each divider, both parts of the oscillator's range and the bit for 500 MHz and above
        ({"frequency": 144e6}, 0x18, "42b8783942766217"),
        ({"frequency": 315e6}, 0x18, "48d21e5c48b1131b"),
        ({"frequency": 410e6}, 0x18, "3f29ed113f133b61"),
        ({"frequency": 505e6}, 0x18, "4dc7c59b4db1131b"),
        ({"frequency": 419.9e6}, 0x1B, "1a40999969"),
        ({"frequency": 420e6}, 0x1B, "1a409dd819"),
        ({"frequency": 499.9e6}, 0x1B, "1f"),
        ({"frequency": 500e6}, 0x1B, "9f"),
        # Power ramps
        ({"bitrate": 2400}, 0x59, "42b0"),
        ({"bitrate": 7000}, 0x59, "1f90"),
        ({"bitrate": 7100}, 0x59, "0f70"),
        ({"bitrate": 19200}, 0x59, "0770"),
        ({"bitrate": 100000, "deviation": 25e3}, 0x59, "003000"),
        ({"bitrate": 100000, "deviation": 25e3}, 0x5E, "7f"),
        # The clock loop at a rate that leaves no exact filter, and the widest signal
        ({"bitrate": 19200}, 0x23, "20"),
        ({"bitrate": 250000, "deviation": 125e3}, 0x23, "102c21130a9f7d"),
        ({"bitrate": 250000, "deviation": 125e3}, 0x04, "30"),
        ({"bitrate": 100000, "deviation": 55e3, "tolerance_ppm": 2.5}, 0x04, "30"),
        # A narrow signal that may be far off
        (
            {
                "frequency": 915e6,
                "bitrate": 500,
                "deviation": 4e3,
                "tolerance_ppm": 40,
            },
            0x24,
            "c3ff01",
        ),
        # Packets; the first byte of the sync word is in the last of its registers, and a fixed length is one less
        ({"preamble_size": 1}, 0x38, "0a0100"),
        ({"sync_value": [1, 2]}, 0x3C, "020000000000000201"),
        ({"payload_length": 12}, 0x45, "000b"),
        ({"crc": False}, 0x4C, "00"),
        ({"whitening": False}, 0x4F, "00"),
    ],
)
def test_single_settings(
    options: dict[str, object], register: int, expected: str
) -> None:
    """Settings that the sets above do not cover."""
    values = _config(**options)[register:]
    assert values.startswith(bytes.fromhex(expected))


@pytest.mark.parametrize(
    ("frequency", "power", "expected"),
    [
        (433.92e6, None, "1c0000"),
        (433.92e6, 13, "1c370a"),
        (433.92e6, 20, "1d8a18"),
        (868.3e6, 0, "1c1002"),
        (868.3e6, 13, "1c5309"),
        (840e6, 14, "1c5e0b"),
        (880e6, 17, "1d4a0c"),
        (915e6, 20, "1dc810"),
    ],
)
def test_output_power(frequency: float, power: int | None, expected: str) -> None:
    values = _config(frequency=frequency, power=power)
    assert values[0x03:0x04] + values[0x5C:0x5E] == bytes.fromhex(expected)


@pytest.mark.parametrize("frequency", [419.9e6, 839.9e6, 880.1e6, 901.9e6, 928.1e6])
def test_output_power_is_not_known_everywhere(frequency: float) -> None:
    assert not registers.output_powers(frequency)


@pytest.mark.parametrize(
    ("bitrate", "expected"),
    [(1000, (4000, 15000)), (100000, (25000, 200000)), (200000, (50000, 150000))],
)
def test_deviation_range(bitrate: int, expected: tuple[float, float]) -> None:
    """Each limit counts where it is the closest one."""
    assert registers.deviation_range(bitrate) == expected


@pytest.mark.parametrize(
    ("frequency", "divider"),
    [(126.33e6, 12), (252.67e6, 6), (379e6, 4), (758e6, 2), (1019.9e6, 2)],
)
def test_find_band(frequency: float, divider: int) -> None:
    assert registers.find_band(frequency).divider == divider


@pytest.mark.parametrize("frequency", [126.3e6, 170e6, 340e6, 510e6, 757.9e6, 1020e6])
def test_find_band_outside(frequency: float) -> None:
    """Each band excludes its upper edge."""
    assert registers.find_band(frequency) is None
