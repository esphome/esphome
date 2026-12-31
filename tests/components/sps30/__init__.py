"""Build the sps30 C++ tests with a log listener, so they can check what is logged."""

from esphome.components.logger import request_log_listener
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        request_log_listener()

    manifest.to_code = to_code
