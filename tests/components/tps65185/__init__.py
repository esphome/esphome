import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        CORE.testing_ensure_platform_registered("sensor")
        cg.add_define("USE_TPS65185_TEMPERATURE")

    # A MULTI_CONF component gets no entry in the host build, so its to_code would never run.
    manifest.multi_conf = False
    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["i2c", "sensor"]
