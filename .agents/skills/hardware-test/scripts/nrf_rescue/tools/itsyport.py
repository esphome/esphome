"""itsyport.py [app|boot|any]: print the port and mode of the board with USB serial number NRF_SER; exit 1 if absent.

The Adafruit bootloader (VID 0x239A) keeps the app's USB serial number, so one number finds the board in both modes.
"""

import os
import sys

from serial.tools import list_ports


def find(want: str = "any") -> tuple[str | None, str]:
    ser = os.environ["NRF_SER"]
    for p in list_ports.comports():
        if p.serial_number != ser:
            continue
        mode = "boot" if p.vid == 0x239A else "app"
        if want in ("any", mode):
            return p.device, mode
    return None, "absent"


if __name__ == "__main__":
    dev, mode = find(sys.argv[1] if len(sys.argv) > 1 else "any")
    if dev is None:
        sys.exit(1)
    print(dev, mode)
