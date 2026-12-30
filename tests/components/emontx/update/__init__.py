import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The platform's own to_code needs a configured hub; only its defines are wanted here.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_EMONTX_VERSION")
        cg.add_define("USE_EMONTX_VERSION_CALLBACK")

    manifest.to_code = to_code_testing
    # sha256 needs -lcrypto, which only its own (suppressed) to_code adds on the host
    manifest.auto_load = []
    manifest.dependencies = manifest.dependencies + ["json", "update"]
