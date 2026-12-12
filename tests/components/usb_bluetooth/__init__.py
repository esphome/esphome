import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The unit tests cover hci.h and the Realtek setup, which need neither a USB host
    # nor an ESP32
    manifest.dependencies = []
    manifest.auto_load = []

    async def to_code_testing(config: ConfigType) -> None:
        # Compiled only when an entry configures realtek:
        cg.add_define("USE_USB_BLUETOOTH_REALTEK")

    # One empty entry instead of a list of them, so that to_code_testing runs
    manifest.multi_conf = False
    manifest.config_schema = cv.Schema({})
    manifest.to_code = to_code_testing
