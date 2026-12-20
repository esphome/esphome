"""Build what the state machine test needs.

The media player plays the responses. micro_wake_word is there for its header, which is empty
off the ESP32; the test supplies its own stand-in for the detector.
"""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = [
        *manifest.dependencies,
        "media_player",
        "micro_wake_word",
    ]
