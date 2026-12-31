import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = manifest.dependencies + ["light"]

    manifest.resources = [
        resource
        for resource in manifest.resources
        if resource.resource
        in {"zigbee_converters.cpp", "zigbee_converters.h", "zigbee_event_order.h"}
    ]

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_ZIGBEE")
        cg.add_define("USE_LIGHT")
        cg.add_define("USE_LIGHT_BRIGHTNESS")

    manifest.to_code = to_code_testing
