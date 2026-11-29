import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The host has no logger console, so the tests feed the component through a UART
    manifest.dependencies = [*manifest.dependencies, "uart"]

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_IMPROV_SERIAL")
        cg.add_define("USE_IMPROV_SERIAL_UART")

    manifest.to_code = to_code_testing
