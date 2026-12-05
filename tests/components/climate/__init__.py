from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Platforms such as pid and climate_ir restore unconditionally; new_climate() emits it in real builds
    add_defines_to_code(manifest, "USE_CLIMATE_PREFERENCES")
