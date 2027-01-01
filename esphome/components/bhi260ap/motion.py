from dataclasses import dataclass, field
import hashlib
import logging
from pathlib import Path

from esphome import external_files
import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    CONF_ACCELEROMETER_RANGE,
    CONF_FIRMWARE,
    CONF_GYROSCOPE_RANGE,
    CONF_SHA256,
)
from esphome.components.motion import motion_schema, new_motion_component
import esphome.config_validation as cv
from esphome.const import (
    CONF_FILE,
    CONF_FREQUENCY,
    CONF_I2C_ID,
    CONF_ID,
    CONF_UPDATE_INTERVAL,
    CONF_URL,
)
from esphome.core import core_data_accessor
from esphome.cpp_generator import MockObj
from esphome.external_files import RemoteFile
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN, BHI260APComponent

DEPENDENCIES = ["i2c"]

_LOGGER = logging.getLogger(__name__)

# The chip has no flash of its own, so its firmware is part of the build and is uploaded at every boot
FIRMWARE_RELEASE = "v1.0.0"
DEFAULT_FIRMWARE = {
    CONF_URL: f"https://github.com/esphome-libs/bhi260ap-firmware/releases/download/{FIRMWARE_RELEASE}/BHI260AP.fw",
    CONF_SHA256: "318def511fd8eb762bf1e61cf02cfd6ecac70f8627d3bacfa7d24a1641f9e915",
}
FIRMWARE_MAGIC = b"\x2b\x66"
# The upload command gives the length in 32-bit words, in 16 bits
MAX_FIRMWARE_SIZE = 0xFFFF * 4

# Full scale in g and in degrees per second, as the chip takes them
ACCEL_RANGES = {"2G": 2, "4G": 4, "8G": 8, "16G": 16}
GYRO_RANGES = {
    "125DPS": 125,
    "250DPS": 250,
    "500DPS": 500,
    "1000DPS": 1000,
    "2000DPS": 2000,
}

MAX_SAMPLE_RATE = 400
# Bus clocks for a sample of both sensors, about 20 bytes with timestamps, when they use half of the bus time
BUS_CLOCKS_PER_SAMPLE = 20 * 9 * 2
DEFAULT_BUS_FREQUENCY = 50000


@dataclass
class BHI260APData:
    # By the name of the component's ID
    sample_rate_limits: dict[str, int] = field(default_factory=dict)
    # By file, so that sensors with the same firmware share one array
    firmware_arrays: dict[Path, tuple[MockObj, int]] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, BHI260APData)


def _cache_path(url: str) -> Path:
    return external_files.compute_local_file_path(DOMAIN, url)


def _firmware_path(firmware: ConfigType) -> Path:
    return firmware.get(CONF_FILE) or _cache_path(firmware[CONF_URL])


def _validate_firmware_data(data: bytes, source: str) -> None:
    if not data.startswith(FIRMWARE_MAGIC):
        raise cv.Invalid(f"Not a BHI260AP firmware image: {source}")
    if len(data) % 4 != 0 or len(data) > MAX_FIRMWARE_SIZE:
        raise cv.Invalid(f"Firmware file length is incorrect: {source}")


def _validate_firmware(firmware: ConfigType) -> ConfigType:
    if path := firmware.get(CONF_FILE):
        if CONF_SHA256 in firmware:
            raise cv.Invalid(
                f"'{CONF_SHA256}' is only for a '{CONF_URL}'", [CONF_SHA256]
            )
        _validate_firmware_data(path.read_bytes(), str(path))
        return firmware
    url = firmware[CONF_URL]
    data = external_files.download_content(url, _cache_path(url))
    if (expected := firmware.get(CONF_SHA256)) is None:
        _LOGGER.warning("No %s given for %s, so it is not checked", CONF_SHA256, url)
    elif (actual := hashlib.sha256(data).hexdigest()) != expected.lower():
        raise cv.Invalid(
            f"Firmware SHA-256 mismatch for {url}: expected {expected.lower()}, got {actual}",
            [CONF_SHA256],
        )
    _validate_firmware_data(data, url)
    return firmware


FIRMWARE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_URL): cv.url,
            cv.Optional(CONF_SHA256): cv.string_strict,
            cv.Optional(CONF_FILE): cv.file_,
        }
    ),
    cv.has_exactly_one_key(CONF_URL, CONF_FILE),
    _validate_firmware,
)


def _extract_firmware_ref(entry: ConfigType) -> RemoteFile | None:
    firmware = entry.get(CONF_FIRMWARE, DEFAULT_FIRMWARE)
    if (
        isinstance(firmware, dict)
        and CONF_FILE not in firmware
        and isinstance(url := firmware.get(CONF_URL), str)
    ):
        return RemoteFile(url, _cache_path(url))
    return None


PREFETCH_FILES = external_files.single_stage_prefetch(_extract_firmware_ref)

CONFIG_SCHEMA = (
    motion_schema(BHI260APComponent, has_accel=True, has_gyro=True)
    .extend(
        {
            cv.Optional(CONF_ACCELEROMETER_RANGE, default="4G"): cv.enum(
                ACCEL_RANGES, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_RANGE, default="2000DPS"): cv.enum(
                GYRO_RANGES, upper=True
            ),
            cv.Optional(CONF_FIRMWARE, default=DEFAULT_FIRMWARE): FIRMWARE_SCHEMA,
        }
    )
    .extend(i2c.i2c_device_schema(0x28))
)


def _final_validate(config: ConfigType) -> None:
    # A multiplexer channel without a frequency of its own is taken as a slow bus
    bus = fv.get_declaring_config(config[CONF_I2C_ID])
    frequency = bus.get(CONF_FREQUENCY, DEFAULT_BUS_FREQUENCY)
    limit = max(1, min(MAX_SAMPLE_RATE, int(frequency / BUS_CLOCKS_PER_SAMPLE)))
    _get_data().sample_rate_limits[config[CONF_ID].id] = limit
    interval = config[CONF_UPDATE_INTERVAL].total_milliseconds
    if min(MAX_SAMPLE_RATE, 2000 / max(interval, 1)) > limit:
        _LOGGER.warning(
            "The I2C bus at %d kHz%s limits the BHI260AP to %d samples per second; "
            "set a higher '%s' on the bus or the multiplexer channel, or a longer '%s'",
            frequency / 1000,
            "" if CONF_FREQUENCY in bus else " (assumed)",
            limit,
            CONF_FREQUENCY,
            CONF_UPDATE_INTERVAL,
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await new_motion_component(config)
    await i2c.register_i2c_device(var, config)

    cg.add(var.set_accel_range(config[CONF_ACCELEROMETER_RANGE]))
    cg.add(var.set_gyro_range(config[CONF_GYROSCOPE_RANGE]))

    cg.add(var.set_max_sample_rate(_get_data().sample_rate_limits[config[CONF_ID].id]))

    path = _firmware_path(config[CONF_FIRMWARE])
    arrays = _get_data().firmware_arrays
    if path not in arrays:
        data = path.read_bytes()
        array_id = cg.unique_global_id(f"{config[CONF_ID].id}_fw", cg.uint8)
        arrays[path] = cg.progmem_array(array_id, list(data)), len(data)
    cg.add(var.set_firmware(*arrays[path]))
