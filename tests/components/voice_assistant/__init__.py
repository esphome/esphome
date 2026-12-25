"""Build what the state machine test needs: the media player that plays the responses."""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = [*manifest.dependencies, "media_player"]
