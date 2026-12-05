from tests.testing_helpers import ComponentManifestOverride, add_defines_to_code


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The slot search is built on ESP8266, RP2 and ESP32 RTC storage; the host tests drive it directly
    add_defines_to_code(manifest, "USE_PREFERENCE_SLOT_SEARCH")
