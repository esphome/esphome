from esphome import loader
import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_VBUS_DATAGRAM")
        cg.add_define("USE_VBUS_TX")
        cg.add_define("USE_VBUS_SEND_ACTION")

    manifest.multi_conf = False
    manifest.to_code = to_code_testing
    manifest.auto_load = [*manifest.auto_load, "binary_sensor", "sensor"]
    package = "esphome.components.vbus"
    manifest.add_resources(
        loader.FileResource(package, "binary_sensor/vbus_binary_sensor.h"),
        loader.FileResource(package, "binary_sensor/vbus_binary_sensor.cpp"),
        loader.FileResource(package, "sensor/vbus_sensor.h"),
        loader.FileResource(package, "sensor/vbus_sensor.cpp"),
    )
