"""Work out the CMT2300A's configuration registers from the radio settings.

The maker describes only part of these registers. The formulas for the rest were worked out from the maker's
configuration tool and checked against published register sets. All settings are in Hz, bits per second and seconds.
"""

from bisect import bisect_left
import math
from typing import NamedTuple

XTAL = 26_000_000
# The receiver mixes the signal down to this intermediate frequency. The maker's tool uses whole hertz.
INTERMEDIATE_FREQUENCY = XTAL // 92
# Steps of the synthesizer in one crystal frequency
FRACTION = 1 << 20

# The radio's 64 byte FIFO also holds the length byte
MAX_PACKET_SIZE = 63
MAX_SYNC_SIZE = 8

# The accepted settings; the formulas were checked within them
MIN_BITRATE = 500
MAX_BITRATE = 250_000
MIN_DEVIATION = 4_000
MAX_DEVIATION = 200_000
MIN_DEVIATION_TO_BITRATE = 0.25
MAX_DEVIATION_TO_BITRATE = 15
MAX_HALF_WIDTH = 250_000
# Of the crystal of each device
MIN_TOLERANCE_PPM = 2.5
MAX_TOLERANCE_PPM = 40


class Band(NamedTuple):
    """A range that the synthesizer reaches with one divider."""

    low: float
    high: float
    divider: int
    divider_code: int

    def steps(self, frequency: float) -> int:
        """A frequency or a difference between two, in steps of the synthesizer."""
        return int(frequency * self.divider * FRACTION / XTAL)


# From here on, the oscillator runs in the upper part of its range
OSCILLATOR_SPLIT = 1680e6

# From the maker's application note AN199
BANDS = (
    Band(126.33e6, 170e6, 12, 3),
    Band(189.5e6, 252.67e6, 8, 2),
    Band(252.67e6, 340e6, 6, 5),
    Band(379e6, 510e6, 4, 1),
    Band(758e6, 1020e6, 2, 0),
)

# Half the width of the channel filters with codes 0 to 2; code 3 reaches MAX_HALF_WIDTH
CHANNEL_FILTERS = (25_000, 50_000, 100_000)
# Register 0x04 for each channel filter
CHANNEL_GAINS = (0xF0, 0xF0, 0x70, 0x30)
# The demodulator clocks with codes 0 to 4
DEMODULATOR_CLOCKS = tuple(XTAL / divider for divider in (256, 128, 64, 32, 16))
# Width of the digital filters with codes 0 to 6, as a part of half the demodulator clock; code 7 is wider
DIGITAL_FILTERS = (0.08, 0.1, 0.16, 0.18, 0.25, 0.33, 0.4)
# Bandwidth of the loop filter with each code, as a part of the loop's clock: that of a first-order filter with this
# gain in 64ths. Code 0 stands for no filter.
LOOP_FILTERS = tuple(
    gain / (128 - gain)
    for gain in (0, 56, 48, 40, 32, 28, 24, 20, 16, 14, 11, 8, 6, 4, 2, 1)
)
# Gains of the second loop, and which part of its minimum width the loop filter needs with each
SECOND_LOOP_GAINS = ((3, 0.348), (2, 0.42), (1, 0.558), (0, 1.04))
# How long the loop that recovers the bit clock takes to settle, completely or roughly, with a filter of bandwidth 1
CLOCK_LOOP_SETTLE_TIME = 3.9 / (XTAL / 48)
CLOCK_LOOP_ROUGH_TIME = 2.3 / (XTAL / 48)
# How many bits the slow frequency tracking averages over, and register 0x29: its low half selects this, its high half
# the fast tracking, which is about 64 to 85 times faster. Longer averages are never needed.
TRACKING = (
    (85, 0x26),
    (128, 0x39),
    (170, 0x38),
    (256, 0x4B),
    (341, 0x5A),
    (512, 0x6C),
    (1024, 0x7D),
)

# Registers 0x03, 0x5C and 0x5D by the lowest and the highest frequency of a band, then by dBm. No formula is known.
# The level also depends on the antenna matching of the module. These are for matching to 20 dBm, except for 13 dBm on
# 433 MHz, which is for matching to 13 dBm. Those for 868 MHz are the ones that OpenDTU uses.
OUTPUT_POWERS = {
    (420e6, 510e6): {
        13: (0x1C, 0x37, 0x0A),
        20: (0x1D, 0x8A, 0x18),
    },
    (840e6, 880e6): {
        -10: (0x1C, 0x05, 0x01),
        0: (0x1C, 0x10, 0x02),
        5: (0x1C, 0x1F, 0x03),
        7: (0x1C, 0x28, 0x04),
        10: (0x1C, 0x39, 0x06),
        13: (0x1C, 0x53, 0x09),
        14: (0x1C, 0x5E, 0x0B),
        16: (0x1C, 0x7D, 0x0C),
        17: (0x1D, 0x4A, 0x0C),
    },
    (902e6, 928e6): {
        20: (0x1D, 0xC8, 0x10),
    },
}
LOWEST_POWER = (0x1C, 0x00, 0x00)

# Registers 0x0C to 0x17: standby after sending, stay in receive mode after a packet, and hold the signal strength
# measured at the sync word, averaged over 8 values. The calibration of the sleep timer's oscillator is off, as AN142
# advises for when the timer is not used. With it, 3 of 400 changes to receive mode took over 5 ms instead of under 2.
SYSTEM_BANK = bytes.fromhex("AE 00 35 00 00 F4 10 E2 42 20 12 81")

# Power ramp registers for some bitrates; the closest one is used
POWER_RAMPS = {
    2_400: (0x42, 0xB0),
    5_000: (0x1F, 0x90),
    10_000: (0x0F, 0x70),
    19_200: (0x07, 0x70),
    40_000: (0x03, 0x30),
    100_000: (0x00, 0x30),
}


def find_band(frequency: float) -> Band | None:
    return next((band for band in BANDS if band.low <= frequency < band.high), None)


def output_powers(frequency: float) -> dict[int, tuple[int, int, int]]:
    """The registers for each output power in dBm that is known on this frequency."""
    for (low, high), powers in OUTPUT_POWERS.items():
        if low <= frequency <= high:
            return powers
    return {}


def deviation_range(bitrate: float) -> tuple[float, float]:
    """The lowest and the highest deviation that the receiver handles at this bitrate."""
    return (
        max(MIN_DEVIATION, bitrate * MIN_DEVIATION_TO_BITRATE),
        min(
            MAX_DEVIATION,
            bitrate * MAX_DEVIATION_TO_BITRATE,
            MAX_HALF_WIDTH - bitrate / 2,
        ),
    )


def largest_offset(frequency: float, tolerance_ppm: float) -> float:
    """How far two devices are apart when their crystals are off in opposite directions."""
    return 2 * frequency * tolerance_ppm / 1e6


def _signal_half_width(bitrate: float, deviation: float) -> float:
    return bitrate / 2 + deviation


def filter_half_width(bitrate: float, deviation: float, offset: float) -> float:
    """Half the width that the channel filter needs, which can be more than MAX_HALF_WIDTH.

    It must pass the signal, and with a fifth of extra width also a signal that is off by the offset.
    """
    half_width = _signal_half_width(bitrate, deviation)
    return max(half_width, (half_width + offset) / 1.2)


def tracking_room(frequency: float) -> float:
    """How far the receiver can follow a signal that is off its frequency.

    The synthesizer cannot be moved past a whole multiple of the crystal, so tracking must stop before one.
    """
    band = find_band(frequency)
    fraction = band.steps(frequency + INTERMEDIATE_FREQUENCY) % FRACTION
    return 0.95 * min(fraction, FRACTION - fraction) / FRACTION * XTAL / band.divider


def _synthesizer_registers(steps: int, code: int) -> bytes:
    """Whole multiples of the crystal, then 20 bits for the fraction with a 4 bit code above them."""
    whole, fraction = divmod(steps, FRACTION)
    return bytes((whole, *(code << 20 | fraction).to_bytes(3, "little")))


def _narrowest_loop(minimum: float) -> int:
    """The code of the narrowest loop filter that is at least minimum wide, or 0 if there is none."""
    return sum(width >= minimum for width in LOOP_FILTERS)


def _clock_loops(bitrate: float) -> tuple[int, int]:
    """The filters of the loop that recovers the bit clock, before and after it has locked.

    The loop has to settle within a sixth of a bit. A fast bitrate leaves no filter that settles completely, so a less
    exact one or else the widest is used, and only until the loop has locked.
    """
    locked = _narrowest_loop(6 * bitrate * CLOCK_LOOP_SETTLE_TIME)
    first = locked or _narrowest_loop(6 * bitrate * CLOCK_LOOP_ROUGH_TIME) or 1
    return first, locked


def _cmt_bank(band: Band, channel_filter: int, amplifier: int) -> bytes:
    """Registers 0x00 to 0x0B."""
    # An offset of 26 on the lower bands and none above; some published sets for 868 MHz differ
    rssi_correction = "11 02 02 00" if band is BANDS[-1] else "91 02 02 D0"
    return bytes(
        (0x00, 0x66, 0xEC, amplifier, CHANNEL_GAINS[channel_filter], 0x80, 0x14, 0x08)
    ) + bytes.fromhex(rssi_correction)


def _frequency_bank(band: Band, frequency: float) -> bytes:
    """Registers 0x18 to 0x1F: the receive and the transmit frequency."""
    amplifier_supply = 0x8 if frequency >= 500e6 else 0
    oscillator = 6 if frequency * band.divider < OSCILLATOR_SPLIT else 1
    return _synthesizer_registers(
        band.steps(frequency + INTERMEDIATE_FREQUENCY),
        amplifier_supply | band.divider_code,
    ) + _synthesizer_registers(band.steps(frequency), oscillator)


def _data_rate_bank(
    band: Band,
    frequency: float,
    bitrate: float,
    deviation: float,
    offset: float,
    channel_filter: int,
) -> bytes:
    """Registers 0x20 to 0x37: the demodulator, for a signal that is up to offset away from the frequency."""
    half_width = _signal_half_width(bitrate, deviation)

    # The slowest demodulator clock that still covers the signal at the largest offset, or else the fastest
    slowest_clock = max(
        (1.7 * offset + half_width) / 0.348,
        (1.7 * offset - half_width) / 0.288,
        half_width / 0.204,
        8 * bitrate,
    )
    clock_code = bisect_left(DEMODULATOR_CLOCKS[:-1], slowest_clock)
    clock = DEMODULATOR_CLOCKS[clock_code]
    digital_filter = bisect_left(DIGITAL_FILTERS, half_width / (clock / 2))

    # A loop must follow the data, which changes at up to half the bitrate. 3.14 is how the published sets round pi.
    loop_minimum = 3.14 * bitrate / clock
    first_loop = _narrowest_loop(loop_minimum / 0.66)
    # With the highest gain that leaves a loop filter wide enough
    second_gain, second_loop = next(
        (gain, code)
        for gain, factor in SECOND_LOOP_GAINS
        if (code := _narrowest_loop(loop_minimum / factor))
    )

    clock_loop, locked_loop = _clock_loops(bitrate)

    # Slow tracking averages over 64 times the time the demodulator needs for its first bit
    first_bit = 1 + bitrate * (20e-6 + 30 / clock)
    tracking = next(value for bits, value in TRACKING if bits >= 64 * first_bit)
    tracking_limit = band.steps(min(offset, tracking_room(frequency)))

    # The signal strength is averaged for longer than the clock loop needs, and for at least 91.6 us
    average_time = max(5 * CLOCK_LOOP_SETTLE_TIME / LOOP_FILTERS[clock_loop], 91.56e-6)
    signal_average = max(0, math.ceil(math.log2(average_time * bitrate / 0.71875)))

    high_intermediate_frequency = INTERMEDIATE_FREQUENCY + half_width > 1.1e6 / 3
    rate = int(bitrate * (1 << 26) / XTAL)
    rate_and_filter = high_intermediate_frequency << 22 | channel_filter << 20 | rate
    return bytes(
        (
            *rate_and_filter.to_bytes(3, "little"),  # 0x20
            clock_loop << 4 | locked_loop,  # 0x23
            second_gain << 6 | digital_filter << 3 | clock_code,  # 0x24
            second_loop << 4 | first_loop,  # 0x25
            int(256 * deviation / clock),  # 0x26
            tracking_limit >> 8,  # 0x27
            0x9F,  # 0x28
            tracking,  # 0x29
            *(0x29, 0x29, 0xC0),  # 0x2A
            *int(XTAL / bitrate).to_bytes(2, "little"),  # 0x2D
            0x53,  # 0x2F
            signal_average << 3,  # 0x30
            *(0x00, 0xB4, 0x00, 0x00, 0x01, 0x00, 0x00),  # 0x31
        )
    )


def _baseband_bank(
    preamble_size: int,
    sync_value: list[int],
    payload_length: int,
    crc: bool,
    whitening: bool,
) -> bytes:
    """Registers 0x38 to 0x54: the packets."""
    # Whether packets start with their length, and the length, which the driver sets for each packet if it varies
    length = (0x00, payload_length - 1) if payload_length else (0x01, MAX_PACKET_SIZE)
    return bytes(
        (
            # Packet mode. A longer preamble in the detector would only make it miss packets.
            min(preamble_size, 2) << 3 | 0x02,  # 0x38
            *preamble_size.to_bytes(2, "little"),  # 0x39
            0xAA,  # 0x3B
            (len(sync_value) - 1) << 1,  # 0x3C
            # The first byte sent is in the last of the eight sync word registers
            *bytes(sync_value[::-1]).rjust(MAX_SYNC_SIZE, b"\0"),  # 0x3D
            *length,  # 0x45
            *bytes(5),  # 0x47: no node address
            0x03 if crc else 0x00,  # 0x4C: polynomial 0x8005, over the length byte too
            *(0xFF, 0xFF),  # 0x4D: CRC start value
            0x4C if whitening else 0x00,  # 0x4F: the same PN9 sequence as TI's radios
            0xFF,  # 0x50: low bits of the PN9 start value
            *(0x00, 0x00, 0x1F, 0x10),  # 0x51
        )
    )


def _transmit_bank(
    band: Band, bitrate: float, deviation: float, power: tuple[int, int]
) -> bytes:
    """Registers 0x55 to 0x5F."""
    ramp = POWER_RAMPS[
        min(POWER_RAMPS, key=lambda known: abs(math.log(known / bitrate)))
    ]
    return bytes(
        (
            0x50,  # 0x55: FSK without a Gaussian filter
            *band.steps(deviation).to_bytes(3, "little"),  # 0x56
            *ramp,  # 0x59
            0x00,  # 0x5B
            *power,  # 0x5C
            0x7F if bitrate >= 100_000 else 0x3F,  # 0x5E
            0x7F,  # 0x5F
        )
    )


def config_registers(
    *,
    frequency: float,
    bitrate: float,
    deviation: float,
    tolerance_ppm: float,
    preamble_size: int,
    sync_value: list[int],
    payload_length: int,
    crc: bool,
    whitening: bool,
    power: int | None,
) -> bytes:
    """Registers 0x00 to 0x5F.

    tolerance_ppm is the error of each device's crystal. A payload_length of 0 selects packets that start with their
    length. Without a power in dBm the amplifier stays at its lowest setting.

    The caller checks the settings against the limits above, as settings beyond them can give wrong registers. That
    includes filter_half_width(), and whether tracking_room() is enough for the offset.
    """
    band = find_band(frequency)
    offset = largest_offset(frequency, tolerance_ppm)
    channel_filter = bisect_left(
        CHANNEL_FILTERS, filter_half_width(bitrate, deviation, offset)
    )
    power_registers = LOWEST_POWER if power is None else output_powers(frequency)[power]
    return b"".join(
        (
            _cmt_bank(band, channel_filter, power_registers[0]),
            SYSTEM_BANK,
            _frequency_bank(band, frequency),
            _data_rate_bank(
                band, frequency, bitrate, deviation, offset, channel_filter
            ),
            _baseband_bank(preamble_size, sync_value, payload_length, crc, whitening),
            _transmit_bank(band, bitrate, deviation, power_registers[1:]),
        )
    )
