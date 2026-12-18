from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Platforms such as apc_proteous restore unconditionally; new_cover() emits it in real builds
    add_defines_to_code(manifest, "USE_COVER_PREFERENCES")
