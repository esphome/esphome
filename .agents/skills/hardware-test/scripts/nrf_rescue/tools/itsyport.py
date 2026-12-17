"""itsyport.py [app|boot|any]: print the port and mode of the board with USB serial number NRF_SER; exit 1 if absent.

The Adafruit bootloader keeps the app's USB serial number, so one number finds the board in both modes. The bootloader
is told apart by its USB VID (NRF_BOOT_VID, hex, default 239A; set it for a bootloader with another VID).
"""

import os
import sys

from serial.tools import list_ports


def find(want: str = "any") -> tuple[str | None, str]:
    ser = os.environ["NRF_SER"]
    boot_vid = int(os.environ.get("NRF_BOOT_VID", "239A"), 16)
    for p in list_ports.comports():
        if p.serial_number != ser:
            continue
        mode = "boot" if p.vid == boot_vid else "app"
        if want in ("any", mode):
            return p.device, mode
    return None, "absent"


if __name__ == "__main__":
    dev, mode = find(sys.argv[1] if len(sys.argv) > 1 else "any")
    if dev is None:
        sys.exit(1)
    print(dev, mode)
