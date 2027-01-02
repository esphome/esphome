from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests build a software bus and a three-wire device in C++, which no configuration asks for
    add_defines_to_code(manifest, "USE_SPI_SOFTWARE", "USE_SPI_THREE_WIRE")
