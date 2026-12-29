from collections.abc import Callable
import logging
from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    BYTE_ORDER_BIG,
    BYTE_ORDER_LITTLE,
    CONF_FRAME_BUFFER_COUNT,
    CONF_IDLE_FRAMERATE,
    CONF_JPEG_QUALITY,
    CONF_PIXEL_FORMAT,
    CONF_WINDOW,
)
from esphome.components.esp32 import (
    VARIANT_ESP32S3,
    add_idf_component,
    add_idf_sdkconfig_option,
    only_on_variant,
)
from esphome.components.psram import DOMAIN as psram_domain
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_BRIGHTNESS,
    CONF_CONTRAST,
    CONF_DATA_PINS,
    CONF_FREQUENCY,
    CONF_HEIGHT,
    CONF_I2C,
    CONF_I2C_ID,
    CONF_ID,
    CONF_MODE,
    CONF_OFFSET_X,
    CONF_OFFSET_Y,
    CONF_PIN,
    CONF_RESET_PIN,
    CONF_RESOLUTION,
    CONF_SCL,
    CONF_SDA,
    CONF_TIMEOUT,
    CONF_TRIGGER_ID,
    CONF_VSYNC_PIN,
    CONF_WIDTH,
    ENTITY_CATEGORY_CONFIG,
)
from esphome.core import CORE, ID, TimePeriod
from esphome.core.entity_helpers import setup_entity
from esphome.cpp_generator import MockObj, MockObjClass, UnaryOpExpression
import esphome.final_validate as fv
from esphome.types import ConfigType, SafeExpType, TemplateArgsType

_LOGGER = logging.getLogger(__name__)

AUTO_LOAD = ["camera", "watchdog"]
DEPENDENCIES = ["esp32"]
DOMAIN = "esp32_camera"

esp32_camera_ns = cg.esphome_ns.namespace("esp32_camera")
ESP32Camera = esp32_camera_ns.class_("ESP32Camera", cg.Component, cg.EntityBase)
ESP32CameraImageData = esp32_camera_ns.struct("CameraImageData")
# The start states of the switch, number and select entities, applied at the start of setup()
INITIAL_STATE_PUBLISHER = cg.HubFunction(
    "initial_state",
    cg.void,
    [],
    define="USE_ESP32_CAMERA_INITIAL_STATE",
    direct=esp32_camera_ns.publish_initial_states,
)


def set_initial_state(
    hub: MockObj,
    var: MockObj,
    state: SafeExpType,
    helper: MockObj = esp32_camera_ns.publish_initial_state,
) -> None:
    """Give ``var`` its start state through ``helper``, which keeps a state an on_boot action already set."""
    INITIAL_STATE_PUBLISHER.add(hub, helper(automation.parent_ref(var), state))


def one_platform_per_camera(domain: str) -> Callable[[ConfigType], ConfigType]:
    """Refuse a second ``domain`` platform block for the same camera, which would set up its entities twice."""
    return fv.unique_platform_key(
        domain=domain,
        platform=DOMAIN,
        keys=(CONF_ESP32_CAMERA_ID,),
        message=f"Only one {DOMAIN} {domain} platform is allowed per camera, merge the blocks for '{{{CONF_ESP32_CAMERA_ID}}}'",
    )


def apply_setting(setter: str, value: SafeExpType) -> str:
    """The ``apply=`` call that runs ``ESP32Camera::<setter>(value)`` and sends the settings to the sensor."""
    member = UnaryOpExpression("&", ESP32Camera.static_(setter))
    return str(MockObj("apply_setting")(member, value))


# Triggers
ESP32CameraImageTrigger = esp32_camera_ns.class_(
    "ESP32CameraImageTrigger", automation.Trigger.template()
)
ESP32CameraStreamStartTrigger = esp32_camera_ns.class_(
    "ESP32CameraStreamStartTrigger",
    automation.Trigger.template(),
)
ESP32CameraStreamStopTrigger = esp32_camera_ns.class_(
    "ESP32CameraStreamStopTrigger",
    automation.Trigger.template(),
)
ESP32CameraFrameSize = esp32_camera_ns.enum("ESP32CameraFrameSize")
# In the order of the driver's framesize_t, which the resolution select's option index is
FRAME_SIZES = {
    "96X96": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_96X96,
    "160X120": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_160X120,
    "QQVGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_160X120,
    "128X128": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_128X128,
    "176X144": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_176X144,
    "QCIF": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_176X144,
    "240X176": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_240X176,
    "HQVGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_240X176,
    "240X240": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_240X240,
    "320X240": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_320X240,
    "QVGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_320X240,
    "320X320": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_320X320,
    "400X296": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_400X296,
    "CIF": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_400X296,
    "480X320": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_480X320,
    "HVGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_480X320,
    "640X480": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_640X480,
    "VGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_640X480,
    "800X600": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_800X600,
    "SVGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_800X600,
    "1024X768": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1024X768,
    "XGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1024X768,
    "1280X720": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1280X720,
    "HD": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1280X720,
    "1280X1024": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1280X1024,
    "SXGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1280X1024,
    "1600X1200": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1600X1200,
    "UXGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1600X1200,
    "1920X1080": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1920X1080,
    "FHD": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1920X1080,
    "720X1280": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_720X1280,
    "PHD": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_720X1280,
    "864X1536": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_864X1536,
    "P3MP": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_864X1536,
    "2048X1536": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2048X1536,
    "QXGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2048X1536,
    "2560X1440": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1440,
    "QHD": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1440,
    "2560X1600": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1600,
    "WQXGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1600,
    "1080X1920": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1080X1920,
    "PFHD": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_1080X1920,
    "2560X1920": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1920,
    "QSXGA": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2560X1920,
    "2592X1944": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2592X1944,
    "5MP": ESP32CameraFrameSize.ESP32_CAMERA_SIZE_2592X1944,
}
ESP32CameraPixelFormat = esp32_camera_ns.enum("ESP32CameraPixelFormat")
PIXEL_FORMATS = ESP32CameraPixelFormat.options(
    "RGB565",
    "YUV422",
    "YUV420",
    "GRAYSCALE",
    "JPEG",
    "RGB888",
    "RAW",
    "RGB444",
    "RGB555",
    prefix="ESP32_PIXEL_FORMAT_",
)
ESP32GainControlMode = esp32_camera_ns.enum("ESP32GainControlMode")
ENUM_GAIN_CONTROL_MODE = {
    "MANUAL": ESP32GainControlMode.ESP32_GC_MODE_MANU,
    "AUTO": ESP32GainControlMode.ESP32_GC_MODE_AUTO,
}
ESP32AgcGainCeiling = esp32_camera_ns.enum("ESP32AgcGainCeiling")
ENUM_GAIN_CEILING = ESP32AgcGainCeiling.options(
    "2X", "4X", "8X", "16X", "32X", "64X", "128X", prefix="ESP32_GAINCEILING_"
)
ESP32WhiteBalanceMode = esp32_camera_ns.enum("ESP32WhiteBalanceMode")
ENUM_WB_MODE = ESP32WhiteBalanceMode.options(
    "AUTO", "SUNNY", "CLOUDY", "OFFICE", "HOME", prefix="ESP32_WB_MODE_"
)
ESP32SpecialEffect = esp32_camera_ns.enum("ESP32SpecialEffect")
ESP32SensorOption = esp32_camera_ns.enum("ESP32SensorOption")
ENUM_SPECIAL_EFFECT = ESP32SpecialEffect.options(
    "NONE",
    "NEGATIVE",
    "GRAYSCALE",
    "RED_TINT",
    "GREEN_TINT",
    "BLUE_TINT",
    "SEPIA",
    prefix="ESP32_SPECIAL_EFFECT_",
)

camera_fb_location_t = cg.global_ns.enum("camera_fb_location_t")
ENUM_JPEG_CHROMA = {
    "4:4:4": cg.global_ns.CHROMA_444,
    "4:2:2": cg.global_ns.CHROMA_422,
    "4:2:0": cg.global_ns.CHROMA_420,
}
# YAML 1.1 reads an unquoted 4:4:4 as the base-60 integer 4*3600 + 4*60 + 4
_UNQUOTED_JPEG_CHROMA = {14644: "4:4:4", 14522: "4:2:2", 14520: "4:2:0"}


def _require_quoted_chroma(value: Any) -> Any:
    if isinstance(value, int) and (key := _UNQUOTED_JPEG_CHROMA.get(value)):
        raise cv.Invalid(
            f'Put the value in quotes, for example "{key}": '
            f"YAML reads an unquoted {key} as the number {value}"
        )
    return value


validate_jpeg_chroma_subsampling = cv.All(
    _require_quoted_chroma, cv.enum(ENUM_JPEG_CHROMA)
)

ENUM_RGB565_BYTE_ORDER = {
    BYTE_ORDER_BIG: True,
    BYTE_ORDER_LITTLE: False,
}

ENUM_FORMAT_CONVERSION = {
    "YUV422_TO_RGB565": cg.global_ns.YUV422_TO_RGB565,
}
AF_DEFAULT_TIMEOUT_MS = 2000
AUTOFOCUS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MODE, default="AUTO"): cv.one_of("AUTO", "MANUAL", upper=True),
        cv.Optional(CONF_TIMEOUT, default=f"{AF_DEFAULT_TIMEOUT_MS}ms"): cv.All(
            cv.positive_time_period_milliseconds,
            # Bounds the waits for the firmware and for a focus; the task watchdog is raised for the call
            cv.Range(min=TimePeriod(milliseconds=100), max=TimePeriod(seconds=2)),
        ),
    }
)

ENUM_FB_LOCATION = {
    "PSRAM": cg.global_ns.CAMERA_FB_IN_PSRAM,
    "DRAM": cg.global_ns.CAMERA_FB_IN_DRAM,
}

# pin assignment
CONF_ESP32_CAMERA_ID = "esp32_camera_id"
CONF_HREF_PIN = "href_pin"
CONF_PIXEL_CLOCK_PIN = "pixel_clock_pin"
CONF_EXTERNAL_CLOCK = "external_clock"
CONF_I2C_PINS = "i2c_pins"
CONF_POWER_DOWN_PIN = "power_down_pin"
# image
CONF_VERTICAL_FLIP = "vertical_flip"
CONF_HORIZONTAL_MIRROR = "horizontal_mirror"
CONF_SATURATION = "saturation"
CONF_SPECIAL_EFFECT = "special_effect"
# exposure
CONF_AEC_MODE = "aec_mode"
CONF_AEC2 = "aec2"
CONF_AE_LEVEL = "ae_level"
CONF_AEC_VALUE = "aec_value"
# gains
CONF_AGC_MODE = "agc_mode"
CONF_AGC_VALUE = "agc_value"
CONF_AGC_GAIN_CEILING = "agc_gain_ceiling"
# white balance
CONF_WB_MODE = "wb_mode"
CONF_AWB = "awb"
CONF_AWB_GAIN = "awb_gain"
# image processing
CONF_SHARPNESS = "sharpness"
CONF_DENOISE = "denoise"
CONF_LENC = "lenc"
CONF_BPC = "bpc"
CONF_WPC = "wpc"
CONF_DCW = "dcw"
CONF_RAW_GAMMA = "raw_gamma"
# test pattern
CONF_TEST_PATTERN = "test_pattern"
# framerates
CONF_MAX_FRAMERATE = "max_framerate"
# frame buffer
CONF_FRAME_BUFFER_LOCATION = "frame_buffer_location"
CONF_JPEG_BUFFER_SIZE = "jpeg_buffer_size"

# single image capture
CONF_CAPTURE_DELAY = "capture_delay"
CONF_ON_CAPTURE_START = "on_capture_start"
CONF_ON_CAPTURE_END = "on_capture_end"

# JPEG conversion of non-JPEG pixel formats
CONF_JPEG_CHROMA_SUBSAMPLING = "jpeg_chroma_subsampling"
CONF_RGB565_BYTE_ORDER = "rgb565_byte_order"

# hardware format conversion (ESP32-S3)
CONF_FORMAT_CONVERSION = "format_conversion"

# autofocus (OV5640)
CONF_AUTOFOCUS = "autofocus"

# stream trigger
CONF_ON_STREAM_START = "on_stream_start"
CONF_ON_STREAM_STOP = "on_stream_stop"
CONF_ON_IMAGE = "on_image"

# Ranges of the settings, also used by the number platform
CAMERA_PARAM_RANGE = (-2, 2)
AEC_VALUE_RANGE = (0, 1200)
AGC_VALUE_RANGE = (0, 30)
JPEG_QUALITY_RANGE = (6, 63)

camera_range_param = cv.int_range(*CAMERA_PARAM_RANGE)

_WINDOW_VALIDATORS = {
    CONF_OFFSET_X: cv.int_range(min=0),
    CONF_OFFSET_Y: cv.int_range(min=0),
    CONF_WIDTH: cv.int_range(min=1),
    CONF_HEIGHT: cv.int_range(min=1),
}
WINDOW_SCHEMA = cv.Schema(
    {cv.Required(key): validator for key, validator in _WINDOW_VALIDATORS.items()}
)


def entities_schema(
    entity_schema: Callable[..., cv.Schema],
    entity_class: MockObjClass,
    icons: dict[str, str],
    **kwargs: Any,
) -> cv.Schema:
    """The schema of a switch, number or select platform: an optional entity per camera setting in ``icons``."""
    return cv.Schema(
        {
            cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
            **{
                cv.Optional(key): entity_schema(
                    entity_class,
                    entity_category=ENTITY_CATEGORY_CONFIG,
                    icon=icon,
                    **kwargs,
                )
                for key, icon in icons.items()
            },
        }
    )


async def get_camera(config: ConfigType) -> tuple[MockObj, ConfigType]:
    """The camera of a platform configuration, and the camera's configuration."""
    camera_id = config[CONF_ESP32_CAMERA_ID]
    return await cg.get_variable(camera_id), fv.get_declaring_config(
        camera_id, CORE.config
    )


def validate_fb_location_(value: Any) -> MockObj:
    value = cv.string_strict(value)
    validator = cv.enum(ENUM_FB_LOCATION, upper=True)
    if value.lower() == psram_domain:
        validator = cv.All(validator, cv.requires_component(psram_domain))
    return validator(value)


def validate_awb_wb_mode(config: ConfigType) -> ConfigType:
    # A preset white balance turns the automatic one off, so both cannot be requested
    if config.get(CONF_AWB) and config[CONF_WB_MODE] != "AUTO":
        raise cv.Invalid(
            f"'{CONF_AWB}: true' cannot be combined with a '{CONF_WB_MODE}' preset, "
            f"use '{CONF_WB_MODE}: AUTO' or turn '{CONF_AWB}' off",
            path=[CONF_AWB],
        )
    return config


def validate_jpeg_quality(config: ConfigType) -> ConfigType:
    quality = config.get(CONF_JPEG_QUALITY)
    pixel_format = config.get(CONF_PIXEL_FORMAT, "JPEG")

    if quality == 0:
        # Set default JPEG quality if not specified for backwards compatibility
        if pixel_format == "JPEG":
            config[CONF_JPEG_QUALITY] = 10
        # For pixel formats other than JPEG, the valid 0 means no conversion
    elif quality < 6 or quality > 63:
        raise cv.Invalid(f"jpeg_quality must be between 6 and 63, got {quality}")

    return config


def _converts_to_jpeg(config: ConfigType) -> bool:
    return config[CONF_PIXEL_FORMAT] != "JPEG" and config[CONF_JPEG_QUALITY] != 0


def validate_jpeg_conversion_options(config: ConfigType) -> ConfigType:
    converting = _converts_to_jpeg(config)
    for key in (CONF_JPEG_CHROMA_SUBSAMPLING, CONF_RGB565_BYTE_ORDER):
        if key in config and not converting:
            raise cv.Invalid(
                f"'{key}' only applies when a non-JPEG '{CONF_PIXEL_FORMAT}' is converted to JPEG, "
                f"which needs a '{CONF_JPEG_QUALITY}' other than 0",
                path=[key],
            )
    if (
        CONF_JPEG_CHROMA_SUBSAMPLING in config
        and config[CONF_PIXEL_FORMAT] == "GRAYSCALE"
    ):
        raise cv.Invalid(
            f"'{CONF_JPEG_CHROMA_SUBSAMPLING}' does nothing for the GRAYSCALE pixel format, "
            "which has no color to subsample",
            path=[CONF_JPEG_CHROMA_SUBSAMPLING],
        )
    # The encoder gets RGB565 frames from the sensor, or from the ESP32-S3 converting them
    encodes_rgb565 = (
        config[CONF_PIXEL_FORMAT] == "RGB565"
        or config.get(CONF_FORMAT_CONVERSION) == "YUV422_TO_RGB565"
    )
    if CONF_RGB565_BYTE_ORDER in config and not encodes_rgb565:
        raise cv.Invalid(
            f"'{CONF_RGB565_BYTE_ORDER}' only applies to RGB565 frames",
            path=[CONF_RGB565_BYTE_ORDER],
        )
    return config


def validate_jpeg_buffer_size(config: ConfigType) -> ConfigType:
    if CONF_JPEG_BUFFER_SIZE in config and config[CONF_PIXEL_FORMAT] != "JPEG":
        raise cv.Invalid(
            f"'{CONF_JPEG_BUFFER_SIZE}' only applies to the JPEG pixel format",
            path=[CONF_JPEG_BUFFER_SIZE],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(ESP32Camera),
            # pin assignment
            cv.Required(CONF_DATA_PINS): cv.All(
                [pins.internal_gpio_input_pin_number], cv.Length(min=8, max=8)
            ),
            cv.Required(CONF_VSYNC_PIN): pins.internal_gpio_input_pin_number,
            cv.Required(CONF_HREF_PIN): pins.internal_gpio_input_pin_number,
            cv.Required(CONF_PIXEL_CLOCK_PIN): pins.internal_gpio_input_pin_number,
            cv.Required(CONF_EXTERNAL_CLOCK): cv.Schema(
                {
                    cv.Required(CONF_PIN): pins.internal_gpio_input_pin_number,
                    cv.Optional(CONF_FREQUENCY, default="20MHz"): cv.All(
                        cv.frequency, cv.float_range(min=8e6, max=20e6)
                    ),
                }
            ),
            cv.Optional(CONF_I2C_PINS): cv.Schema(
                {
                    cv.Required(CONF_SDA): pins.internal_gpio_output_pin_number,
                    cv.Required(CONF_SCL): pins.internal_gpio_output_pin_number,
                }
            ),
            cv.Optional(CONF_I2C_ID): cv.Any(
                cv.use_id(i2c.InternalI2CBus),
                msg="I2C bus must be an internal ESP32 I2C bus",
            ),
            cv.Optional(CONF_RESET_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_POWER_DOWN_PIN): pins.internal_gpio_output_pin_number,
            # image
            cv.Optional(CONF_RESOLUTION, default="640X480"): cv.enum(
                FRAME_SIZES, upper=True
            ),
            cv.Optional(CONF_PIXEL_FORMAT, default="JPEG"): cv.enum(
                PIXEL_FORMATS, upper=True
            ),
            cv.Optional(CONF_FORMAT_CONVERSION): cv.All(
                only_on_variant(supported=[VARIANT_ESP32S3]),
                cv.enum(ENUM_FORMAT_CONVERSION, upper=True),
            ),
            cv.Optional(CONF_JPEG_QUALITY, default=0): cv.Any(
                cv.one_of(0), cv.int_range(*JPEG_QUALITY_RANGE)
            ),
            cv.Optional(CONF_CONTRAST, default=0): camera_range_param,
            cv.Optional(CONF_BRIGHTNESS, default=0): camera_range_param,
            cv.Optional(CONF_SATURATION, default=0): camera_range_param,
            cv.Optional(CONF_VERTICAL_FLIP, default=True): cv.boolean,
            cv.Optional(CONF_HORIZONTAL_MIRROR, default=True): cv.boolean,
            cv.Optional(CONF_SPECIAL_EFFECT, default="NONE"): cv.enum(
                ENUM_SPECIAL_EFFECT, upper=True
            ),
            # exposure
            cv.Optional(CONF_AGC_MODE, default="AUTO"): cv.enum(
                ENUM_GAIN_CONTROL_MODE, upper=True
            ),
            cv.Optional(CONF_AEC2, default=False): cv.boolean,
            cv.Optional(CONF_AE_LEVEL, default=0): camera_range_param,
            cv.Optional(CONF_AEC_VALUE, default=300): cv.int_range(*AEC_VALUE_RANGE),
            # gains
            cv.Optional(CONF_AEC_MODE, default="AUTO"): cv.enum(
                ENUM_GAIN_CONTROL_MODE, upper=True
            ),
            cv.Optional(CONF_AGC_VALUE, default=0): cv.int_range(*AGC_VALUE_RANGE),
            cv.Optional(CONF_AGC_GAIN_CEILING, default="2X"): cv.enum(
                ENUM_GAIN_CEILING, upper=True
            ),
            # white balance
            cv.Optional(CONF_WB_MODE, default="AUTO"): cv.enum(
                ENUM_WB_MODE, upper=True
            ),
            cv.Optional(CONF_AWB): cv.boolean,
            cv.Optional(CONF_AWB_GAIN): cv.boolean,
            cv.Optional(CONF_SHARPNESS): cv.int_range(min=-3, max=3),
            cv.Optional(CONF_DENOISE): cv.int_range(min=0, max=8),
            cv.Optional(CONF_LENC): cv.boolean,
            cv.Optional(CONF_BPC): cv.boolean,
            cv.Optional(CONF_WPC): cv.boolean,
            cv.Optional(CONF_DCW): cv.boolean,
            cv.Optional(CONF_RAW_GAMMA): cv.boolean,
            # test pattern
            cv.Optional(CONF_TEST_PATTERN, default=False): cv.boolean,
            # framerates
            cv.Optional(CONF_MAX_FRAMERATE, default="10 fps"): cv.All(
                cv.framerate, cv.Range(min=0, min_included=False, max=60)
            ),
            cv.Optional(CONF_IDLE_FRAMERATE, default="0.1 fps"): cv.All(
                cv.framerate, cv.Range(min=0, max=1)
            ),
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=1): cv.int_range(min=1, max=2),
            cv.Optional(
                CONF_FRAME_BUFFER_LOCATION, default="PSRAM"
            ): validate_fb_location_,
            cv.Optional(CONF_JPEG_CHROMA_SUBSAMPLING): validate_jpeg_chroma_subsampling,
            cv.Optional(CONF_RGB565_BYTE_ORDER): cv.enum(
                ENUM_RGB565_BYTE_ORDER, lower=True
            ),
            cv.Optional(CONF_JPEG_BUFFER_SIZE): cv.All(
                cv.validate_bytes, cv.int_range(min=1024, max=16 * 1024 * 1024)
            ),
            cv.Optional(CONF_CAPTURE_DELAY, default="0s"): cv.time_period_range(
                cv.positive_time_period_milliseconds, max="3s"
            ),
            cv.Optional(CONF_ON_CAPTURE_START): automation.validate_automation({}),
            cv.Optional(CONF_ON_CAPTURE_END): automation.validate_automation({}),
            cv.Optional(CONF_WINDOW): WINDOW_SCHEMA,
            cv.Optional(CONF_AUTOFOCUS): AUTOFOCUS_SCHEMA,
            cv.Optional(CONF_ON_STREAM_START): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        ESP32CameraStreamStartTrigger
                    ),
                }
            ),
            cv.Optional(CONF_ON_STREAM_STOP): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        ESP32CameraStreamStopTrigger
                    ),
                }
            ),
            cv.Optional(CONF_ON_IMAGE): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        ESP32CameraImageTrigger
                    ),
                }
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    validate_jpeg_quality,
    validate_jpeg_conversion_options,
    validate_jpeg_buffer_size,
    validate_awb_wb_mode,
    cv.has_exactly_one_key(CONF_I2C_PINS, CONF_I2C_ID),
)


def configured_jpeg_chroma_subsampling() -> str | None:
    """The `jpeg_chroma_subsampling` of the camera, for final validation in other components."""
    return fv.full_config.get().get(DOMAIN, {}).get(CONF_JPEG_CHROMA_SUBSAMPLING)


# Frame sizes where the camera driver differs from the name of the size
_DRIVER_FRAME_SIZES = {
    "ESP32_CAMERA_SIZE_1080X1920": (1088, 1920),
}


def frame_size_dimensions(resolution: str) -> tuple[int, int]:
    """Return the width and height of a `resolution` value, aliases included."""
    name = str(FRAME_SIZES[resolution]).rsplit("::", 1)[-1]
    if (size := _DRIVER_FRAME_SIZES.get(name)) is not None:
        return size
    # The enum names end in the frame size, e.g. ESP32_CAMERA_SIZE_2560X1440
    width, height = name.rsplit("_", 1)[1].split("X")
    return int(width), int(height)


def _check_window_fits(config: ConfigType) -> None:
    """Warn about a window that reaches past the configured resolution."""
    if (window := config.get(CONF_WINDOW)) is None:
        return

    frame_width, frame_height = frame_size_dimensions(config[CONF_RESOLUTION])

    offset_x = window[CONF_OFFSET_X]
    offset_y = window[CONF_OFFSET_Y]
    right = offset_x + window[CONF_WIDTH]
    bottom = offset_y + window[CONF_HEIGHT]
    if right <= frame_width and bottom <= frame_height:
        return
    _LOGGER.warning(
        "The camera window from (%d,%d) to (%d,%d) reaches past the %dx%d "
        "resolution; depending on the sensor it may be used as is, moved, shrunk "
        "or rejected.",
        offset_x,
        offset_y,
        right,
        bottom,
        frame_width,
        frame_height,
    )


def _final_validate(config: ConfigType) -> None:
    _check_window_fits(config)

    # Check psram requirement for non-JPEG formats
    if (
        config.get(CONF_PIXEL_FORMAT, "JPEG") != "JPEG"
        and psram_domain not in CORE.loaded_integrations
    ):
        raise cv.Invalid(
            f"Non-JPEG pixel formats require the '{psram_domain}' component for JPEG conversion"
        )

    if CONF_FORMAT_CONVERSION in config and config[CONF_PIXEL_FORMAT] != "YUV422":
        raise cv.Invalid(
            f"'{CONF_FORMAT_CONVERSION}' converts what the sensor sends, set '{CONF_PIXEL_FORMAT}: YUV422'",
            path=[CONF_FORMAT_CONVERSION],
        )

    if CONF_I2C_PINS not in config:
        return
    fconf = fv.full_config.get()
    if fconf.get(CONF_I2C):
        raise cv.Invalid(
            "The `i2c_pins:` config option is incompatible with an dedicated `i2c:` block, use `i2c_id` instead"
        )
    _LOGGER.warning(
        "The `i2c_pins:` config option is deprecated. Use `i2c_id:` with a dedicated `i2c:` definition instead."
    )


FINAL_VALIDATE_SCHEMA = _final_validate

# Left to the sensor default unless set, in the order of ESP32SensorOption
SENSOR_OPTIONS = {
    CONF_AWB: ESP32SensorOption.ESP32_SENSOR_OPTION_AWB,
    CONF_AWB_GAIN: ESP32SensorOption.ESP32_SENSOR_OPTION_AWB_GAIN,
    CONF_SHARPNESS: ESP32SensorOption.ESP32_SENSOR_OPTION_SHARPNESS,
    CONF_DENOISE: ESP32SensorOption.ESP32_SENSOR_OPTION_DENOISE,
    CONF_LENC: ESP32SensorOption.ESP32_SENSOR_OPTION_LENC,
    CONF_BPC: ESP32SensorOption.ESP32_SENSOR_OPTION_BPC,
    CONF_WPC: ESP32SensorOption.ESP32_SENSOR_OPTION_WPC,
    CONF_DCW: ESP32SensorOption.ESP32_SENSOR_OPTION_DCW,
    CONF_RAW_GAMMA: ESP32SensorOption.ESP32_SENSOR_OPTION_RAW_GAMMA,
}

SETTERS = {
    # pin assignment
    CONF_DATA_PINS: "set_data_pins",
    CONF_VSYNC_PIN: "set_vsync_pin",
    CONF_HREF_PIN: "set_href_pin",
    CONF_PIXEL_CLOCK_PIN: "set_pixel_clock_pin",
    CONF_RESET_PIN: "set_reset_pin",
    CONF_POWER_DOWN_PIN: "set_power_down_pin",
    # image
    CONF_PIXEL_FORMAT: "set_pixel_format",
    CONF_JPEG_QUALITY: "set_jpeg_quality",
    CONF_VERTICAL_FLIP: "set_vertical_flip",
    CONF_HORIZONTAL_MIRROR: "set_horizontal_mirror",
    CONF_CONTRAST: "set_contrast",
    CONF_BRIGHTNESS: "set_brightness",
    CONF_SATURATION: "set_saturation",
    CONF_SPECIAL_EFFECT: "set_special_effect",
    # exposure
    CONF_AEC_MODE: "set_aec_mode",
    CONF_AEC2: "set_aec2",
    CONF_AE_LEVEL: "set_ae_level",
    CONF_AEC_VALUE: "set_aec_value",
    # gains
    CONF_AGC_MODE: "set_agc_mode",
    CONF_AGC_VALUE: "set_agc_value",
    CONF_AGC_GAIN_CEILING: "set_agc_gain_ceiling",
    # white balance
    CONF_WB_MODE: "set_wb_mode",
    # test pattern
    CONF_TEST_PATTERN: "set_test_pattern",
    CONF_FRAME_BUFFER_LOCATION: "set_frame_buffer_location",
    CONF_JPEG_BUFFER_SIZE: "set_jpeg_buffer_size",
}


_CAPTURE_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_CAPTURE_START,
        "add_on_capture_callback",
        forwarder=automation.TriggerOnTrueForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_CAPTURE_END,
        "add_on_capture_callback",
        forwarder=automation.TriggerOnFalseForwarder,
    ),
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    var = cg.new_Pvariable(config[CONF_ID])
    await setup_entity(var, config, "camera")
    await cg.register_component(var, config)

    for key, setter in SETTERS.items():
        cg.add_optional(getattr(var, setter), config.get(key))
    for key, option in SENSOR_OPTIONS.items():
        if (value := config.get(key)) is not None:
            cg.add_define("USE_ESP32_CAMERA_SENSOR_OPTIONS")
            cg.add(var.set_sensor_option(option, int(value)))

    extclk = config[CONF_EXTERNAL_CLOCK]
    cg.add(var.set_external_clock(extclk[CONF_PIN], extclk[CONF_FREQUENCY]))
    if i2c_id := config.get(CONF_I2C_ID):
        await cg.add_variable(var.set_i2c_id, i2c_id)
    else:
        i2c_pins = config[CONF_I2C_PINS]
        cg.add(var.set_i2c_pins(i2c_pins[CONF_SDA], i2c_pins[CONF_SCL]))
    cg.add(var.set_max_update_interval(1000 / config[CONF_MAX_FRAMERATE]))
    if config[CONF_IDLE_FRAMERATE] == 0:
        cg.add(var.set_idle_update_interval(0))
    else:
        cg.add(var.set_idle_update_interval(1000 / config[CONF_IDLE_FRAMERATE]))
    cg.add(var.set_frame_buffer_count(config[CONF_FRAME_BUFFER_COUNT]))
    cg.add(var.set_frame_buffer_location(config[CONF_FRAME_BUFFER_LOCATION]))
    cg.add(var.set_frame_size(config[CONF_RESOLUTION]))
    capture_delay = config[CONF_CAPTURE_DELAY].total_milliseconds
    if capture_delay or any(
        entry.conf_key in config for entry in _CAPTURE_CALLBACK_AUTOMATIONS
    ):
        cg.add_define("USE_ESP32_CAMERA_CAPTURE")
        cg.add(var.set_capture_delay(capture_delay))
        await automation.build_callback_automations(
            var, config, _CAPTURE_CALLBACK_AUTOMATIONS
        )

    cg.add_define("USE_CAMERA")
    if _converts_to_jpeg(config):
        cg.add_define("USE_ESP32_CAMERA_JPEG_CONVERSION")
    if CONF_JPEG_CHROMA_SUBSAMPLING in config or CONF_RGB565_BYTE_ORDER in config:
        cg.add_define("USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS")
    cg.add_optional(
        var.set_jpeg_chroma_subsampling, config.get(CONF_JPEG_CHROMA_SUBSAMPLING)
    )
    cg.add_optional(var.set_rgb565_big_endian, config.get(CONF_RGB565_BYTE_ORDER))
    if (window := config.get(CONF_WINDOW)) is not None:
        cg.add_define("USE_ESP32_CAMERA_WINDOW")
        cg.add(
            var.set_initial_window(
                window[CONF_OFFSET_X],
                window[CONF_OFFSET_Y],
                window[CONF_WIDTH],
                window[CONF_HEIGHT],
            )
        )

    if (conversion := config.get(CONF_FORMAT_CONVERSION)) is not None:
        cg.add_define("USE_ESP32_CAMERA_FORMAT_CONVERSION")
        cg.add(var.set_format_conversion(conversion))
        add_idf_sdkconfig_option("CONFIG_CAMERA_CONVERTER_ENABLED", True)

    # Set without an autofocus: block too, for a trigger_focus action alone
    af_timeout_ms = AF_DEFAULT_TIMEOUT_MS
    if (autofocus := config.get(CONF_AUTOFOCUS)) is not None:
        if autofocus[CONF_MODE] == "AUTO":
            cg.add_define("USE_ESP32_CAMERA_AUTOFOCUS_CONTINUOUS")
        af_timeout_ms = autofocus[CONF_TIMEOUT].total_milliseconds
        _enable_autofocus()
    cg.add_define("ESP32_CAMERA_AF_TIMEOUT_MS", af_timeout_ms)

    add_idf_component(name="espressif/esp32-camera", ref="2.2.0")
    add_idf_sdkconfig_option("CONFIG_SCCB_HARDWARE_I2C_DRIVER_NEW", True)
    add_idf_sdkconfig_option("CONFIG_SCCB_HARDWARE_I2C_DRIVER_LEGACY", False)

    for conf in config.get(CONF_ON_STREAM_START, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_STREAM_STOP, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_IMAGE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(ESP32CameraImageData, "image")], conf
        )


SET_WINDOW_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(ESP32Camera),
        **{
            cv.Required(key): cv.templatable(validator)
            for key, validator in _WINDOW_VALIDATORS.items()
        },
    }
)
RESET_WINDOW_SCHEMA = automation.maybe_simple_id(
    {cv.Required(CONF_ID): cv.use_id(ESP32Camera)}
)
_set_window_builder = automation.apply_action_builder(
    f"{DOMAIN}.set_window",
    SET_WINDOW_SCHEMA,
    automation.ApplyCall(
        "set_window({}, {}, {}, {})",
        (
            (CONF_OFFSET_X, cg.int_),
            (CONF_OFFSET_Y, cg.int_),
            (CONF_WIDTH, cg.int_),
            (CONF_HEIGHT, cg.int_),
        ),
    ),
)
_reset_window_builder = automation.apply_action_builder(
    f"{DOMAIN}.reset_window",
    RESET_WINDOW_SCHEMA,
    automation.ApplyCall("reset_window()"),
)


@automation.register_action(
    f"{DOMAIN}.set_window",
    automation.ApplyAction,
    SET_WINDOW_SCHEMA,
    synchronous=True,
)
async def set_window_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    cg.add_define("USE_ESP32_CAMERA_WINDOW")
    return await _set_window_builder(config, action_id, template_arg, args)


@automation.register_action(
    f"{DOMAIN}.reset_window",
    automation.ApplyAction,
    RESET_WINDOW_SCHEMA,
    synchronous=True,
)
async def reset_window_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    cg.add_define("USE_ESP32_CAMERA_WINDOW")
    return await _reset_window_builder(config, action_id, template_arg, args)


# The watchdog is fed between the driver calls. The longest call is the firmware upload (about 4.2 s) plus up
# to the longest allowed timeout (2 s), 6.2 s. The budget adds the trigger call's two 2 s acknowledgement
# waits and 1 s on top, as headroom for driver delays past these figures: 11.2 s in all.
# WatchdogManager never lowers a longer configured timeout and leaves a disabled one off.
AF_WATCHDOG_MS = 4200 + 2000 + 4000 + 1000


def _enable_autofocus() -> None:
    cg.add_define("USE_ESP32_CAMERA_AUTOFOCUS")
    cg.add_define("ESP32_CAMERA_AF_WATCHDOG_MS", AF_WATCHDOG_MS)
    # Builds the OV5640 autofocus firmware into the driver
    add_idf_sdkconfig_option("CONFIG_CAMERA_AF_SUPPORT", True)


FOCUS_ID_SCHEMA = automation.maybe_simple_id(
    {cv.Required(CONF_ID): cv.use_id(ESP32Camera)}
)
_trigger_focus_builder = automation.apply_action_builder(
    f"{DOMAIN}.trigger_focus",
    FOCUS_ID_SCHEMA,
    automation.ApplyCall("trigger_focus()"),
)


@automation.register_action(
    f"{DOMAIN}.trigger_focus",
    automation.ApplyAction,
    FOCUS_ID_SCHEMA,
    synchronous=True,
)
async def trigger_focus_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    _enable_autofocus()
    return await _trigger_focus_builder(config, action_id, template_arg, args)


FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"esp32_camera_window.cpp": "USE_ESP32_CAMERA_WINDOW"}
)
