import esphome.codegen as cg
from esphome.core import CORE
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # setup() registers the entity as an OTA state listener, which the real to_code
    # requests through ota.request_ota_global_state_listener().
    async def to_code_testing(config):
        cg.add_define("USE_OTA_STATE_LISTENER")
        # Emitted by ota's final step, which the host build does not run
        # The ota unit tests register one global listener, the http_request ones two
        cg.add_define("ESPHOME_OTA_GLOBAL_LISTENER_COUNT", 3)
        # The real to_code checks CORE.loaded_integrations; the test build adds api after validation, so only
        # CORE.config has it
        if "api" in CORE.config:
            cg.add_define("USE_UPDATE_CLIENT_CHECK")

    manifest.to_code = to_code_testing
