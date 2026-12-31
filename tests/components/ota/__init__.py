import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The real final step emits these from the automation callbacks and listener requests
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_OTA_STATE_LISTENER")
        cg.add_define("USE_OTA_COMPONENT_STATE_LISTENER")
        cg.add_define("OTA_STATE_CALLBACK_COUNT", 5)
        # The ota unit tests register one global listener, the http_request ones three
        cg.add_define("ESPHOME_OTA_GLOBAL_LISTENER_COUNT", 4)
        cg.add_define("OTA_PARTITION_TABLE_CALLBACK_COUNT", 2)

    manifest.to_code = to_code_testing
