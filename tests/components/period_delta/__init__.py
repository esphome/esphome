import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config):
        # The time component's own to_code is suppressed, so its defines are added here.
        cg.add_define("USE_TIME")
        cg.add_define("USE_TIME_TIMEZONE")
        # The restore tests need the preferences that restore: true compiles in
        cg.add_define("USE_PERIOD_DELTA_PREFERENCES")

    manifest.to_code = to_code
    manifest.dependencies = manifest.dependencies + ["time"]
