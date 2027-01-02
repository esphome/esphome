from pathlib import Path

import esphome.codegen as cg
from esphome.components import binary_sensor, sensor
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE, ID, app_lists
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
            cg.add_define("API_WIZARD_DATA_SIZE", 200)
            cg.add_define("API_WIZARD_INPUT_COUNT", 3)
            # test_update_summary_needed.cpp, which http_request's update platform enables in a real build
            cg.add_define(app_lists.use_define("update"))
            cg.add_define("USE_UPDATE_CLIENT_CHECK")
            # The tests build at DEBUG, so turn the message dumps on for test_proto_dump.cpp
            cg.add_define("HAS_PROTO_MESSAGE_DUMP")
            # test_entity_iterator.cpp lists user services and these entities; the test
            # constructs the entities in place, since main.cpp's setup() never runs.
            # test_proto_repeated_field_count.cpp decodes a user action's array arguments
            cg.add_define("USE_API_USER_DEFINED_ACTIONS")
            # Its state is the message above the packet limit; the test holds the entity itself
            cg.add_define("USE_TEXT_SENSOR")
            for platform, entity_type, count in (
                ("binary_sensor", binary_sensor.BinarySensor, 1),
                ("sensor", sensor.Sensor, 2),
            ):
                cg.add_define(app_lists.use_define(platform))
                for index in range(count):
                    var = cg.new_Pvariable(
                        ID(f"iterator_{platform}_{index}", True, entity_type)
                    )
                    app_lists.add_entity(platform, var)
            # test_humidifier_command.cpp; the entity type is a test class, so its header comes before the storage
            cg.add_define(app_lists.use_define("humidifier"))
            cg.add_global(cg.RawStatement('#include "api/api_test_humidifier.h"'))
            var = cg.new_Pvariable(
                ID(
                    "api_test_humidifier",
                    True,
                    cg.esphome_ns.namespace("api")
                    .namespace("testing")
                    .class_("APITestHumidifier"),
                ),
                0,
            )
            app_lists.add_entity("humidifier", var)
        cg.add_define("API_MAX_SEND_QUEUE", 8)
        cg.add_define("API_KEEPALIVE_TIMEOUT_MS", 60000)
        # Three, so the update check tests can mix plain clients and checkers
        cg.add_define("MAX_API_CONNECTIONS", 3)
        cg.add_define("USE_SOCKET_IMPL_BSD_SOCKETS")

    manifest.to_code = to_code_testing
    manifest.dependencies = [
        *manifest.dependencies,
        "binary_sensor",
        "humidifier",
        "sensor",
        "text_sensor",
        "update",
    ]
