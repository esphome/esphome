from pathlib import Path

import esphome.codegen as cg
import esphome.components.rtttl as rtttl_component
import esphome.config_validation as cv
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # test_rtttl_playback.cpp builds rtttl.cpp itself, with speaker and output support; the speaker override adds the
    # FreeRTOS double
    manifest.dependencies = manifest.dependencies + ["speaker", "output"]
    manifest.resources = [
        resource for resource in manifest.resources if resource.resource != "rtttl.cpp"
    ]
    # A MULTI_CONF component gets no config entry here, so its to_code would not run
    manifest.multi_conf = False
    manifest.config_schema = cv.Schema({})

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(f"-I{Path(rtttl_component.__file__).parent}")

    manifest.to_code = to_code_testing
