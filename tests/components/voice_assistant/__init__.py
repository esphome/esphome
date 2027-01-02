"""Build what the state machine test needs: the media player that plays the responses, and the
micro_wake_word header that the wake word audio build includes."""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = [*manifest.dependencies, "media_player", "micro_wake_word"]
