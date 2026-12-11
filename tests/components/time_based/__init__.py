from esphome.loader import FileResource
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The cover lives in the cover subpackage, which the harness does not load
    manifest.dependencies = manifest.dependencies + ["cover"]
    manifest.resources = manifest.resources + [
        FileResource("esphome.components.time_based.cover", name)
        for name in ("time_based_cover.cpp", "time_based_cover.h")
    ]
