import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The harness gives a multi-instance component an empty list and never calls its to_code,
    # so take a single empty config instead and emit what the proxy messages and handlers
    # need. No proxy is configured, so the count is 0, which keeps the capability messages as
    # the api tests expect them; the USB identity stays out, since the USB channel exists on the ESP32 only.
    manifest.multi_conf = False

    async def to_code_testing(config):
        cg.add_define("USE_SERIAL_PROXY")
        # The port hold and the tap it silences, for the hold tests
        cg.add_define("USE_SERIAL_PROXY_HOLD")
        cg.add_define("USE_SERIAL_PROXY_TAP")
        # A hold test subscribes a client from a log callback
        request_log_listener()

    manifest.to_code = to_code_testing
