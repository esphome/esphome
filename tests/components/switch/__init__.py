from pathlib import Path

import esphome.codegen as cg
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

TESTS_DIR = Path(__file__).parent


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The gtest binary has no YAML switch to emit USE_SWITCH_STORAGE, so define it here.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_SWITCH_STORAGE")
        # state_dispatch_test.cpp defines switch_state_dispatch(), which codegen emits for a real
        # build; it is only compiled when switch's own tests are, not when switch is a dependency
        if any(Path(p) == TESTS_DIR for p in CORE.config[CONF_ESPHOME][CONF_INCLUDES]):
            cg.add_define("USE_SWITCH_STATE_DISPATCH")

    manifest.to_code = to_code_testing
