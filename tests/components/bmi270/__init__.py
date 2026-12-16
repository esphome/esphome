import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # The upload test sends both config files; motion.py, which picks one, is not run here
        cg.add_define("USE_BMI270_LEGACY_CONFIG")
        cg.add_define("USE_BMI270_STANDARD_CONFIG")
        # The update test reads INT_STATUS_0 with and without the BMM150 burst in front
        cg.add_define("USE_BMI270_BMM150")
        cg.add_define("USE_BMI270_FEATURE_STATUS")
        # The tap test reports taps from INT_STATUS_0 and ORIENT_ACT
        cg.add_define("USE_MOTION_TAP")
        cg.add_define("USE_MOTION_TRIPLE_TAP")

    manifest.to_code = to_code_testing
    # bmi270 declares i2c on its motion platform, which the harness does not walk
    manifest.dependencies = manifest.dependencies + ["i2c", "motion"]
