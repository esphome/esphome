import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The hub's to_code emits no feature defines; this platform stub turns all of them on, and the platforms they
    # publish to, in the real ld2410s.cpp for the host test build
    async def to_code_testing(config: ConfigType) -> None:
        CORE.testing_ensure_platform_registered("text_sensor")
        CORE.testing_ensure_platform_registered("binary_sensor")
        CORE.testing_ensure_platform_registered("sensor")
        CORE.testing_ensure_platform_registered("select")
        cg.add_define("USE_LD2410S_ABSENCE_CHECK")
        cg.add_define("USE_LD2410S_CALIBRATION")
        cg.add_define("USE_LD2410S_CALIBRATION_FACTORS")
        cg.add_define("USE_LD2410S_CALIBRATION_START")
        cg.add_define("USE_LD2410S_FACTORY_RESET")
        cg.add_define("USE_LD2410S_PARAMETERS")
        cg.add_define("USE_LD2410S_SERIAL_NUMBER")
        cg.add_define("USE_LD2410S_STANDARD_OUTPUT")
        cg.add_define("USE_LD2410S_STATE_LOCK")
        cg.add_define("USE_LD2410S_THRESHOLDS")
        cg.add_define("USE_LD2410S_VERSION")
        cg.add_define("USE_LD2410S_WAKE_UP_EXTENSION")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + [
        "text_sensor",
        "binary_sensor",
        "sensor",
        "select",
    ]
