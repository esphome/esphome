"""Run the --factory signing check and report which heavy modules loaded.

Executed as a subprocess by test_lazy_imports.py: heavy module names come
in on argv, the ones found in sys.modules afterwards go out on stdout.
The check reads the esp32 signing options through esphome.signed_ota; if
someone moves it back into the esp32 package, this reports the leak.
"""

import sys

from _leak_report import print_leaked_modules

from esphome.cli.ota_upload import check_build_signs_the_app
from esphome.core import EsphomeError

check_build_signs_the_app({})
try:
    check_build_signs_the_app(
        {
            "esp32": {
                "framework": {
                    "advanced": {
                        "signed_ota_verification": {"signing_scheme": "rsa3072"}
                    }
                }
            }
        }
    )
except EsphomeError:
    pass
else:
    # Fail loudly if the check stopped doing its work; otherwise an empty
    # leak list could just mean nothing ran.
    sys.exit("an externally signed config was not refused")

print_leaked_modules()
