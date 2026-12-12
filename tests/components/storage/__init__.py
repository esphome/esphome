from esphome.components.storage import request_lock
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The tests run with the lock, so the recursive mutex is used and calls from other threads can be tested.

    async def to_code_testing(config: ConfigType) -> None:
        request_lock()

    manifest.to_code = to_code_testing
