from pathlib import Path

import esphome.codegen as cg
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE
from esphome.loader import FileResource
from tests.testing_helpers import ComponentManifestOverride

TESTS_DIR = Path(__file__).parent


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Filtered out below VERY_VERBOSE; empty unless HAS_PROTO_MESSAGE_DUMP is defined below
    manifest.add_resources(FileResource("esphome.components.api", "api_pb2_dump.cpp"))

    # USE_API compiles every api source, so emit what they need. No socket
    # override: an __init__.py there makes pytest import its conftest as socket.conftest.
    async def to_code_testing(config):
        cg.add_define("USE_API")
        cg.add_define("USE_API_PLAINTEXT")
        # Linked wizard inputs only exist next to homeassistant entities, which need this
        cg.add_define("USE_API_HOMEASSISTANT_STATES")
        # homeassistant's shared action check is compiled only with this
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
        # Fewer than test_home_assistant_states.cpp registers, so some go past it
        cg.add_define("HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT", 4)
        # test_wizard.cpp supplies the tables that codegen emits for a real build;
        # it is only compiled when api's own tests are, not when api is a dependency
        if any(Path(p) == TESTS_DIR for p in CORE.config[CONF_ESPHOME][CONF_INCLUDES]):
            for define in (
                "USE_API_WIZARD",
                "USE_API_WIZARD_INPUTS",
                "USE_API_WIZARD_LINKED_INPUTS",
                "USE_API_WIZARD_MULTIPLE_INPUTS",
                "USE_API_WIZARD_STANDALONE_INPUTS",
            ):
                cg.add_define(define)
            # test_proto_repeated_field_count.cpp decodes a user action's array arguments
            cg.add_define("USE_API_USER_DEFINED_ACTIONS")
            cg.add_define("API_WIZARD_DATA_SIZE", 200)
            cg.add_define("API_WIZARD_INPUT_COUNT", 3)
            # The tests build at DEBUG, so turn the message dumps on for test_proto_dump.cpp
            cg.add_define("HAS_PROTO_MESSAGE_DUMP")
        cg.add_define("API_MAX_SEND_QUEUE", 8)
        cg.add_define("API_KEEPALIVE_TIMEOUT_MS", 60000)
        cg.add_define("MAX_API_CONNECTIONS", 1)
        cg.add_define("USE_SOCKET_IMPL_BSD_SOCKETS")

    manifest.to_code = to_code_testing
