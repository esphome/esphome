import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        CORE.testing_ensure_platform_registered("sensor")
        CORE.testing_ensure_platform_registered("text_sensor")
        # The gamma LUT API is behind this define; the tuya light tests set their own tables
        cg.add_define("USE_LIGHT_GAMMA_LUT")
        # The dimmer tests set brightness, which an on/off only build leaves out
        cg.add_define("USE_LIGHT_BRIGHTNESS")
        # the host tests cover the watchdog, which the config of a device compiles in
        cg.add_define("USE_TUYA_MCU_WATCHDOG")
        cg.add_define("USE_TUYA_MCU_WATCHDOG_RESET")
        cg.add_define("USE_UART_TX_BREAK")
        cg.add_define("USE_TUYA_WEATHER")

    manifest.to_code = to_code_testing
    # the weather sources are sensors and text sensors
    manifest.dependencies = manifest.dependencies + ["sensor", "text_sensor"]
