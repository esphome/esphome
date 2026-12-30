import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # pd_test.cpp covers the PPS code, which is only compiled in with this define
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_FUSB302B_PPS")

    manifest.to_code = to_code_testing
