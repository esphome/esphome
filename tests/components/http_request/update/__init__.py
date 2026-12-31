from pathlib import Path

import esphome.codegen as cg
from esphome.core import CORE
from esphome.helpers import copy_file_if_changed
from tests.testing_helpers import ComponentManifestOverride

API_TEST_PEER = Path(__file__).parents[2] / "api" / "api_test_peer.h"


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # setup() registers the entity as an OTA state listener, which the real to_code
    # requests through ota.request_ota_global_state_listener().
    async def to_code_testing(config):
        cg.add_define("USE_OTA_STATE_LISTENER")
        # Emitted by ota's final step, which the host build does not run
        # The ota unit tests register one global listener, the http_request ones three
        cg.add_define("ESPHOME_OTA_GLOBAL_LISTENER_COUNT", 4)
        cg.add_define("USE_UPDATE_CLIENT_CHECK")
        cg.add_define("USE_UPDATE_CLIENT_CHECK_MAX_VERSION")
        # The client check tests use api's test peer, whose folder is copied only when api's tests run too
        copy_file_if_changed(
            API_TEST_PEER, CORE.relative_src_path("api", API_TEST_PEER.name)
        )

    manifest.to_code = to_code_testing
    # The client check tests need api, which CI leaves out when only http_request changed
    manifest.dependencies = [*manifest.dependencies, "api"]
