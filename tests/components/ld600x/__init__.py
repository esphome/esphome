import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = manifest.dependencies + ["select", "text_sensor"]

    async def to_code_testing(config: ConfigType) -> None:
        # The hub components size these through cg.slot_counter; the gtests build
        # the base without a hub, so give it the largest model dimensions so that
        # every size-gated branch of the base is compiled here.
        cg.add_define("LD600X_MAX_TARGETS", 3)
        cg.add_define("LD600X_AREA_KINDS", 3)
        # Codegen emits these only when the area select or OTA version text sensor
        # restores; count those platforms so USE_SELECT and USE_TEXT_SENSOR are set.
        CORE.platform_counts["select"] += 1
        CORE.platform_counts["text_sensor"] += 1
        cg.add_define("USE_LD600X_VERSION_PREFERENCES")
        cg.add_define("USE_LD600X_AREA_ID_PREFERENCES")

    manifest.to_code = to_code_testing
