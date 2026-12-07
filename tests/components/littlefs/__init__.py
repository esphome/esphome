from esphome.components.littlefs import add_library
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests run littlefs on a disk of their own, and need the littlefs library.
    manifest.dependencies = manifest.dependencies + ["filesystem", "storage"]

    async def to_code_testing(config: ConfigType) -> None:
        add_library()

    manifest.to_code = to_code_testing
