import esphome.codegen as cg
from esphome.loader import FileResource
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Build the neutral engine on host against bluetooth_connection's stub backend.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_BLE_GATT_CLIENT")
        cg.add_define("USE_BLE_GATT_CLIENT_STUB_BACKEND")
        cg.add_define("USE_BLE_CLIENT_GATT_NODES")
        cg.add_define("ESPHOME_BLE_CLIENT_MAX_NODES", 4)

    manifest.enable_codegen()
    manifest.to_code = to_code_testing
    manifest.multi_conf = False
    # FILTER_SOURCE_FILES limits it to the platforms with a real backend
    manifest.add_resources(
        FileResource("esphome.components.ble_client", "ble_client_gatt.cpp")
    )
