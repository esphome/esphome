from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # USE_UART_RX_SINK compiles the sink path that a uart bridge attaches to.
    add_defines_to_code(manifest, "USE_UART_RX_SINK")
