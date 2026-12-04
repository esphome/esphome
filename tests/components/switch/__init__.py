from pathlib import Path

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride, add_define_with_own_sources


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The gtest binary has no YAML switch to emit USE_SWITCH_STORAGE, so define it here.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_SWITCH_STORAGE")

    manifest.to_code = to_code_testing
    # state_dispatch_test.cpp stands in for the generated switch_state_dispatch()
    add_define_with_own_sources(
        manifest, Path(__file__).parent, "USE_SWITCH_STATE_DISPATCH"
    )
