from .st7701s import st7701s

# fmt: off
st7701s.extend(
    "PIMORONI_PRESTO",
    requires={"rp2"},
    rp2_board="pimoroni_pico_plus_2w",
    width=480,
    height=480,
    native_height=480,
    # The PCB fixes the bus wiring. Pulse widths and back porches must
    # match the panel's RGBCTRL (0xC3) settings below.
    fixed_options=(
        "dimensions", "data_pins", "hsync_pin", "vsync_pin", "de_pin", "pclk_pin",
        "enable_pin", "cs_pin", "dc_pin", "reset_pin", "spi_mode", "pixel_mode",
        "hsync_pulse_width", "hsync_back_porch", "vsync_pulse_width", "vsync_back_porch",
    ),
    reset_delay=150,
    cs_pin=28,
    clk_pin=26,
    mosi_pin=27,
    # Hold the two unused RGB666 inputs low during RGB565 scanout.
    enable_pin=[{"number": 17, "inverted": True}, {"number": 18, "inverted": True}],
    de_pin=21,
    hsync_pin=19,
    vsync_pin=20,
    pclk_pin=22,
    pclk_frequency="10714286Hz",
    pclk_inverted=False,
    hsync_front_porch=4,
    hsync_pulse_width=16,
    hsync_back_porch=30,
    vsync_front_porch=5,
    vsync_pulse_width=8,
    vsync_back_porch=5,
    # ST7701 interface mode. Only the upper 5/6/5 bits are driven.
    pixel_mode="18bit",
    invert_colors=True,
    data_pins={
        "red": [5, 4, 3, 2, 1],
        "green": [11, 10, 9, 8, 7, 6],
        "blue": [16, 15, 14, 13, 12],
    },
    # The standard ST7701S sequence leaves bank 0 selected. Apply the
    # Presto timing registers here to keep the image horizontally aligned.
    add_init_sequence=(
        (0xC2, 0x31, 0x01),
        (0xC3, 0x80, 0x2E, 0x0E),
        (0xFF, 0x77, 0x01, 0x00, 0x00, 0x00),
    ),
)
