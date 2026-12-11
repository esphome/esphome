"""Run the production voice assistant on the host, with API clients on loopback sockets."""

from contextlib import AbstractContextManager, nullcontext
from dataclasses import dataclass
from pathlib import Path

import esphome.codegen as cg
from esphome.components import voice_assistant
import esphome.config_validation as cv
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE
from esphome.loader import FileResource
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

TESTS_DIR = Path(__file__).parent
RING_BUFFER_TESTS_DIR = TESTS_DIR.parent / "ring_buffer"
COMPONENT_DIR = Path(voice_assistant.__file__).parent


@dataclass(frozen=True, order=True)
class CopiedFile(FileResource):
    """A file copied into the build from wherever it is."""

    source_path: Path

    def path(self) -> AbstractContextManager[Path]:
        return nullcontext(self.source_path)


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["api", "media_player", "microphone"]
    manifest.auto_load = []
    manifest.config_schema = cv.Schema({})
    manifest.resources = [
        *(
            resource
            for resource in manifest.resources
            if resource.resource not in ("voice_assistant.cpp", "voice_assistant.h")
        ),
        # voice_assistant.cpp needs the ESP32-only ring buffer, so the test includes it in its own
        # translation unit, next to that ring buffer. Under this name the build does not compile it.
        CopiedFile(
            manifest.package,
            "voice_assistant.cpp.inc",
            COMPONENT_DIR / "voice_assistant.cpp",
        ),
        # voice_assistant.h names classes of that ring buffer, and the api sources include it in
        # the host build. A header in its place declares them first.
        CopiedFile(
            manifest.package,
            "voice_assistant.h.inc",
            COMPONENT_DIR / "voice_assistant.h",
        ),
        CopiedFile(
            manifest.package,
            "voice_assistant.h",
            TESTS_DIR / "__sdk" / "voice_assistant_host.h",
        ),
        # The FreeRTOS ring buffer double of the ring_buffer tests
        *(
            CopiedFile(
                "ring_buffer",
                f"__sdk/freertos/{name}",
                RING_BUFFER_TESTS_DIR / "__sdk" / "freertos" / name,
            )
            for name in ("FreeRTOS.h", "ringbuf.h")
        ),
    ]

    async def to_code_testing(config: ConfigType) -> None:
        # The api sources only handle voice assistant messages with this
        cg.add_define("USE_VOICE_ASSISTANT")
        cg.add_define("USE_MEDIA_PLAYER")
        cg.add_build_flag(f"-I{CORE.relative_src_path('voice_assistant', '__sdk')}")
        cg.add_build_flag(f"-I{CORE.relative_src_path('ring_buffer', '__sdk')}")
        # The ring_buffer tests compile ring_buffer.cpp themselves; without them this test does
        if not any(
            Path(path) == RING_BUFFER_TESTS_DIR
            for path in CORE.config[CONF_ESPHOME][CONF_INCLUDES]
        ):
            cg.add_define("VOICE_ASSISTANT_TEST_COMPILES_RING_BUFFER")

    manifest.to_code = to_code_testing
