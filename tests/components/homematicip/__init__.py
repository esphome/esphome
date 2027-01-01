import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = [*manifest.dependencies, "switch"]

    async def to_code_testing(config: object) -> None:
        cg.add_define("HOMEMATICIP_DEVICE_COUNT", 9)
        cg.add_define("USE_HOMEMATICIP_SETTINGS")
        cg.add_define("USE_HOMEMATICIP_LEVELS")
        cg.add_define("USE_HOMEMATICIP_ROUTER")
        cg.add_define("USE_HOMEMATICIP_BUTTON_PUBLISHER")
        cg.add_define("USE_HOMEMATICIP_CONTACT_PUBLISHER")
        cg.add_define("USE_HOMEMATICIP_SLEEPING")
        cg.add_define("USE_HOMEMATICIP_CUSTOM")
        cg.add_define("USE_HOMEMATICIP_UNPAIR")
        cg.add_define("USE_SWITCH")

    manifest.to_code = to_code_testing
