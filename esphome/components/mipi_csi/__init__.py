import difflib
import json
import logging
from pathlib import Path

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import camera, esp32, i2c, logger, network
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
    CONF_JPEG_QUALITY,
    CONF_PIXEL_FORMAT,
)
from esphome.components.display import DOMAIN as DISPLAY_DOMAIN
from esphome.components.esp32 import (
    add_extra_build_file,
    add_idf_component,
    add_idf_sdkconfig_option,
)
from esphome.components.esp32.const import VARIANT_ESP32P4
from esphome.components.esp_ldo import DOMAIN as ESP_LDO_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUILD_PATH,
    CONF_CHANNEL,
    CONF_FREQUENCY,
    CONF_I2C_ID,
    CONF_ID,
    CONF_PIN,
    CONF_RESET_PIN,
    CONF_RESOLUTION,
    CONF_SENSOR,
    Framework,
)
from esphome.core import CORE
from esphome.core.entity_helpers import setup_entity
from esphome.final_validate import platform_entries
from esphome.types import ConfigType

from .const import (
    CONF_EXTERNAL_CLOCK,
    CONF_HORIZONTAL_FLIP,
    CONF_IPA_CONFIGURATION_FILE,
    CONF_ON_IMAGE,
    CONF_ON_STREAM_START,
    CONF_ON_STREAM_STOP,
    CONF_POWER_PIN,
    CONF_SCCB_FREQUENCY,
    CONF_SENSOR_DRIVER,
    CONF_VERTICAL_FLIP,
)
from .sensors import SENSOR_FORMATS, SENSORS, format_resolution, sensor_formats

DOMAIN = "mipi_csi"
CODEOWNERS = ["@Horstexplorer"]

DEPENDENCIES = ["esp32", "i2c", "psram"]
AUTO_LOAD = ["camera"]

mipi_csi_ns = cg.esphome_ns.namespace("mipi_csi")
MipiCsiCamera = mipi_csi_ns.class_("MipiCsiCamera", cg.Component, cg.EntityBase)
CameraImageData = mipi_csi_ns.struct("CameraImageData")

_LOGGER = logging.getLogger(__name__)

# esp_video powers the MIPI D-PHY from this LDO channel unless another component already does.
CSI_LDO_CHANNEL = 3


def _fourcc(code: str) -> int:
    return int.from_bytes(code.encode(), "little")


# V4L2 fourcc, JPEG encoder input, chroma subsampling, bytes per pixel, matching sensor output
PIXEL_FORMATS = {
    "RGB565": (_fourcc("RGBP"), "RGB565", "YUV422", 2, "RGB565"),
    "RGB888": (_fourcc("RGB3"), "RGB888", "YUV444", 3, "RGB888"),
    "YUV422": (_fourcc("UYVY"), "YUV422", "YUV422", 2, "YUV422"),
    "GRAYSCALE": (_fourcc("GREY"), "GRAY", "GRAY", 1, "GRAYSCALE"),
}
# The prebuilt esp_ipa library logs at DEBUG on every frame, past ESPHome's IDF log level
IPA_LOG_TAGS = (
    "esp_ipa_ian",
    "esp_ipa_agc",
    "esp_ipa_acc",
    "esp_ipa_adn",
    "esp_ipa_atc",
)

FLIP_FLAGS = {CONF_HORIZONTAL_FLIP: 0, CONF_VERTICAL_FLIP: 2}


def validate_sensor(value: str) -> str:
    """A built-in sensor, or one whose driver comes from another IDF component."""
    return cv.string_strict(value).strip().upper()


def _resolve_sensor(config: ConfigType) -> ConfigType:
    """Resolve an explicitly selected built-in driver; preserve external names."""
    value = config[CONF_SENSOR]
    if (driver := config.get(CONF_SENSOR_DRIVER)) is not None:
        definition = SENSORS.get(driver)
        if definition is None or (value != driver and value not in definition.aliases):
            raise cv.Invalid(
                f"Sensor '{value}' is not a registered alias of driver '{driver}'",
                path=[CONF_SENSOR_DRIVER],
            )
        config[CONF_SENSOR] = driver
        return config

    if value not in SENSORS:
        # Warn only: existing external driver configurations must remain valid.
        for name, definition in SENSORS.items():
            if value in definition.aliases:
                _LOGGER.warning(
                    "Sensor '%s' is not built into esp_cam_sensor under this name. Set "
                    "'sensor_driver: %s' to use the built-in driver, or provide its driver from "
                    "another IDF component (for example under esp32: framework: components:).",
                    value,
                    name,
                )
                return config
        close = difflib.get_close_matches(value, SENSOR_FORMATS, n=1, cutoff=0.8)
        _LOGGER.warning(
            "Sensor '%s' is not built into esp_cam_sensor%s. Its driver must come from another "
            "IDF component (for example under esp32: framework: components:).",
            value,
            f" (did you mean '{close[0]}'?)" if close else "",
        )
    return config


def _validate_resolution(config: ConfigType) -> ConfigType:
    if (resolution := config.get(CONF_RESOLUTION)) is None:
        return config
    sensor = config[CONF_SENSOR]
    if sensor in SENSOR_FORMATS and not sensor_formats(sensor, resolution):
        supported = sorted({format_resolution(fmt) for fmt in SENSOR_FORMATS[sensor]})
        raise cv.Invalid(
            f"{sensor} cannot capture {resolution[0]}x{resolution[1]}. Supported "
            f"resolutions are: {', '.join(f'{w}x{h}' for w, h in supported)}",
            path=[CONF_RESOLUTION],
        )
    return config


def _ipa_build_file(sensor: str) -> str:
    """Where the IPA JSON is staged, relative to the build directory."""
    return f"mipi_csi/{sensor.lower()}_ipa.json"


def _ipa_build_path(sensor: str) -> Path:
    """Absolute path of the staged IPA JSON, as CMake runs in another directory."""
    return CORE.relative_build_path(_ipa_build_file(sensor)).resolve()


def _validate_ipa_configuration(config: ConfigType) -> ConfigType:
    if (source := config.get(CONF_IPA_CONFIGURATION_FILE)) is None:
        return config
    sensor = config[CONF_SENSOR]
    definition = SENSORS.get(sensor)
    if definition is None or (ipa := definition.ipa) is None:
        raise cv.Invalid(
            f"Custom IPA configuration is not registered for sensor '{sensor}'",
            path=[CONF_IPA_CONFIGURATION_FILE],
        )
    preset = ipa.preset_path(source)
    try:
        path = preset or cv.file_(source)
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, cv.Invalid) as err:
        raise cv.Invalid(
            f"Cannot read IPA configuration: {err}",
            path=[CONF_IPA_CONFIGURATION_FILE],
        ) from err
    if (
        not isinstance(data, dict)
        or data.get("version") != 1
        or not isinstance(data.get(ipa.json_key), dict)
    ):
        raise cv.Invalid(
            f"Expected a version 1 IPA JSON with a {ipa.json_key} configuration object",
            path=[CONF_IPA_CONFIGURATION_FILE],
        )
    # esp_ipa joins its JSON paths with spaces into one argument of its generator,
    # so a path with whitespace breaks the build for presets and local files alike.
    staged = _ipa_build_path(sensor)
    if any(char.isspace() for char in str(staged)):
        raise cv.Invalid(
            f"The build directory '{staged.parent.parent}' contains whitespace, which "
            "the IPA configuration generator cannot handle. Move the configuration "
            f"to a directory without spaces or set '{CONF_BUILD_PATH}:' under "
            "'esphome:' to one",
            path=[CONF_IPA_CONFIGURATION_FILE],
        )
    # A preset keeps its name: its install path would make the config hash differ between machines
    if preset is None:
        config[CONF_IPA_CONFIGURATION_FILE] = path
    return config


def _request_high_performance_networking(config: ConfigType) -> ConfigType:
    """Streams send whole frames; the default lwIP buffers cap them at about a third of the frame rate."""
    network.require_high_performance_networking()
    return config


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(MipiCsiCamera),
            cv.Required(CONF_SENSOR): validate_sensor,
            cv.Optional(CONF_SENSOR_DRIVER): cv.one_of(*SENSORS, upper=True),
            cv.Optional(CONF_RESOLUTION): cv.dimensions,
            cv.Optional(CONF_IPA_CONFIGURATION_FILE): cv.string_strict,
            cv.Optional(CONF_PIXEL_FORMAT, default="RGB565"): cv.one_of(
                *PIXEL_FORMATS, upper=True
            ),
            cv.Optional(CONF_JPEG_QUALITY, default=40): cv.int_range(min=10, max=100),
            cv.Optional(CONF_FRAMERATE, default="10 fps"): camera.whole_framerate,
            cv.Optional(CONF_IDLE_FRAMERATE, default="0.1 fps"): camera.idle_framerate,
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=2): cv.int_range(min=1, max=3),
            cv.Optional(CONF_HORIZONTAL_FLIP): cv.boolean,
            cv.Optional(CONF_VERTICAL_FLIP): cv.boolean,
            cv.GenerateID(CONF_I2C_ID): cv.use_id(i2c.InternalI2CBus),
            cv.Required(CONF_SCCB_FREQUENCY): cv.All(
                cv.frequency, cv.Range(min=10000, max=1000000)
            ),
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_POWER_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_EXTERNAL_CLOCK): cv.Schema(
                {
                    cv.Required(CONF_PIN): pins.internal_gpio_output_pin_number,
                    cv.Optional(CONF_FREQUENCY, default="24MHz"): cv.All(
                        cv.frequency, cv.Range(min=6e6, max=40e6)
                    ),
                }
            ),
            cv.Optional(CONF_ON_STREAM_START): automation.validate_automation({}),
            cv.Optional(CONF_ON_STREAM_STOP): automation.validate_automation({}),
            cv.Optional(CONF_ON_IMAGE): automation.validate_automation({}),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _resolve_sensor,
    _validate_resolution,
    _validate_ipa_configuration,
    _request_high_performance_networking,
    cv.only_with_framework(Framework.ESP_IDF),
    esp32.only_on_variant(supported=[VARIANT_ESP32P4]),
)


def _final_validate(config: ConfigType) -> None:
    """With a MIPI-DSI display, require the firmware to run from PSRAM.

    From flash, mipi_dsi makes the DSI interrupt cache safe, and the shared DW-GDMA driver then
    starts the camera only with a cache-safe CSI interrupt, which hangs the chip on an OTA update.

    Revisit once ESP-IDF has the DW-GDMA fix (after 6.1.1) and esp_video has #106: the CSI option
    can then go back on when DSI is cache safe, and the PSRAM requirement can be dropped.
    https://github.com/espressif/esp-idf/commit/d04febe477f099d527e2a24feb8707bd7bafc181
    https://github.com/espressif/esp-video-components/pull/106
    """
    if not platform_entries(domain=DISPLAY_DOMAIN, platform="mipi_dsi"):
        return
    if not esp32.execute_from_psram():
        raise cv.Invalid(
            "A MIPI-CSI camera with a MIPI-DSI display requires the firmware to run from PSRAM. "
            "Set 'execute_from_psram: true' under 'esp32: framework: advanced:'"
        )
    if esp32.user_sdkconfig_bool("CONFIG_LCD_DSI_ISR_CACHE_SAFE"):
        raise cv.Invalid(
            "A MIPI-CSI camera with a MIPI-DSI display requires "
            "'CONFIG_LCD_DSI_ISR_CACHE_SAFE' to be disabled. "
            "Remove it from 'esp32: framework: sdkconfig_options:'"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_STREAM_START,
        "add_on_stream_callback",
        forwarder=automation.TriggerOnTrueForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_STREAM_STOP,
        "add_on_stream_callback",
        forwarder=automation.TriggerOnFalseForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_IMAGE, "add_on_image_callback", [(CameraImageData, "image")]
    ),
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    fourcc, jpeg_input, sub_sample, bytes_per_pixel, sensor_format = PIXEL_FORMATS[
        config[CONF_PIXEL_FORMAT]
    ]
    var = cg.new_Pvariable(
        config[CONF_ID],
        config[CONF_SENSOR],
        await cg.get_variable(config[CONF_I2C_ID]),
        int(config[CONF_SCCB_FREQUENCY]),
        cg.RawExpression(f"{fourcc:#010x}"),
        bytes_per_pixel,
        cg.RawExpression(f"JPEG_ENCODE_IN_FORMAT_{jpeg_input}"),
        cg.RawExpression(f"JPEG_DOWN_SAMPLING_{sub_sample}"),
        config[CONF_JPEG_QUALITY],
        config[CONF_FRAME_BUFFER_COUNT],
        config[CONF_FRAMERATE],
        camera.idle_update_interval(config[CONF_IDLE_FRAMERATE]),
        cg.RawExpression(f"ESP_CAM_SENSOR_PIXFORMAT_{sensor_format}"),
    )
    # On a UART logger esp_ipa's per-frame logs starve the main loop
    for tag in IPA_LOG_TAGS:
        await logger.request_tag_log_level(tag, "WARN")
    await setup_entity(var, config, "camera")
    await cg.register_component(var, config)

    if (resolution := config.get(CONF_RESOLUTION)) is not None:
        cg.add(var.set_resolution(*resolution))
    # Bit n marks the flip as configured, bit n + 1 holds its value.
    if flip_flags := sum(
        (1 | config[key] << 1) << shift
        for key, shift in FLIP_FLAGS.items()
        if key in config
    ):
        cg.add(var.set_flip_flags(flip_flags))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
    await cg.add_pin(var.set_power_pin, config.get(CONF_POWER_PIN))

    if (external_clock := config.get(CONF_EXTERNAL_CLOCK)) is not None:
        cg.add(
            var.set_external_clock(
                external_clock[CONF_PIN], int(external_clock[CONF_FREQUENCY])
            )
        )
        add_idf_sdkconfig_option("CONFIG_CAMERA_XCLK_USE_ESP_CLOCK_ROUTER", True)

    # An esp_ldo entry for the CSI channel already powers the D-PHY; claiming it again fails.
    if any(
        ldo[CONF_CHANNEL] == CSI_LDO_CHANNEL
        for ldo in CORE.config.get(ESP_LDO_DOMAIN, [])
    ):
        cg.add_define("USE_MIPI_CSI_EXTERNAL_LDO")

    if CONF_ON_IMAGE in config:
        cg.add_define("USE_MIPI_CSI_IMAGE_CALLBACK")
    if CONF_ON_STREAM_START in config or CONF_ON_STREAM_STOP in config:
        cg.add_define("USE_MIPI_CSI_STREAM_CALLBACK")
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    _add_idf_config(config)


def _add_idf_config(config: ConfigType) -> None:
    add_idf_component(name="espressif/esp_video", ref="2.6.0")
    add_idf_component(name="espressif/esp_cam_sensor", ref="2.7.0")
    add_idf_component(name="espressif/esp_ipa", ref="2.5.0")

    sensor = config[CONF_SENSOR]
    # A sensor whose driver comes from another IDF component brings its own Kconfig.
    if sensor in SENSOR_FORMATS:
        add_idf_sdkconfig_option(f"CONFIG_CAMERA_{sensor}", True)
        for fmt in sensor_formats(sensor, config.get(CONF_RESOLUTION)):
            add_idf_sdkconfig_option(f"CONFIG_CAMERA_{sensor}_MIPI_{fmt}", True)

    if (source := config.get(CONF_IPA_CONFIGURATION_FILE)) is not None:
        ipa = SENSORS[sensor].ipa
        assert ipa is not None  # Verified by the configuration validator.
        add_extra_build_file(_ipa_build_file(sensor), ipa.preset_path(source) or source)
        prefix = ipa.kconfig_prefix
        add_idf_sdkconfig_option(f"{prefix}_DEFAULT_IPA_JSON_CONFIGURATION_FILE", False)
        add_idf_sdkconfig_option(
            f"{prefix}_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE", True
        )
        add_idf_sdkconfig_option(
            f"{prefix}_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH",
            _ipa_build_path(sensor).as_posix(),
        )

    for option, value in {
        "CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE": True,
        "CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE": False,  # on by default
        # Debayers RAW sensors; the controller runs auto exposure and white balance
        "CONFIG_ESP_VIDEO_ENABLE_ISP_VIDEO_DEVICE": True,
        "CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER": True,
        # Without its spare buffer the driver writes the next frame over the one being encoded
        "CONFIG_ESP_VIDEO_DISABLE_MIPI_CSI_DRIVER_BACKUP_BUFFER": False,
        "CONFIG_VFS_SUPPORT_IO": True,  # /dev/videoN
    }.items():
        add_idf_sdkconfig_option(option, value)
