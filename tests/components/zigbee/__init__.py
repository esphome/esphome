import esphome.codegen as cg
from esphome.components.light import enable_caller_id, enable_publish_reason
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = manifest.dependencies + ["light"]

    manifest.resources = [
        resource
        for resource in manifest.resources
        if resource.resource
        in {
            "zigbee_converters.cpp",
            "zigbee_converters.h",
            "zigbee_event_order.h",
            "zigbee_transition_samples.h",
        }
    ]

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_ZIGBEE")
        cg.add_define("USE_LIGHT")
        cg.add_define("USE_LIGHT_BRIGHTNESS")
        enable_caller_id()
        enable_publish_reason()
        cg.add_define("USE_LIGHT_TRANSITION_PUBLISH_INTERVAL")

    manifest.to_code = to_code_testing
