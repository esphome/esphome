from pathlib import Path

from tests.testing_helpers import ComponentManifestOverride, add_define_with_own_sources


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.enable_codegen()
    # bench_button.cpp stands in for the generated button_press_dispatch()
    add_define_with_own_sources(
        manifest, Path(__file__).parent, "USE_BUTTON_PRESS_DISPATCH"
    )
