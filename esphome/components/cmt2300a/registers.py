"""Work out the CMT2300A's configuration registers from the radio settings.

The maker describes only part of these registers. The rest follows from the formulas below, which give the same values
as published register sets. All settings are in Hz, bits per second and seconds.
"""

from dataclasses import dataclass

XTAL = 26_000_000
# The receiver mixes the signal down to this intermediate frequency
INTERMEDIATE_FREQUENCY = XTAL / 92
FRACTION = 1 << 20

CONFIG_SIZE = 0x60


@dataclass(frozen=True)
class Band:
    """A range that the synthesizer reaches with one oscillator setting and one divider."""

    low: float
    high: float
    oscillator: int
    divider_code: int
    divider: int


BANDS = (
    Band(126.33e6, 140e6, 6, 3, 12),
    Band(140e6, 170e6, 1, 3, 12),
    Band(189.5e6, 210e6, 6, 2, 8),
    Band(210e6, 252.67e6, 1, 2, 8),
    Band(252.67e6, 280e6, 6, 5, 6),
    Band(280e6, 340e6, 1, 5, 6),
    Band(379e6, 420e6, 6, 1, 4),
    Band(420e6, 510e6, 1, 1, 4),
    Band(758e6, 840e6, 6, 0, 2),
    Band(840e6, 1020e6, 1, 0, 2),
)

# The ranges in which the formulas were compared with other register sets
MIN_BITRATE = 500
MAX_BITRATE = 250_000
MIN_DEVIATION = 4_000
MAX_DEVIATION = 200_000
MIN_DEVIATION_TO_BITRATE = 0.25
MAX_DEVIATION_TO_BITRATE = 15
MAX_HALF_WIDTH = 250_000
MIN_TOLERANCE_PPM = 5
MAX_TOLERANCE_PPM = 80

# Half the width of the channel filter for each of its codes, and the gain setting that goes with it
CHANNEL_FILTERS = ((25_000, 0xF0), (50_000, 0xF0), (100_000, 0x70), (250_000, 0x30))
# Width of the digital filter for each of its codes, as a part of half the demodulator clock
DIGITAL_FILTERS = (0.08, 0.1, 0.16, 0.18, 0.25, 0.33, 0.4)
# Bandwidth of a loop filter for each of its codes, as a part of its clock
LOOP_FILTERS = (
    1,
    7 / 9,
    3 / 5,
    5 / 11,
    1 / 3,
    7 / 25,
    3 / 13,
    5 / 27,
    1 / 7,
    7 / 57,
    11 / 117,
    1 / 15,
    3 / 61,
    1 / 31,
    1 / 63,
    1 / 127,
)
# Step of the slow frequency tracking and its code, largest step first
SLOW_TRACKING_STEPS = (
    (1 / 85, 0x6),
    (1 / 128, 0x9),
    (1 / 170, 0x8),
    (1 / 256, 0xB),
    (1 / 341, 0xA),
    (1 / 512, 0xC),
    (1 / 1024, 0xD),
    (1 / 2048, 0xE),
    (1 / 4096, 0xF),
)
# Step of the fast frequency tracking for each of its codes
FAST_TRACKING_STEPS = (
    2,
    20 / 13,
    1,
    1 / 2,
    1 / 4,
    20 / 107,
    1 / 8,
    1 / 16,
    1 / 32,
    1 / 64,
    1 / 128,
    1 / 256,
    1 / 512,
    1 / 1024,
    1 / 2048,
    1 / 4096,
)


def find_band(frequency: float) -> Band | None:
    return next((band for band in BANDS if band.low <= frequency < band.high), None)


def _synthesizer(frequency: float, divider: int) -> tuple[int, int]:
    """The whole and the fractional part of the ratio between the oscillator and the crystal."""
    return divmod(int(frequency * divider * FRACTION / XTAL), FRACTION)


def frequency_registers(frequency: float) -> bytes:
    """Registers 0x18 to 0x1F."""
    band = find_band(frequency)
    rx, rx_fraction = _synthesizer(frequency + INTERMEDIATE_FREQUENCY, band.divider)
    tx, tx_fraction = _synthesizer(frequency, band.divider)
    high_band = 0x80 if frequency >= 500e6 else 0
    return bytes(
        (
            rx,
            *(rx_fraction & 0xFFFF).to_bytes(2, "little"),
            high_band | band.divider_code << 4 | rx_fraction >> 16,
            tx,
            *(tx_fraction & 0xFFFF).to_bytes(2, "little"),
            band.oscillator << 4 | tx_fraction >> 16,
        )
    )


def _narrowest_loop(minimum: float) -> int | None:
    """The code of the narrowest loop filter that is at least minimum wide; code 0 is never needed."""
    return next(
        (code for code in range(15, 0, -1) if LOOP_FILTERS[code] >= minimum), None
    )


@dataclass(frozen=True)
class Receiver:
    """The demodulator settings for one combination of radio settings."""

    channel_filter: int
    high_intermediate_frequency: bool
    decimation: int
    digital_filter: int
    first_loop: int
    second_loop: int
    second_loop_gain: int
    deviation: int
    tracking_limit: int
    clock_loop: int
    clock_loop_locked: int
    slow_tracking: int
    fast_tracking: int
    signal_average: int


def receiver_settings(
    frequency: float, bitrate: float, deviation: float, tolerance_ppm: float
) -> Receiver:
    """Work out the demodulator; tolerance_ppm is the error of both devices' crystals together."""
    band = find_band(frequency)
    offset = frequency * tolerance_ppm / 1e6
    half_width = bitrate / 2 + deviation

    # The filter must pass the signal, and with a fifth of extra width also a signal that is off by the offset
    channel_filter = next(
        (
            code
            for code, (width, _) in enumerate(CHANNEL_FILTERS)
            if width >= half_width and 1.2 * width >= half_width + offset
        ),
        len(CHANNEL_FILTERS) - 1,
    )

    # The slowest demodulator clock that still covers the signal at the largest offset
    decimation = 0
    clock = XTAL / 256
    while decimation < 4 and (
        0.348 * clock < 1.7 * offset + half_width
        or 0.288 * clock < 1.7 * offset - half_width
        or 0.204 * clock < half_width
        or clock < 8 * bitrate
    ):
        decimation += 1
        clock *= 2

    digital_filter = next(
        (
            code
            for code, width in enumerate(DIGITAL_FILTERS)
            if width * clock / 2 >= half_width
        ),
        len(DIGITAL_FILTERS),
    )

    # A loop must follow the data, which changes at up to half the bitrate. 6.28 is how the published sets round 2 pi.
    loop_minimum = 6.28 * bitrate / 2 / clock
    first_loop = _narrowest_loop(loop_minimum / 0.66) or 0
    # With the highest gain that leaves a loop filter wide enough
    second_loop, second_loop_gain = next(
        (
            (code, gain)
            for gain, factor in ((3, 0.348), (2, 0.42), (1, 0.558), (0, 1.04))
            if (code := _narrowest_loop(loop_minimum / factor)) is not None
        ),
        (0, 0),
    )

    # The synthesizer cannot be moved past a whole multiple of the crystal, so tracking must stop before one
    _, fraction = _synthesizer(frequency + INTERMEDIATE_FREQUENCY, band.divider)
    room = min(fraction, FRACTION - fraction) / FRACTION * XTAL / band.divider
    tracking_limit = int(min(offset, 0.95 * room) * band.divider / XTAL * FRACTION) >> 8

    # The loop that recovers the bit clock has to settle within a sixth of a bit. A fast bitrate leaves no filter
    # that settles completely, so a less exact one is used, and only until the loop has locked.
    clock_loop_rate = XTAL / 96 * 2
    settle_time = 1 / (6 * bitrate)
    settling = 3.9
    clock_loop = _narrowest_loop(settling / clock_loop_rate / settle_time)
    clock_loop_locked = clock_loop or 0
    if clock_loop is None:
        settling = 2.3
        clock_loop = _narrowest_loop(settling / clock_loop_rate / settle_time) or 1
    clock_loop_time = settling / (clock_loop_rate * LOOP_FILTERS[clock_loop])

    # Slow tracking averages over 64 times the time the demodulator needs for its first bit
    slow_step, slow_tracking = next(
        (
            entry
            for entry in SLOW_TRACKING_STEPS
            if entry[0] <= 1 / (64 * (1 + bitrate * (20e-6 + 30 / clock)))
        ),
        SLOW_TRACKING_STEPS[-1],
    )
    # Fast tracking has to be much faster than that
    fast_tracking = next(
        (
            code
            for code in range(15, 0, -1)
            if FAST_TRACKING_STEPS[code] >= 62 * slow_step
        ),
        0,
    )

    # The signal strength is averaged for longer than the clock loop needs, and for at least 91.6 us
    average_time = max(5 * clock_loop_time, 91.56e-6)
    signal_average = next(
        (code for code in range(15) if 0.71875 * 2**code / bitrate >= average_time), 15
    )

    return Receiver(
        channel_filter=channel_filter,
        high_intermediate_frequency=INTERMEDIATE_FREQUENCY + half_width > 1.1e6 / 3,
        decimation=decimation,
        digital_filter=digital_filter,
        first_loop=first_loop,
        second_loop=second_loop,
        second_loop_gain=second_loop_gain,
        deviation=int(256 * deviation / clock),
        tracking_limit=tracking_limit,
        clock_loop=clock_loop,
        clock_loop_locked=clock_loop_locked,
        slow_tracking=slow_tracking,
        fast_tracking=fast_tracking,
        signal_average=signal_average,
    )


def data_rate_registers(receiver: Receiver, bitrate: float) -> bytes:
    """Registers 0x20 to 0x37."""
    rate = int(bitrate * (1 << 26) / XTAL)
    return bytes(
        (
            *(rate & 0xFFFF).to_bytes(2, "little"),
            receiver.high_intermediate_frequency << 6
            | receiver.channel_filter << 4
            | rate >> 16,
            receiver.clock_loop << 4 | receiver.clock_loop_locked,
            receiver.second_loop_gain << 6
            | receiver.digital_filter << 3
            | receiver.decimation,
            receiver.second_loop << 4 | receiver.first_loop,
            receiver.deviation,
            receiver.tracking_limit,
            0x9F,
            receiver.fast_tracking << 4 | receiver.slow_tracking,
            *(0x29, 0x29, 0xC0),
            *int(XTAL / bitrate).to_bytes(2, "little"),
            0x53,
            receiver.signal_average << 3,
            *(0x00, 0xB4, 0x00, 0x00, 0x01, 0x00, 0x00),
        )
    )


def packet_registers(
    preamble_size: int,
    sync_value: list[int],
    payload_length: int,
    max_payload_length: int,
    crc: bool,
    whitening: bool,
) -> bytes:
    """Registers 0x38 to 0x54. A payload_length of 0 selects packets that start with their length."""
    # A longer preamble in the detector would only make it miss packets
    detected_preamble = min(preamble_size, 2)
    packet_mode = 0x02
    length = (
        bytes((0x00, payload_length - 1))
        if payload_length
        else bytes((0x01, max_payload_length))
    )
    # The first byte sent is in the last of the eight sync word registers
    sync = bytes(reversed(sync_value)).rjust(8, b"\0")
    return bytes(
        (
            detected_preamble << 3 | packet_mode,
            *preamble_size.to_bytes(2, "little"),
            0xAA,
            (len(sync_value) - 1) << 1,
            *sync,
            *length,
            *bytes(5),  # No node address
            0x03 if crc else 0x00,  # Polynomial 0x8005, over the length byte too
            *(0xFF, 0xFF),  # CRC start value
            0x4C if whitening else 0x00,  # The same PN9 sequence as TI's radios
            0xFF,  # Low bits of the PN9 start value
            *(0x00, 0x00),
            *(0x1F, 0x10),
        )
    )


@dataclass(frozen=True)
class OutputPower:
    """Power amplifier settings, known only for some levels; matching is the kind of antenna circuit they are for."""

    high_power_matching: bool
    registers: tuple[int, int]


# By the lowest and the highest frequency of a band, then by dBm. The published register sets give no formula.
OUTPUT_POWER = {
    (420e6, 510e6): {
        13: OutputPower(False, (0x37, 0x0A)),
        20: OutputPower(True, (0x8A, 0x18)),
    },
    (840e6, 880e6): {
        -10: OutputPower(False, (0x03, 0x01)),
        13: OutputPower(False, (0x42, 0x0C)),
        14: OutputPower(False, (0x5E, 0x0D)),
    },
    (902e6, 928e6): {
        20: OutputPower(True, (0xC8, 0x10)),
    },
}

# Power ramp registers for some bitrates
POWER_RAMPS = {
    2_400: (0x42, 0xB0),
    5_000: (0x1F, 0x90),
    10_000: (0x0F, 0x70),
    19_200: (0x07, 0x70),
    40_000: (0x03, 0x30),
    100_000: (0x00, 0x30),
}


def output_powers(frequency: float) -> dict[int, OutputPower]:
    return next(
        (
            powers
            for (low, high), powers in OUTPUT_POWER.items()
            if low <= frequency <= high
        ),
        {},
    )


def transmit_registers(
    frequency: float, bitrate: float, deviation: float, power: OutputPower | None
) -> bytes:
    """Registers 0x55 to 0x5F. Without a power the amplifier stays at its lowest setting."""
    step = int(deviation * find_band(frequency).divider * FRACTION / XTAL)
    ramp = POWER_RAMPS[
        min(POWER_RAMPS, key=lambda known: max(known / bitrate, bitrate / known))
    ]
    return bytes(
        (
            0x50,  # FSK without a Gaussian filter
            *step.to_bytes(3, "little"),
            *ramp,
            0x00,
            *(power.registers if power else (0x00, 0x00)),
            0x7F if bitrate >= 100_000 else 0x3F,
            0x7F,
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
    max_payload_length: int,
    crc: bool,
    whitening: bool,
    power: OutputPower | None,
) -> bytes:
    """All registers from 0x00 on."""
    receiver = receiver_settings(frequency, bitrate, deviation, tolerance_ppm)
    _, gain = CHANNEL_FILTERS[receiver.channel_filter]
    matching = 0x1D if power and power.high_power_matching else 0x1C
    low_band = frequency < 758e6
    registers = b"".join(
        (
            bytes((0x00, 0x66, 0xEC, matching, gain, 0x80, 0x14, 0x08)),
            # Correction of the signal strength
            bytes((0x91, 0x02, 0x02, 0xD0) if low_band else (0x11, 0x02, 0x02, 0x50)),
            # Standby after sending; stay in receive mode after a packet
            bytes((0xAE, 0xE0, 0x35, 0x00, 0x00, 0xF4, 0x10, 0xE2, 0x42, 0x20)),
            # Hold the signal strength measured at the sync word, averaged over 8 values
            bytes((0x12, 0x81)),
            frequency_registers(frequency),
            data_rate_registers(receiver, bitrate),
            packet_registers(
                preamble_size,
                sync_value,
                payload_length,
                max_payload_length,
                crc,
                whitening,
            ),
            transmit_registers(frequency, bitrate, deviation, power),
        )
    )
    assert len(registers) == CONFIG_SIZE
    return registers
