import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # Code generation sizes the callback storage; the gtests add up to two on_request and two on_response per hub.
        cg.add_define("MODBUS_ON_REQUEST_COUNT", 2)
        cg.add_define("MODBUS_ON_RESPONSE_COUNT", 2)
        cg.add_define("USE_MODBUS_SEND_RESPONSE")
        # Every modbus_client action handler slot, so the gtests can set them.
        for what in (
            "ON_SENT",
            "ON_RESPONSE",
            "ON_CUSTOM_RESPONSE",
            "ON_ERROR",
            "ON_NO_RESPONSE",
            "ON_NOT_SENT",
            "RETRY",
        ):
            cg.add_define(f"USE_MODBUS_CLIENT_{what}")

    # A MULTI_CONF component gets no entry in the host build, so its to_code would never run.
    manifest.multi_conf = False
    manifest.to_code = to_code_testing
