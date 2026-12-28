import importlib.resources
from pathlib import Path

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = manifest.dependencies + ["light"]

    def filter_source_files() -> list[str]:
        root = importlib.resources.files("esphome.components.zigbee")
        keep = {"zigbee_converters.cpp", "zigbee_converters.h"}
        return [
            child.name
            for child in root.iterdir()
            if child.is_file()
            and Path(child.name).suffix in {".c", ".cpp", ".h"}
            and child.name not in keep
        ]

    manifest.module.FILTER_SOURCE_FILES = filter_source_files

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_ZIGBEE")
        cg.add_define("USE_LIGHT")
        cg.add_define("USE_LIGHT_BRIGHTNESS")

    manifest.to_code = to_code_testing
