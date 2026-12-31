from typing import Any

import esphome.codegen as cg
from esphome.components import esp32, psram
import esphome.config_validation as cv
from esphome.const import CONF_BUFFER_SIZE, CONF_ID, CONF_TYPE
from esphome.types import ConfigType

CODEOWNERS = ["@DT-art1"]
DOMAIN = "camera_encoder"

AUTO_LOAD = ["camera"]

CONF_BUFFER_EXPAND_SIZE = "buffer_expand_size"
CONF_CHROMA_SUBSAMPLING = "chroma_subsampling"
CONF_ENCODER_BUFFER_ID = "encoder_buffer_id"
CONF_QUALITY = "quality"

ESP32_CAMERA_ENCODER = "esp32_camera"
HARDWARE_ENCODER = "hardware"

camera_ns = cg.esphome_ns.namespace("camera")
camera_encoder_ns = cg.esphome_ns.namespace("camera_encoder")

Encoder = camera_ns.class_("Encoder")
EncoderBufferImpl = camera_encoder_ns.class_("EncoderBufferImpl")

ESP32CameraJPEGEncoder = camera_encoder_ns.class_("ESP32CameraJPEGEncoder", Encoder)
ESP32HardwareJPEGEncoder = camera_encoder_ns.class_("ESP32HardwareJPEGEncoder", Encoder)
ESP32HardwareJPEGEncoderBuffer = camera_encoder_ns.class_(
    "ESP32HardwareJPEGEncoderBuffer"
)

JpegDownSampling = cg.global_ns.enum("jpeg_down_sampling_type_t")
CHROMA_SUBSAMPLING = {
    "4:4:4": JpegDownSampling.JPEG_DOWN_SAMPLING_YUV444,
    "4:2:2": JpegDownSampling.JPEG_DOWN_SAMPLING_YUV422,
    "4:2:0": JpegDownSampling.JPEG_DOWN_SAMPLING_YUV420,
}

# YAML reads an unquoted 4:4:4 as a base 60 number: 4 * 3600 + 4 * 60 + 4
UNQUOTED_CHROMA_SUBSAMPLING = {14644: "4:4:4", 14522: "4:2:2", 14520: "4:2:0"}

MAX_JPEG_BUFFER_SIZE_2MB = 2 * 1024 * 1024


def _require_quotes(value: Any) -> Any:
    if isinstance(value, int) and (name := UNQUOTED_CHROMA_SUBSAMPLING.get(value)):
        raise cv.Invalid(
            f'Put the value in quotes ("{name}"): YAML reads an unquoted {name} as a number'
        )
    return value


validate_chroma_subsampling = cv.All(_require_quotes, cv.enum(CHROMA_SUBSAMPLING))


def _encoder_schema(
    encoder_class: cg.MockObjClass,
    buffer_class: cg.MockObjClass,
    buffer_size: int,
    buffer_expand_size: int,
) -> cv.Schema:
    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(encoder_class),
            cv.Optional(CONF_QUALITY, default=80): cv.int_range(1, 100),
            cv.Optional(CONF_BUFFER_SIZE, default=buffer_size): cv.int_range(
                1024, MAX_JPEG_BUFFER_SIZE_2MB
            ),
            cv.Optional(
                CONF_BUFFER_EXPAND_SIZE, default=buffer_expand_size
            ): cv.int_range(0, MAX_JPEG_BUFFER_SIZE_2MB),
            cv.GenerateID(CONF_ENCODER_BUFFER_ID): cv.declare_id(buffer_class),
        }
    )


ESP32_CAMERA_ENCODER_SCHEMA = _encoder_schema(
    ESP32CameraJPEGEncoder, EncoderBufferImpl, 4096, 1024
)


def _validate_driver(config: ConfigType) -> ConfigType:
    """Refuse the ESP-IDF releases whose driver writes past the end of an output buffer that is too small."""
    if cv.Version(6, 0, 0) <= (version := esp32.idf_version()) < cv.Version(6, 0, 1):
        raise cv.Invalid(
            f"The hardware JPEG encoder requires ESP-IDF 6.0.1 or newer, got {version}"
        )
    return esp32.require_idf_version(cv.Version(5, 5, 5), "The hardware JPEG encoder")(
        config
    )


# The JPEG codec of the ESP32-P4. A screenshot or camera frame is usually tens of kilobytes,
# and each retry with a larger buffer encodes the whole frame again, so it starts larger.
HARDWARE_ENCODER_SCHEMA = cv.All(
    _encoder_schema(
        ESP32HardwareJPEGEncoder, ESP32HardwareJPEGEncoderBuffer, 65536, 32768
    ).extend(
        {
            cv.Optional(
                CONF_CHROMA_SUBSAMPLING, default="4:2:0"
            ): validate_chroma_subsampling
        }
    ),
    esp32.only_on_variant(
        supported=[esp32.VARIANT_ESP32P4], msg_prefix="The hardware JPEG encoder"
    ),
    # ESP-IDF allocates the buffers of the codec in PSRAM only
    cv.requires_component("psram"),
    _validate_driver,
)

CONFIG_SCHEMA = cv.typed_schema(
    {
        ESP32_CAMERA_ENCODER: ESP32_CAMERA_ENCODER_SCHEMA,
        HARDWARE_ENCODER: HARDWARE_ENCODER_SCHEMA,
    },
    default_type=ESP32_CAMERA_ENCODER,
)


def _final_validate(config: ConfigType) -> None:
    if config[CONF_TYPE] == HARDWARE_ENCODER and not psram.is_enabled():
        raise cv.Invalid("The hardware JPEG encoder requires PSRAM to be enabled")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    buffer = cg.new_Pvariable(config[CONF_ENCODER_BUFFER_ID])
    cg.add(buffer.set_buffer_size(config[CONF_BUFFER_SIZE]))
    args = [config[CONF_QUALITY]]
    if config[CONF_TYPE] == ESP32_CAMERA_ENCODER:
        esp32.add_idf_component(name="espressif/esp32-camera", ref="2.2.0")
        cg.add_define("USE_ESP32_CAMERA_JPEG_ENCODER")
    else:
        cg.add_define("USE_ESP32_HARDWARE_JPEG_ENCODER")
        args.append(config[CONF_CHROMA_SUBSAMPLING])
    var = cg.new_Pvariable(config[CONF_ID], *args, buffer)
    cg.add(var.set_buffer_expand_size(config[CONF_BUFFER_EXPAND_SIZE]))
