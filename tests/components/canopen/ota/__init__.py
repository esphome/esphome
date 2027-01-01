# required for cpp unit testing.
import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # the state notifications are tested: what ota.request_ota_state_listeners() turns on
        cg.add_define("USE_OTA_STATE_LISTENER")
        cg.add_define("USE_OTA_COMPONENT_STATE_LISTENER")
        cg.add_define("ESPHOME_OTA_GLOBAL_LISTENER_COUNT", 1)

    manifest.to_code = to_code_testing
    # the build's real backend (host) is compiled too, and ota auto-loads md5 only through a function
    manifest.dependencies = ["canopen", "md5"]
