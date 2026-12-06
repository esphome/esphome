from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The entity sources only compile with the defines the real platforms emit
    add_defines_to_code(
        manifest,
        "USE_DATETIME_DATE",
        "USE_DATETIME_TIME",
        "USE_DATETIME_DATETIME",
    )
