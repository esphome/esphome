from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests use only the host-safe headers, and gray4_canvas.h needs the display color helpers
    manifest.dependencies = manifest.dependencies + ["display"]
