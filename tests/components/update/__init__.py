from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The callback list only compiles with the define on_update_available emits
    add_defines_to_code(manifest, "USE_UPDATE_AVAILABLE_CALLBACK")
