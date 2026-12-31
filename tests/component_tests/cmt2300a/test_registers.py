"""Tests for the CMT2300A register values against register sets that others published."""

import pytest

from esphome.components.cmt2300a import registers

# Frequency, bitrate, deviation, register 0x04, registers 0x18 to 0x37; all for crystals of 20 ppm on both sides
PUBLISHED = [
    (196e6, 2400, 20e3, 0xF0, "3c7b50263c4eec6432180099e19b19099f392929c0512a530000b40000010000"),
    (433.92e6, 2400, 5e3, 0xF0, "4271ce1c425b1c1c32180099c19b060a9f392929c0512a530000b40000010000"),
    (433.92e6, 2400, 20e3, 0xF0, "4271ce1c425b1c1c32181099e19b190a9f392929c0512a530000b40000010000"),
    (433.92e6, 5000, 20e3, 0xF0, "4271ce1c425b1c1c69321066e169190a9f392929c05014530800b40000010000"),
    (433.92e6, 9600, 20e3, 0xF0, "4271ce1c425b1c1cca601033e136190a9f382929c0940a530800b40000010000"),
    (433.92e6, 10000, 10e3, 0xF0, "4271ce1c425b1c1cd3641033d1350c0a9f4b2929c0280a530800b40000010000"),
    (433.92e6, 100000, 50e3, 0x70, "4271ce1c425b1c1c3ff0631063120f0a9f6c2929c00401532000b40000010000"),
    (434e6, 100000, 30e3, 0x70, "42db001d42c44e1c3ff023106312090a9f6c2929c00401532000b40000010000"),
    (868e6, 2400, 5e3, 0xF0, "42cfa78c42c44e1c32181099c19b060a9f392929c0512a530000b40000010000"),
    (868e6, 2400, 35e3, 0x70, "42cfa78c42c44e1c32182099dabd160a9f262929c0512a530000b40000010000"),
    (868e6, 40000, 20e3, 0x70, "42cfa78c42c44e1c4c932110a2120c0a9f5a2929c08a02531800b40000010000"),
    (868.35e6, 2400, 20e3, 0xF0, "4216168d420bbd1c32181099d2bd0c0a9f262929c0512a530000b40000010000"),
    (915e6, 100000, 20e3, 0x70, "466d8086466227163ff023105b12060b9f6c2929c00401532000b40000010000"),
]  # fmt: skip


@pytest.mark.parametrize(
    ("frequency", "bitrate", "deviation", "gain", "expected"), PUBLISHED
)
def test_published_sets(
    frequency: float, bitrate: int, deviation: float, gain: int, expected: str
) -> None:
    """The formulas give the published values; the frequency may differ by one step of 12 Hz or less."""
    receiver = registers.receiver_settings(frequency, bitrate, deviation, 40)
    assert registers.CHANNEL_FILTERS[receiver.channel_filter][1] == gain
    values = registers.frequency_registers(frequency)
    published = bytes.fromhex(expected)
    assert abs(values[1] - published[1]) <= 1
    assert values[:1] + values[2:] == published[:1] + published[2:8]
    assert registers.data_rate_registers(receiver, bitrate) == published[8:]


def _config(**options: object) -> bytes:
    return registers.config_registers(
        **{
            "frequency": 868.3e6,
            "bitrate": 9993,
            "deviation": 19e3,
            "tolerance_ppm": 40,
            "preamble_size": 4,
            "sync_value": [0xE9, 0xCA, 0xE9, 0xCB],
            "payload_length": 0,
            "max_payload_length": 63,
            "crc": True,
            "whitening": True,
            "power": None,
            **options,
        }
    )


def test_packets_of_varying_length() -> None:
    """The first byte of the sync word is in the last of its registers."""
    values = _config()
    assert values[0x38:0x3D] == bytes((0x12, 4, 0, 0xAA, 0x06))
    assert values[0x3D:0x45] == bytes((0, 0, 0, 0, 0xCB, 0xE9, 0xCA, 0xE9))
    assert values[0x45:0x47] == bytes((0x01, 63))
    assert values[0x4C:0x51] == bytes((0x03, 0xFF, 0xFF, 0x4C, 0xFF))


def test_packets_of_fixed_length() -> None:
    """The register holds one less than the length."""
    values = _config(payload_length=12, crc=False, whitening=False)
    assert values[0x45:0x47] == bytes((0x00, 11))
    assert values[0x4C] == values[0x4F] == 0


def test_transmit_registers() -> None:
    """As in a published set for 868 MHz, 40 kbit/s and -10 dBm."""
    power = registers.output_powers(868e6)[-10]
    values = _config(frequency=868e6, bitrate=40000, deviation=20e3, power=power)
    assert values[0x55:] == bytes.fromhex("504d060003300003013f7f")
    assert values[0x03] == 0x1C


def test_high_power_matching() -> None:
    power = registers.output_powers(915e6)[20]
    assert _config(frequency=915e6, power=power)[0x03] == 0x1D


@pytest.mark.parametrize("band", registers.BANDS)
@pytest.mark.parametrize("bitrate", [500, 9600, 38400, 250000])
def test_values_fit_everywhere(band: registers.Band, bitrate: int) -> None:
    """No value overflows its register at the limits of the accepted settings."""
    low = max(registers.MIN_DEVIATION, bitrate * registers.MIN_DEVIATION_TO_BITRATE)
    high = min(
        registers.MAX_DEVIATION,
        bitrate * registers.MAX_DEVIATION_TO_BITRATE,
        registers.MAX_HALF_WIDTH - bitrate / 2,
    )
    for deviation in (low, high):
        for tolerance in (registers.MIN_TOLERANCE_PPM, registers.MAX_TOLERANCE_PPM):
            for frequency in (band.low, band.high - 1):
                values = _config(
                    frequency=frequency,
                    bitrate=bitrate,
                    deviation=deviation,
                    tolerance_ppm=tolerance,
                )
                assert len(values) == registers.CONFIG_SIZE
