"""The esp32 component's 'framework: advanced: signed_ota_verification:' options.

The esp32 component imports the option names from here, and the upload reads
the signing mode through signed_ota_signing() without loading the esp32
package. Keep this module free of heavy imports: both sides load it.
"""

from __future__ import annotations

from esphome.const import CONF_ADVANCED, CONF_FRAMEWORK, PLATFORM_ESP32
from esphome.enum import StrEnum
from esphome.types import ConfigType

CONF_SIGNED_OTA_VERIFICATION = "signed_ota_verification"
CONF_SIGNING_KEY = "signing_key"
CONF_VERIFICATION_KEYS = "verification_keys"


class SignedOtaSigning(StrEnum):
    """How a config that verifies OTA images has them signed outside the build."""

    EXTERNAL = "external"
    # verification_keys: the device also verifies a bootloader OTA
    EXTERNAL_MULTI_KEY = "external_multi_key"


def signed_ota_signing(config: ConfigType) -> SignedOtaSigning | None:
    """Return how OTA images are signed outside the build for a validated config;
    None when they are not verified or the build signs them."""
    advanced = (
        config.get(PLATFORM_ESP32, {}).get(CONF_FRAMEWORK, {}).get(CONF_ADVANCED, {})
    )
    signed_ota = advanced.get(CONF_SIGNED_OTA_VERIFICATION)
    if signed_ota is None or CONF_SIGNING_KEY in signed_ota:
        return None
    if CONF_VERIFICATION_KEYS in signed_ota:
        return SignedOtaSigning.EXTERNAL_MULTI_KEY
    return SignedOtaSigning.EXTERNAL
