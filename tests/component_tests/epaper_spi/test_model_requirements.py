"""Tests for the SSD1677 border_waveform option and EpaperModel.check_requirements()."""

from collections.abc import Callable, Generator
from pathlib import Path
import re
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.epaper_spi.display import CONFIG_SCHEMA, MODELS
from esphome.components.epaper_spi.models import EpaperModel
from esphome.components.epaper_spi.models.ssd1677 import CONF_BORDER_WAVEFORM
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32S3,
)
import esphome.components.pca9554  # noqa: F401  # registers its pin schema, for the expander busy pin test
from esphome.const import PlatformFramework
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _ssd1677_config(**overrides: Any) -> ConfigType:
    config: ConfigType = {
        "id": "test_display",
        "model": "ssd1677",
        "dc_pin": 21,
        "busy_pin": 22,
        "reset_pin": 23,
        "cs_pin": 5,
        "dimensions": {"width": 200, "height": 200},
    }
    config.update(overrides)
    return config


def _uc8179_gray4_config(**overrides: Any) -> ConfigType:
    config: ConfigType = {
        "id": "test_display",
        "model": "waveshare-7.5in-v2-gray4",
        "cs_pin": 5,
        "dc_pin": 21,
    }
    config.update(overrides)
    return config


def _setup_esp32(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
    variant: str = VARIANT_ESP32,
    board: str = "esp32dev",
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: board, KEY_VARIANT: variant},
    )
    set_component_config("spi", {"id": "spi_bus", "clk_pin": 18, "mosi_pin": 19})


@pytest.fixture
def temp_model() -> Generator[Callable[..., EpaperModel]]:
    """Register a throwaway EpaperModel for a test and remove it from the shared registry after."""
    created: list[EpaperModel] = []

    def _make(name: str, **defaults: Any) -> EpaperModel:
        model = EpaperModel(name, class_name="EPaperMono", **defaults)
        created.append(model)
        return model

    yield _make
    for model in created:
        MODELS.pop(model.name, None)


# --- border_waveform ---------------------------------------------------------


def test_border_waveform_default_mono(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """ssd1677 defaults border_waveform to 0x01."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(_ssd1677_config())

    assert result[CONF_BORDER_WAVEFORM] == 0x01


def test_border_waveform_default_gray4(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The 4-level grayscale variant defaults border_waveform to 0x00, independently of mono."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    result = CONFIG_SCHEMA(
        {"id": "test_display", "model": "seeed-reterminal-sticky-gray4"}
    )

    assert result[CONF_BORDER_WAVEFORM] == 0x00


def test_border_waveform_override(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """An explicit border_waveform overrides the model default."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(_ssd1677_config(border_waveform=0x1A))

    assert result[CONF_BORDER_WAVEFORM] == 0x1A


def test_border_waveform_accepts_hex_string(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """border_waveform accepts a hex string like the YAML author would write."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(_ssd1677_config(border_waveform="0x1A"))

    assert result[CONF_BORDER_WAVEFORM] == 0x1A


def test_border_waveform_out_of_range(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """border_waveform rejects values that don't fit in a byte."""
    _setup_esp32(set_core_config, set_component_config)

    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA(_ssd1677_config(border_waveform=0x100))


def test_border_waveform_in_generated_init_sequence(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The configured border_waveform byte reaches the generated init sequence.

    Command 0x3C (60) is followed by a length of 1 and the waveform byte.
    """
    main_cpp = generate_main(component_config_path("ssd1677_border_waveform_test.yaml"))

    assert re.search(r"60,\s*1,\s*0x1A,", main_cpp)


# --- full_update_every / supports_partial_update ------------------------------


@pytest.mark.parametrize("model", ["seeed-reterminal-sticky-gray4"])
def test_full_update_every_rejected_for_gray4(
    model: str,
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The gray4 driver's partial updates are black and white and flatten the whole
    panel, so full_update_every > 1 is refused unless that is explicitly accepted."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    with pytest.raises(cv.Invalid, match="monochrome_partial_updates: true"):
        CONFIG_SCHEMA(
            {
                "id": "test_display",
                "model": model,
                "full_update_every": 5,
            }
        )


@pytest.mark.parametrize("model", ["seeed-reterminal-sticky-gray4"])
def test_full_update_every_accepted_for_gray4_with_monochrome_partials(
    model: str,
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """With the trade-off accepted, the gray4 driver takes full_update_every > 1."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    result = CONFIG_SCHEMA(
        {
            "id": "test_display",
            "model": model,
            "full_update_every": 5,
            "monochrome_partial_updates": True,
        }
    )

    assert result["full_update_every"] == 5


def test_monochrome_partial_updates_not_offered_for_mono_sticky(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The option only exists where partial updates lose something."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    with pytest.raises(cv.Invalid, match="monochrome_partial_updates"):
        CONFIG_SCHEMA(
            {
                "id": "test_display",
                "model": "seeed-reterminal-sticky",
                "monochrome_partial_updates": True,
            }
        )


def test_full_update_every_default_accepted_for_gray4(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """Leaving full_update_every at its default of 1 is fine for the gray4 driver."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    result = CONFIG_SCHEMA(
        {"id": "test_display", "model": "seeed-reterminal-sticky-gray4"}
    )

    assert result["full_update_every"] == 1


def test_full_update_every_accepted_for_mono_sticky(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The mono sibling model supports partial update, unaffected by the gray4 restriction."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    result = CONFIG_SCHEMA(
        {
            "id": "test_display",
            "model": "seeed-reterminal-sticky",
            "full_update_every": 5,
        }
    )

    assert result["full_update_every"] == 5


# --- UC8179 gray4 (waveshare-7.5in-v2-gray4) ---------------------------------


@pytest.mark.parametrize(
    "model", ["waveshare-7.5in-v2-gray4", "waveshare-7.5in-v2-gray4-lut"]
)
def test_uc8179_gray4_full_update_every_rejected(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
    model: str,
) -> None:
    """The UC8179 grayscale waveform has no partial form, so full_update_every > 1 is refused."""
    _setup_esp32(set_core_config, set_component_config)

    with pytest.raises(cv.Invalid, match="does not support partial update"):
        CONFIG_SCHEMA(_uc8179_gray4_config(model=model, full_update_every=5))


def test_uc8179_gray4_full_update_every_default(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """Leaving full_update_every at its default of 1 is fine for the UC8179 gray4 model."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(_uc8179_gray4_config())

    assert result["full_update_every"] == 1


@pytest.mark.parametrize("width", [804, 801])
def test_uc8179_gray4_width_not_multiple_of_8_rejected(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
    width: int,
) -> None:
    """Each plane byte is built from two whole buffer bytes, so the width must be a multiple of 8."""
    _setup_esp32(set_core_config, set_component_config)

    with pytest.raises(cv.Invalid, match="multiple of 8"):
        CONFIG_SCHEMA(_uc8179_gray4_config(dimensions={"width": width, "height": 480}))


def test_uc8179_gray4_width_multiple_of_8_accepted(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """A width that is a multiple of 8 validates for the UC8179 gray4 model."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(
        _uc8179_gray4_config(dimensions={"width": 808, "height": 480})
    )

    assert result["dimensions"]["width"] == 808


def test_uc8179_gray4_uses_gray4_driver(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """waveshare-7.5in-v2-gray4 generates the EPaperUC8179Gray4 driver."""
    main_cpp = generate_main(component_config_path("uc8179_gray4_test.yaml"))

    assert "epaper_spi::EPaperUC8179Gray4" in main_cpp
    assert "epaper_spi::EPaperUC8179(" not in main_cpp


@pytest.mark.parametrize(
    ("model", "from_registers"),
    [
        ("waveshare-7.5in-v2-gray4", False),
        ("waveshare-7.5in-v2-gray4-lut", True),
        ("seeed-reterminal-e1001-gray4", True),
    ],
)
def test_uc8179_gray4_waveform_source(model: str, from_registers: bool) -> None:
    """The last panel setting selects the waveform from registers only for the table models."""
    sequence = EpaperModel.models[model.upper()].get_init_sequence({})
    panel_setting = [data for command, *data in sequence if command == 0x00][-1]
    assert bool(panel_setting[0] & 0x20) is from_registers


def test_uc8179_gray4_lut_tables_balanced() -> None:
    """Every waveform table has the same length and drives black and white for equal times."""
    model = EpaperModel.models["WAVESHARE-7.5IN-V2-GRAY4-LUT"]
    luts = {
        command: data
        for command, *data in model.get_init_sequence({})
        if 0x20 <= command <= 0x25
    }
    assert len(luts) == 6

    durations = set()
    for command, data in luts.items():
        assert len(data) == 42
        frames = {0b00: 0, 0b01: 0, 0b10: 0}
        for start in range(0, len(data), 6):
            select, *phases, repeat = data[start : start + 6]
            for phase, count in enumerate(phases):
                frames[(select >> (6 - 2 * phase)) & 0b11] += count * repeat
        assert frames[0b01] == frames[0b10], f"table 0x{command:02X}"
        durations.add(sum(frames.values()))
    assert len(durations) == 1


def test_e1001_gray4_matches_mono_board(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The E1001 gray4 model needs no pins and uses the same ones as the mono model."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )

    mono, gray = (
        CONFIG_SCHEMA({"id": "test_display", "model": model})
        for model in ("seeed-reterminal-e1001", "seeed-reterminal-e1001-gray4")
    )

    for pin in ("cs_pin", "dc_pin", "reset_pin", "busy_pin"):
        assert gray[pin]["number"] == mono[pin]["number"]
        assert gray[pin]["inverted"] == mono[pin]["inverted"]
    model = EpaperModel.models["SEEED-RETERMINAL-E1001-GRAY4"]
    assert model.class_name == "EPaperUC8179Gray4"


# --- check_requirements -------------------------------------------------------


def test_requirement_missing_raises(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """seeed-reterminal-sticky requires psram; without it, config validation fails."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {}

    with pytest.raises(cv.Invalid, match="requires component 'psram'"):
        CONFIG_SCHEMA({"id": "test_display", "model": "seeed-reterminal-sticky"})


def test_requirement_satisfied_does_not_raise(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """With psram present at the top level, seeed-reterminal-sticky validates."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    result = CONFIG_SCHEMA({"id": "test_display", "model": "seeed-reterminal-sticky"})

    assert result["model"] == "SEEED-RETERMINAL-STICKY"


def test_requirement_check_skipped_without_raw_config(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """With no raw_config (e.g. a schema invoked directly, as in these tests), the
    requirement check is a no-op rather than a false failure."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    assert CORE.raw_config is None

    # Should not raise even though "psram" is required and nothing was configured.
    CONFIG_SCHEMA({"id": "test_display", "model": "seeed-reterminal-sticky"})


def test_requirement_missing_multiple_pluralised(
    temp_model: Callable[..., EpaperModel],
) -> None:
    """The error message pluralises "component(s)" and lists every missing one."""
    model = temp_model("test-multi-requirement", requires={"aaa", "bbb"})
    CORE.raw_config = {}

    with pytest.raises(cv.Invalid, match="requires components 'aaa', 'bbb'"):
        model.check_requirements()


# --- width_multiple -----------------------------------------------------------


@pytest.mark.parametrize("width", [804, 801])
def test_gray4_width_not_multiple_of_8_rejected(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
    width: int,
) -> None:
    """The gray4 plane split reads two whole buffer bytes per plane byte, so width must be a multiple of 8."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )

    with pytest.raises(cv.Invalid, match="multiple of 8"):
        CONFIG_SCHEMA(
            {
                "id": "test_display",
                "model": "seeed-reterminal-sticky-gray4",
                "dimensions": {"width": width, "height": 480},
            }
        )


def test_gray4_width_multiple_of_8_accepted(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )

    result = CONFIG_SCHEMA(
        {
            "id": "test_display",
            "model": "seeed-reterminal-sticky-gray4",
            "dimensions": {"width": 808, "height": 480},
        }
    )

    assert result["dimensions"]["width"] == 808


def test_mono_ssd1677_accepts_any_width(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The width restriction applies only to the gray4 model."""
    _setup_esp32(set_core_config, set_component_config)

    result = CONFIG_SCHEMA(_ssd1677_config(dimensions={"width": 204, "height": 200}))

    assert result["dimensions"]["width"] == 204


# --- extend(class_name=...) --------------------------------------------------


def test_extend_keeps_the_class_name(temp_model: Callable[..., EpaperModel]) -> None:
    """A model extended from one with an explicit class_name drives the same class."""
    base = temp_model("class-name-base")
    extended = base.extend("class-name-extended")
    MODELS.pop(extended.name, None)

    assert extended.class_name == "EPaperMono"


def test_extend_can_change_the_class_name(
    temp_model: Callable[..., EpaperModel],
) -> None:
    """class_name passed to extend() overrides the one it is extended from."""
    base = temp_model("class-name-base")
    extended = base.extend("class-name-override", class_name="EPaperSSD1683")
    MODELS.pop(extended.name, None)

    assert extended.class_name == "EPaperSSD1683"
    assert base.class_name == "EPaperMono"


def test_subclass_class_name_is_inherited_by_extended_models() -> None:
    """A subclass names its driver once; every model made from it, directly or by extend(), uses it."""
    assert MODELS["SSD1681"].class_name == "EPaperSSD1681"
    assert MODELS["WAVESHARE-1.54IN-V2"].class_name == "EPaperSSD1681"
    assert MODELS["SSD1683"].class_name == "EPaperSSD1683"


def test_model_without_a_class_name_is_rejected() -> None:
    """The base class has no driver of its own."""
    with pytest.raises(ValueError, match="no class_name"):
        EpaperModel("no-class-name")
    assert "NO-CLASS-NAME" not in MODELS


def test_gray4_code_generation(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """seeed-reterminal-sticky-gray4 generates the driver that chooses between the two gray4 drivers, with both init
    sequences."""
    main_cpp = generate_main(component_config_path("ssd1677_gray4_test.yaml"))

    assert "epaper_spi::EPaperStickyGray4" in main_cpp
    assert "epaper_spi::EPaperMono" not in main_cpp
    assert "_v2_init_sequence" in main_cpp


def test_temperature_sensor_only_offered_with_ssd2677(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """Only the SSD2677 driver chooses its waveform from a temperature: the Sticky, which may have one, takes it."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    with pytest.raises(cv.Invalid, match="temperature_sensor"):
        CONFIG_SCHEMA(
            {
                "id": "test_display",
                "model": "seeed-ee04-mono-4.26",
                "temperature_sensor": "room",
            }
        )

    for model in ("seeed-reterminal-sticky", "seeed-reterminal-sticky-gray4"):
        result = CONFIG_SCHEMA(
            {"id": "test_display", "model": model, "temperature_sensor": "room"}
        )
        assert result["temperature_sensor"].id == "room"


@pytest.mark.parametrize(
    ("pins", "dimensions", "message"),
    [
        ({"reset_pin": 17}, {"width": 800, "height": 480}, "busy pin"),
        ({"busy_pin": 18}, {"width": 800, "height": 480}, "reset_pin"),
        (
            {"busy_pin": 18, "reset_pin": 17},
            {"width": 804, "height": 480},
            "multiple of 8",
        ),
        ({"busy_pin": 18, "reset_pin": 17}, {"width": 800, "height": 681}, "680 rows"),
    ],
)
def test_ssd2677_rejects_unusable_settings(
    pins: dict[str, int],
    dimensions: dict[str, int],
    message: str,
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The generic model has no pin defaults, and its stream fixes what can work."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    config = {
        "id": "test_display",
        "model": "ssd2677",
        "dc_pin": 16,
        "dimensions": dimensions,
        **pins,
    }

    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA(config)


def test_ssd2677_busy_pin_is_active_low(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The controller's busy signal is active low, so the pin is always inverted."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    config = {
        "id": "test_display",
        "model": "ssd2677",
        "dc_pin": 16,
        "busy_pin": 18,
        "reset_pin": 17,
        "dimensions": {"width": 800, "height": 480},
    }

    assert CONFIG_SCHEMA(config)["busy_pin"]["inverted"] is True


@pytest.mark.parametrize(
    "model", ["seeed-reterminal-sticky", "seeed-reterminal-sticky-gray4"]
)
def test_sticky_busy_pin_is_read_uninverted(
    model: str,
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The Sticky's version is read from the busy line's level, so the pin starts uninverted whatever is given."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}
    config = {
        "id": "test_display",
        "model": model,
        "busy_pin": {"number": 18, "inverted": True},
    }

    assert CONFIG_SCHEMA(config)["busy_pin"]["inverted"] is False


def test_sticky_v2_init_sequence_id_is_unique(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A configured ID with the generated array's name doesn't collide with it."""
    main_cpp = generate_main(component_config_path("sticky_id_collision.yaml"))

    assert "epaper_display_v2_init_sequence_" in main_cpp


def test_sticky_rejects_init_sequence(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """One sequence can't serve both panel versions."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    CORE.raw_config = {"psram": {}}

    with pytest.raises(cv.Invalid, match="takes no init_sequence"):
        CONFIG_SCHEMA(
            {
                "id": "test_display",
                "model": "seeed-reterminal-sticky",
                "init_sequence": [[0x00, 0x01]],
            }
        )


def test_sticky_rejects_expander_busy_pin(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The busy pin is inverted at setup for version 2, which only the chip's own pins allow."""
    _setup_esp32(
        set_core_config, set_component_config, VARIANT_ESP32S3, "esp32-s3-devkitc-1"
    )
    model = MODELS["SEEED-RETERMINAL-STICKY"]
    config = {
        "full_update_every": 1,
        "busy_pin": {"pca9554": "hub", "number": 0, "inverted": False},
    }

    with pytest.raises(cv.Invalid, match="busy pin on the ESP32 itself"):
        model.validate_config(config)


def test_sticky_only_on_esp32_s3(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The reTerminal Sticky is an ESP32-S3: its models name that variant, and refuse any other."""
    _setup_esp32(set_core_config, set_component_config)
    CORE.raw_config = {"psram": {}}

    for model in ("seeed-reterminal-sticky", "seeed-reterminal-sticky-gray4"):
        with pytest.raises(cv.Invalid, match="only on the ESP32-S3"):
            CONFIG_SCHEMA({"id": "test_display", "model": model})
