import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        cg.add_define("USE_TIME")
        cg.add_define("USE_TEXT")
        cg.add_define("USE_SWITCH")
        cg.add_define("USE_DATETIME_TIME")
        cg.add_define("USE_NUMBER")
        cg.add_define("USE_BECA_BHT002_TEXT")
        cg.add_define("USE_BECA_BHT002_SWITCH")
        cg.add_define("USE_BECA_BHT002_DATETIME")
        cg.add_define("USE_BECA_BHT002_NUMBER")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + [
        "climate",
        "tuya",
        "time",
        "text",
        "switch",
        "datetime",
        "number",
    ]
