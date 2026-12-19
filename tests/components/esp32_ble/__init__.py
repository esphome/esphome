"""Compile BLEEvent against host doubles of the ESP-IDF Bluetooth headers."""

import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(f"-I{CORE.relative_src_path('esp32_ble', '__sdk')}")

    manifest.to_code = to_code_testing
