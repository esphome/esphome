from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests use only gray4_canvas.h, which needs the display color helpers
    manifest.dependencies = manifest.dependencies + ["display"]
