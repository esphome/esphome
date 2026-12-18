"""MIPI-CSI sensor definitions and their ESP-IDF configuration."""

from dataclasses import dataclass
from pathlib import Path
import re

_RESOLUTION = re.compile(r"_(\d+)X(\d+)_")


@dataclass(frozen=True)
class IpaConfiguration:
    """Verified custom IPA interface of a sensor driver."""

    json_key: str
    kconfig_prefix: str
    presets: tuple[tuple[str, str], ...] = ()

    def preset_path(self, name: str) -> Path | None:
        for preset, filename in self.presets:
            if name == preset:
                return Path(__file__).parent / "cfg" / filename
        return None


@dataclass(frozen=True)
class SensorDefinition:
    """Formats, module aliases and optional IPA capability of a built-in driver."""

    formats: tuple[str, ...]
    aliases: tuple[str, ...] = ()
    ipa: IpaConfiguration | None = None


# Keys are canonical Espressif driver identifiers, not module names.
# Keep the existing format table and add capabilities alongside each driver.
# IPA metadata verified against esp_cam_sensor 2.7.0 (f9414be3aad7):
# project_include.cmake, the driver Kconfig and its version-1 JSON files.
SENSORS: dict[str, SensorDefinition] = {
    "GC2053": SensorDefinition(
        (
            "RAW10_1920X1080_30FPS",
            "RAW8_1920X1080_25FPS",
        ),
        ipa=IpaConfiguration("GC2053", "CONFIG_CAMERA_GC2053"),
    ),
    "GC2145": SensorDefinition(
        (
            "RGB565_640X480_15FPS",
            "RGB565_800X600_30FPS",
            "RGB565_1600X1200_7FPS",
        )
    ),
    "GC2607": SensorDefinition(
        ("RAW10_1920X1080_25FPS",),
        ipa=IpaConfiguration("GC2607", "CONFIG_CAMERA_GC2607"),
    ),
    "GC4053": SensorDefinition(
        ("RAW10_1440X1440_25FPS",),
        ipa=IpaConfiguration("GC4053", "CONFIG_CAMERA_GC4053"),
    ),
    "LT6911": SensorDefinition(
        (
            "YUV422_1280X720_60FPS",
            "YUV422_1920X1080_48FPS",
        )
    ),
    "MIRA220": SensorDefinition(
        ("RAW8_1024X600_15FPS",),
        ipa=IpaConfiguration("MIRA220", "CONFIG_CAMERA_MIRA220"),
    ),
    "MIT245": SensorDefinition(
        (
            "RAW8_1920X1080_30FPS",
            "RAW10_1920X1080_30FPS",
        ),
        ipa=IpaConfiguration("MIT245", "CONFIG_CAMERA_MIT245"),
    ),
    "OS02N10": SensorDefinition(
        (
            "RAW8_960X540_25FPS",
            "RAW8_1280X720_50FPS",
            "RAW8_1920X1080_25FPS",
            "RAW10_1280X720_50FPS",
            "RAW10_1920X1080_25FPS",
        ),
        ipa=IpaConfiguration("OS02N10", "CONFIG_CAMERA_OS02N10"),
    ),
    "OS04C10": SensorDefinition(
        (
            "RAW10_810X1080_30FPS",
            "RAW10_960X1280_30FPS",
            "RAW10_1280X720_25FPS",
        ),
        ipa=IpaConfiguration("OS04C10", "CONFIG_CAMERA_OS04C10"),
    ),
    "OV2710": SensorDefinition(
        (
            "RAW10_1280X720_25FPS",
            "RAW10_1920X1080_25FPS",
        ),
        ipa=IpaConfiguration("OV2710", "CONFIG_CAMERA_OV2710"),
    ),
    "OV5640": SensorDefinition(("RGB565_1280X720_14FPS",)),
    "OV5645": SensorDefinition(
        (
            "RGB565_1280X960_30FPS",
            "YUV420_1280X960_30FPS",
            "YUV422_640X480_24FPS",
            "YUV422_1280X960_30FPS",
            "YUV422_1920X1080_15FPS",
            "YUV422_2592X1944_15FPS",
        )
    ),
    "OV5647": SensorDefinition(
        (
            "RAW8_800X640_50FPS",
            "RAW8_800X800_50FPS",
            "RAW8_800X1280_50FPS",
            "RAW10_1920X1080_30FPS",
            "RAW10_1280X960_BINNING_45FPS",
        ),
        ipa=IpaConfiguration("OV5647", "CONFIG_CAMERA_OV5647"),
    ),
    "OV9281": SensorDefinition(
        (
            "RAW8_640X400_100FPS",
            "RAW8_1280X720_50FPS",
        ),
        ipa=IpaConfiguration("OV9281", "CONFIG_CAMERA_OV9281"),
    ),
    "SC035HGS": SensorDefinition(
        (
            "RAW8_640X480_50FPS",
            "RAW8_640X480_100FPS",
            "RAW10_640X480_48FPS",
            "RAW10_640X480_120FPS",
        ),
        ipa=IpaConfiguration("SC035HGS", "CONFIG_CAMERA_SC035HGS"),
    ),
    "SC121AT": SensorDefinition(
        (
            "YUV422_1280X800_25FPS",
            "YUV422_1280X960_30FPS",
        )
    ),
    "SC132GS": SensorDefinition(
        (
            "RAW10_544X640_60FPS",
            "RAW10_1080X1280_60FPS",
        ),
        ipa=IpaConfiguration("SC132GS", "CONFIG_CAMERA_SC132GS"),
    ),
    "SC1346": SensorDefinition(
        (
            "RAW10_1280X720_25FPS",
            "RAW10_1280X720_30FPS",
            "RAW8_1280X720_30FPS",
        ),
        ipa=IpaConfiguration("SC1346", "CONFIG_CAMERA_SC1346"),
    ),
    "SC202CS": SensorDefinition(
        formats=(
            "RAW8_1280X720_30FPS",
            "RAW8_1600X1200_30FPS",
            "RAW10_1600X900_30FPS",
            "RAW10_1600X1200_30FPS",
        ),
        aliases=("SC2356",),
        ipa=IpaConfiguration(
            json_key="SC202CS",
            kconfig_prefix="CONFIG_CAMERA_SC202CS",
            presets=(("sc202cs_calibrated", "sc202cs.json"),),
        ),
    ),
    "SC2331": SensorDefinition(
        (
            "RAW8_1280X720_25FPS",
            "RAW8_1280X720_30FPS",
            "RAW8_1920X1080_5FPS",
            "RAW8_1920X1080_25FPS",
            "RAW10_1920X1080_25FPS",
            "RAW8_1920X1080_30FPS",
        ),
        ipa=IpaConfiguration("SC2331", "CONFIG_CAMERA_SC2331"),
    ),
    "SC2336": SensorDefinition(
        (
            "RAW8_800X800_30FPS",
            "RAW8_1024X600_30FPS",
            "RAW8_1280X720_30FPS",
            "RAW8_1920X1080_30FPS",
            "RAW10_640X480_50FPS",
            "RAW10_800X800_30FPS",
            "RAW10_1280X720_30FPS",
            "RAW10_1280X720_50FPS",
            "RAW10_1280X720_60FPS",
            "RAW10_1920X1080_25FPS_1_LANE",
            "RAW10_1920X1080_25FPS_2_LANE",
            "RAW10_1920X1080_30FPS",
        ),
        ipa=IpaConfiguration("SC2336", "CONFIG_CAMERA_SC2336"),
    ),
    "SC2337P": SensorDefinition(
        (
            "RAW10_1088X1080_30FPS",
            "RAW10_1920X1080_30FPS",
            "RAW8_1920X1080_30FPS",
        ),
        ipa=IpaConfiguration("SC2337P", "CONFIG_CAMERA_SC2337P"),
    ),
    # 2.7.0 selects a custom IPA file but does not define its Kconfig path.
    "STI2250": SensorDefinition(("RAW8_800X600_50FPS",)),
    "TC358743": SensorDefinition(
        (
            "RGB888_1920X1080_30FPS",
            "YUV422_1920X1080_30FPS",
        )
    ),
}

# Existing callers can still use the format mapping; there is one source of truth.
SENSOR_FORMATS = {name: definition.formats for name, definition in SENSORS.items()}


def format_resolution(fmt: str) -> tuple[int, int]:
    """Width and height of a format suffix such as `RAW10_1920X1080_30FPS`."""
    width, height = _RESOLUTION.search(fmt).groups()
    return int(width), int(height)


def sensor_formats(sensor: str, resolution: list[int] | None) -> list[str]:
    """Formats of `sensor` that capture `resolution`, or all of them without one."""
    formats = SENSOR_FORMATS[sensor]
    if resolution is None:
        return list(formats)
    return [fmt for fmt in formats if format_resolution(fmt) == tuple(resolution)]
