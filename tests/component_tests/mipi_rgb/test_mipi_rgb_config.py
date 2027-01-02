"""Tests for mipi_rgb configuration validation."""

from collections.abc import Generator

import pytest

from esphome import config_validation as cv

# Importing these registers their pin schemas with pins.PIN_SCHEMA_REGISTRY so that
# models referencing IO-expander-backed pins in their defaults (e.g. the LilyGO
# T-RGB boards via xl9535, SEEED-INDICATOR-D1 via pca9554, or the Waveshare panels
# via ch422g) can be validated by the mipi_rgb CONFIG_SCHEMA in this test.
import esphome.components.ch422g  # noqa: F401
from esphome.components.display import get_display_metadata
from esphome.components.esp32 import (
    KEY_BOARD,
    VARIANT_ESP32C3,
    VARIANT_ESP32P4,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.mipi import DriverChip
import esphome.components.pca9554  # noqa: F401
from esphome.components.rp2.const import VARIANT_RP2040, VARIANT_RP2350
import esphome.components.xl9535  # noqa: F401
from esphome.config import validate_config
from esphome.const import (
    CONF_BLUE,
    CONF_DIMENSIONS,
    CONF_GREEN,
    CONF_HEIGHT,
    CONF_INIT_SEQUENCE,
    CONF_MIRROR_X,
    CONF_MIRROR_Y,
    CONF_RED,
    CONF_SWAP_XY,
    CONF_WIDTH,
    KEY_VARIANT,
    PlatformFramework,
)
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

# A generic set of data pins so that models without a default pin assignment
# (e.g. CUSTOM and RPI) still validate.
DATA_PINS = {
    CONF_RED: [1, 2, 3, 4, 5],
    CONF_GREEN: [6, 7, 8, 9, 10, 11],
    CONF_BLUE: [12, 13, 14, 15, 16],
}


@pytest.fixture(autouse=True)
def _remove_test_models() -> Generator[None]:
    """Unregister chips created by a test.

    display.py modules drain DriverChip.models when first imported, so a
    leftover TEST-* chip could become a selectable model there.
    """
    existing = set(DriverChip.models)
    yield
    for name in set(DriverChip.models) - existing:
        del DriverChip.models[name]


def _set_s3(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_BOARD: "esp32-s3-devkitc-1",
            KEY_VARIANT: VARIANT_ESP32S3,
        },
    )


def test_configuration_success(set_core_config: SetCoreConfigCallable) -> None:
    """Every predefined model validates once required defaults are supplied."""
    _set_s3(set_core_config)

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS

    for name, model in MODELS.items():
        if model.get_default("rp2_board"):
            continue  # Board-specific pins are validated on RP2350 below.
        config = {"model": name, "data_pins": DATA_PINS, "pclk_pin": 21}
        if model.initsequence is None:
            config[CONF_INIT_SEQUENCE] = [[0xA0, 0x01]]
        if not model.get_default(CONF_WIDTH):
            config[CONF_DIMENSIONS] = {CONF_WIDTH: 480, CONF_HEIGHT: 480}
        CONFIG_SCHEMA(config)


def test_transform_matches_model_support(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The transform schema only accepts the axes a model actually supports."""
    _set_s3(set_core_config)

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS

    # The full-height ST7701S supports both mirror axes but not swap_xy (RGB displays
    # never support axis swapping).
    model = MODELS["ST7701S"]
    assert model.transforms == {CONF_MIRROR_X, CONF_MIRROR_Y}

    base = {"model": "ST7701S", "data_pins": DATA_PINS, "pclk_pin": 21}
    CONFIG_SCHEMA({**base, "transform": {"mirror_x": True, "mirror_y": False}})

    # An unsupported axis may be explicitly disabled (a harmless no-op)...
    CONFIG_SCHEMA(
        {**base, "transform": {"mirror_x": True, "mirror_y": False, "swap_xy": False}}
    )

    # ...but enabling it reports a clear, model-specific error.
    with pytest.raises(cv.Invalid, match="'swap_xy' is not supported by this model"):
        CONFIG_SCHEMA(
            {
                **base,
                "transform": {"mirror_x": True, "mirror_y": False, "swap_xy": True},
            }
        )


def test_st7701s_only_supports_mirror_x(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """ST7701S panels shorter than full height only expose mirror_x.

    mirror_y only works at full height (864px), so the LilyGO 480px panels must
    reject a mirror_y transform.
    """
    _set_s3(set_core_config)

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS

    model = MODELS["T-RGB-2.1"]
    assert model.transforms == {CONF_MIRROR_X}
    assert CONF_SWAP_XY not in model.transforms

    base = {"model": "T-RGB-2.1"}
    CONFIG_SCHEMA({**base, "transform": {"mirror_x": True}})

    with pytest.raises(cv.Invalid, match="'mirror_y' is not supported by this model"):
        CONFIG_SCHEMA({**base, "transform": {"mirror_x": True, "mirror_y": True}})


def test_pure_rgb_model_has_hardware_rotation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A model with no init sequence has no command interface, so no transform
    can be applied in panel silicon (MADCTL).

    The driver itself handles rotation directly in the framebuffer without
    allocating software rotation buffers, so has_hardware_rotation is True.
    """
    _set_s3(set_core_config)

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS

    model = MODELS["ESP32-8048S070"]
    assert model.initsequence == ()
    assert model.transforms == set()

    base = {"model": "ESP32-8048S070", "data_pins": DATA_PINS, "pclk_pin": 21}
    for rotation in (90, 180, 270):
        config = CONFIG_SCHEMA({**base, "id": f"rot_{rotation}", "rotation": rotation})
        assert not model.rotation_as_transform(config)
        metadata = get_display_metadata(config["id"])
        assert metadata.rotation == rotation
        assert metadata.has_hardware_rotation

    with pytest.raises(cv.Invalid, match="'mirror_x' is not supported by this model"):
        CONFIG_SCHEMA({**base, "transform": {"mirror_x": True}})


def test_metadata_records_rotation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A configured display rotation is recorded in the metadata.

    LVGL relies on this to flag a rotation set in the display config (see the
    mipi_spi tests for the end-to-end LVGL rejection).
    """
    _set_s3(set_core_config)

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    base = {"model": "ESP32-8048S070", "data_pins": DATA_PINS, "pclk_pin": 21}
    config = CONFIG_SCHEMA({**base, "id": "rotated", "rotation": 90})
    assert get_display_metadata(config["id"]).rotation == 90

    config = CONFIG_SCHEMA({**base, "id": "unrotated"})
    assert get_display_metadata(config["id"]).rotation == 0


@pytest.mark.parametrize(
    ("variant", "board", "model"),
    [
        # ESP32-8048S070 is a real Sunton board wired for ESP32-S3 (e.g. its
        # default de_pin is GPIO41, which doesn't exist on S31), so it is
        # only meaningful as a config on that variant.
        (VARIANT_ESP32S3, "esp32-s3-devkitc-1", "ESP32-8048S070"),
        # P4 and S31 use the pin-agnostic CUSTOM model so this only checks
        # that the chip itself is accepted, independent of board wiring.
        (VARIANT_ESP32P4, "esp32-p4-evboard", "CUSTOM"),
        # No dedicated board is registered for ESP32-S31 yet; an unknown board
        # name simply skips per-board pin validation.
        (VARIANT_ESP32S31, "esp32-s31-devkitc", "CUSTOM"),
    ],
)
def test_configuration_succeeds_on_supported_variants(
    variant: str, board: str, model: str, set_core_config: SetCoreConfigCallable
) -> None:
    """mipi_rgb requires a chip with an RGB LCD peripheral: S3, P4 or S31."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: board, KEY_VARIANT: variant},
    )

    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    config = {"model": model, "data_pins": DATA_PINS, "pclk_pin": 21}
    if model == "CUSTOM":
        config[CONF_INIT_SEQUENCE] = [[0xA0, 0x01]]
        config[CONF_DIMENSIONS] = {CONF_WIDTH: 480, CONF_HEIGHT: 480}
    CONFIG_SCHEMA(config)


def test_st7701s_default_reset_delay() -> None:
    """ST7701S instances default to a 50ms reset delay.

    The datasheet's stated 5ms is too short in practice; ST7701S overrides the
    DriverChip default of 10ms with its own default of 50ms.
    """
    from esphome.components.mipi_rgb.models.st7701s import st7701s

    assert st7701s.get_default("reset_delay") == 50


def test_st7701s_reset_delay_can_be_overridden() -> None:
    """An explicit reset_delay overrides the ST7701S default of 50ms."""
    from esphome.components.mipi_rgb.models.st7701s import ST7701S

    chip = ST7701S("TEST-ST7701S-RESET-DELAY", width=480, height=480, reset_delay=99)

    assert chip.get_default("reset_delay") == 99


def test_st7701s_extend_inherits_reset_delay_default() -> None:
    """extend() carries the 50ms default forward to derived board models.

    Every shipped ST7701S variant is built via ``st7701s.extend(...)`` rather
    than direct construction, so the override in ``ST7701S.__init__`` must
    survive that path (see DriverChip.extend, which re-passes the copied
    defaults as kwargs to the constructor).
    """
    from esphome.components.mipi_rgb.models.st7701s import st7701s

    extended = st7701s.extend("TEST-ST7701S-EXTEND", width=480, height=480)

    assert extended.get_default("reset_delay") == 50


def test_only_on_variant_rejects_unsupported_variant(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A variant without the RGB LCD peripheral (e.g. ESP32-C3) is rejected.

    Exercises the exact ``only_on_variant`` call used by ``mipi_rgb.display``
    directly, since building a full model config with GPIO numbers that are
    also valid on an unsupported variant like ESP32-C3 is unrelated to what
    this checks.
    """
    from esphome.components.esp32 import only_on_variant

    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: VARIANT_ESP32C3},
    )

    validator = only_on_variant(
        supported=[VARIANT_ESP32S3, VARIANT_ESP32P4, VARIANT_ESP32S31]
    )
    with pytest.raises(
        cv.Invalid,
        match=r"This feature is only available on ESP32S3, ESP32P4, ESP32S31",
    ):
        validator({})


def test_esp32_rejects_dither(set_core_config: SetCoreConfigCallable) -> None:
    """Dithering is specific to the indexed RP2350 backend."""
    _set_s3(set_core_config)
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="RP2"):
        CONFIG_SCHEMA({"model": "MAKERFABS-4", "dither": "NONE"})


def test_esp32_rejects_presto(set_core_config: SetCoreConfigCallable) -> None:
    """Reject the board before validating its pins on ESP32."""
    _set_s3(set_core_config)
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    CORE.raw_config = {"esp32": {}, "psram": {}}
    with pytest.raises(cv.Invalid, match="PIMORONI_PRESTO requires component 'rp2'"):
        CONFIG_SCHEMA({"model": "PIMORONI_PRESTO"})


def test_presto(set_core_config: SetCoreConfigCallable) -> None:
    """The board supplies its own 16 consecutive data pins and timings."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "pimoroni_pico_plus_2w", KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS

    config = CONFIG_SCHEMA({"model": "PIMORONI_PRESTO"})
    presto = MODELS["PIMORONI_PRESTO"]
    # The timing overrides rely on bank 0 still being selected.
    assert presto.initsequence[:-3] == MODELS["ST7701S"].initsequence
    assert presto.initsequence[-5:] == (
        (0xFF, 0x77, 0x01, 0x00, 0x00, 0x10),
        (0xCD, 0x08),
        (0xC2, 0x31, 0x01),
        (0xC3, 0x80, 0x2E, 0x0E),
        (0xFF, 0x77, 0x01, 0x00, 0x00, 0x00),
    )
    assert presto.get_sequence(config, add_reset=True)[:4] == (1, 0, 150, 255)
    assert config["pclk_frequency"] == 10714286
    assert config["hsync_pulse_width"] == 16
    assert config["hsync_back_porch"] == 30
    assert config["vsync_pulse_width"] == 8
    assert config["vsync_back_porch"] == 5
    assert [p["number"] for p in config["data_pins"]["red"]] == [5, 4, 3, 2, 1]
    overrides = {
        "pclk_frequency": "8MHz",
        "hsync_front_porch": 6,
        "vsync_front_porch": 3,
    }
    config = CONFIG_SCHEMA({"model": "PIMORONI_PRESTO", **overrides})
    assert config["pclk_frequency"] == 8_000_000
    assert config["hsync_front_porch"] == 6
    assert config["vsync_front_porch"] == 3


@pytest.mark.parametrize(
    "key",
    [
        "pclk_pin",
        "hsync_pulse_width",
        "hsync_back_porch",
        "vsync_pulse_width",
        "vsync_back_porch",
    ],
)
def test_presto_fixed_options(key: str, set_core_config: SetCoreConfigCallable) -> None:
    """Reject changes to panel wiring and timings fixed by RGBCTRL."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "pimoroni_pico_plus_2w", KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=f"fixes {key}"):
        CONFIG_SCHEMA({"model": "PIMORONI_PRESTO", key: 10})


def test_rp2040_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """The backend requires RP2350 DMA and PIO."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "rpipico", KEY_VARIANT: VARIANT_RP2040},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="RP2350"):
        CONFIG_SCHEMA({"model": "RPI"})


@pytest.mark.parametrize("board", ["rpipico2", "rpipico2w"])
def test_rp2350_requires_psram(
    board: str, set_core_config: SetCoreConfigCallable
) -> None:
    """Reject a generic RGB panel on a board without PSRAM support."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: board, KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=f"{board}.*PSRAM"):
        CONFIG_SCHEMA(
            {
                "model": "RPI",
                "dimensions": "480x480",
                "data_pins": DATA_PINS,
                "pclk_pin": 21,
            }
        )


@pytest.mark.parametrize(
    ("key", "value", "message"),
    [
        ("dimensions", "240x240", "native 480x480"),
        ("pclk_frequency", "12MHz", "at most 11 MHz"),
        ("hsync_pulse_width", 2, "PIO phase limits"),
        ("hsync_back_porch", 16387, "PIO phase limits"),
        ("vsync_front_porch", 1, "vsync_front_porch of at least 3 lines"),
        ("vsync_front_porch", 2, "vsync_front_porch of at least 3 lines"),
        ("vsync_back_porch", 0, "positive vertical timings"),
        ("data_pins", list(range(16)), "consecutive RGB565"),
        ("de_pin", {"number": 20, "inverted": True}, "non-inverted"),
        ("vsync_front_porch", 30, "512 total lines"),
        ("vsync_pin", 22, "immediately follow"),
        ("byte_order", "little_endian", "big-endian"),
    ],
)
def test_rp2350_scanout_limits(
    key: str, value: object, message: str, set_core_config: SetCoreConfigCallable
) -> None:
    """Reject invalid scanout geometry before configuring PIO and DMA."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "pimoroni_pico_plus_2", KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA, MODELS
    from esphome.components.mipi_rgb.rp2 import validate_scanout

    config = {
        "model": "RPI",
        "dimensions": "480x480",
        "data_pins": [7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8],
        "hsync_pin": 18,
        "vsync_pin": 19,
        "de_pin": 20,
        "pclk_pin": 21,
        "pclk_frequency": "8MHz",
        "hsync_front_porch": 4,
        "hsync_pulse_width": 16,
        "hsync_back_porch": 30,
        "vsync_front_porch": 3,
        "vsync_pulse_width": 8,
        "vsync_back_porch": 5,
    }
    validate_scanout(MODELS["RPI"], CONFIG_SCHEMA(config))
    with pytest.raises(cv.Invalid, match=message):
        validate_scanout(MODELS["RPI"], CONFIG_SCHEMA({**config, key: value}))


@pytest.fixture
def presto_config() -> ConfigType:
    """A complete configuration so final validation resolves bus IDs and pin claims."""
    return {
        "esphome": {"name": "test-presto"},
        "rp2": {"board": "pimoroni_pico_plus_2w"},
        "spi": {"interface": "software", "clk_pin": 26, "mosi_pin": 27},
        "display": [{"platform": "mipi_rgb", "model": "PIMORONI_PRESTO"}],
    }


def _config_errors(config: ConfigType) -> list[str]:
    return [str(error.msg) for error in validate_config(config, {}).errors]


def test_rp2350_rejects_second_rgb_display(presto_config: ConfigType) -> None:
    """Two RGB displays would share the same PIO and DMA resources."""
    presto_config["display"].append(
        {"platform": "mipi_rgb", "model": "PIMORONI_PRESTO"}
    )
    assert "RP2 supports one mipi_rgb display" in _config_errors(presto_config)


def test_rp2350_allows_other_display_platforms(presto_config: ConfigType) -> None:
    """Only mipi_rgb displays count towards the limit."""
    presto_config["i2c"] = {"sda": 24, "scl": 25}
    presto_config["display"].append(
        {"platform": "ssd1306_i2c", "model": "SSD1306 128x64"}
    )
    assert not _config_errors(presto_config)


@pytest.mark.parametrize("pin", [17, 18])
def test_presto_requires_both_enable_pins(presto_config: ConfigType, pin: int) -> None:
    """Reject another component taking either of the panel's enable pins."""
    presto_config["output"] = [{"platform": "gpio", "id": "shared_pin", "pin": pin}]
    assert "Required panel pins are used in multiple places" in _config_errors(
        presto_config
    )


@pytest.mark.parametrize(
    ("key", "value", "message"),
    [
        ("interface", "hardware", "9-bit panel initialisation requires software SPI"),
        ("clk_pin", 23, "PIMORONI_PRESTO requires clk_pin on GPIO26"),
        ("mosi_pin", 23, "PIMORONI_PRESTO requires mosi_pin on GPIO27"),
        (
            "clk_pin",
            {"number": 26, "inverted": True},
            "PIMORONI_PRESTO requires clk_pin on GPIO26",
        ),
        (
            "mosi_pin",
            {"number": 27, "inverted": True},
            "PIMORONI_PRESTO requires mosi_pin on GPIO27",
        ),
    ],
)
def test_presto_spi_wiring(
    presto_config: ConfigType, key: str, value: object, message: str
) -> None:
    """Check the actual bus bound to the panel."""
    presto_config["spi"][key] = value
    assert message in _config_errors(presto_config)


def test_presto_requires_mosi(presto_config: ConfigType) -> None:
    """A receive-only bus cannot initialise the panel."""
    presto_config["spi"] = {"interface": "software", "clk_pin": 26, "miso_pin": 23}
    assert "PIMORONI_PRESTO requires mosi_pin on GPIO27" in _config_errors(
        presto_config
    )


@pytest.mark.parametrize("dither", ["NONE", "BAYER"])
def test_presto_dither(dither: str, set_core_config: SetCoreConfigCallable) -> None:
    """Accept both dithering modes without a palette setting."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "pimoroni_pico_plus_2w", KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    config = CONFIG_SCHEMA({"model": "PIMORONI_PRESTO", "dither": dither})
    assert config["dither"] == dither
    assert "palette" not in config


@pytest.mark.parametrize("palette", ["FIXED", "LVGL"])
def test_presto_rejects_palette(
    palette: str, set_core_config: SetCoreConfigCallable
) -> None:
    """The indexed colour table is fixed and cannot be selected in YAML."""
    set_core_config(
        PlatformFramework.RP2_ARDUINO,
        platform_data={KEY_BOARD: "pimoroni_pico_plus_2w", KEY_VARIANT: VARIANT_RP2350},
    )
    from esphome.components.mipi_rgb.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="extra keys not allowed"):
        CONFIG_SCHEMA({"model": "PIMORONI_PRESTO", "palette": palette})
