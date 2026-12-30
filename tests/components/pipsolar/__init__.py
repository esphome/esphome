import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # A multi-instance component gets no entry in the test build, so its to_code would not run
    manifest.multi_conf = False

    async def to_code_testing(config: ConfigType) -> None:
        # the unit tests cover both protocols
        cg.add_define("USE_PIPSOLAR_PI17")

    manifest.to_code = to_code_testing
