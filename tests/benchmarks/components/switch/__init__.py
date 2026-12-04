from pathlib import Path

from tests.testing_helpers import ComponentManifestOverride, add_define_with_own_sources


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.enable_codegen()
    # bench_switch.cpp stands in for the generated switch_state_dispatch()
    add_define_with_own_sources(
        manifest, Path(__file__).parent, "USE_SWITCH_STATE_DISPATCH"
    )
