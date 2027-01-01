import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests attach hand-built entities, so no slot is ever requested by codegen
    async def to_code_testing(config):
        cg.add_define("TOPTRONIC_SENSOR_COUNT", 16)
        cg.add_define("TOPTRONIC_INPUT_COUNT", 16)

    # A MULTI_CONF component gets no entry in the host build, so its to_code would never run
    manifest.multi_conf = False
    manifest.to_code = to_code_testing
