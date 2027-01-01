"""Compile installer transactions alongside the existing climate and vane tests."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_MITSUBISHI_CN105_INSTALLER_NUMBER")

    manifest.to_code = to_code
    manifest.dependencies = [*manifest.dependencies, "number", "button"]
