"""Copy the startup helper and build Speaker as the speaker_source tests do."""

from pathlib import Path

import esphome.codegen as cg
from esphome.loader import FileResource
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

# speaker_source tests build Speaker with USE_ESP32; a shared test binary needs one layout
FREERTOS_DOUBLE = Path(__file__).parent.parent / "speaker_source" / "__sdk"


def override_manifest(manifest: ComponentManifestOverride) -> None:
    """Copy the startup helper without loading the ESP32 media player."""
    manifest.add_resources(
        FileResource("esphome.components.speaker", "media_player/playback_start.h"),
        FileResource("esphome.components.speaker", "media_player/audio_pipeline.h"),
        FileResource("esphome.components.speaker", "media_player/audio_pipeline.cpp"),
    )

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(f"-I{FREERTOS_DOUBLE}")

    manifest.to_code = to_code_testing
