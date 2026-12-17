# Dial V1.1 + Unit 8Angle

Use ESPHome Device Builder 2026.11.3 or newer. Paste `builder.yaml` into a new device configuration.
No Wi-Fi secrets or API encryption key are required.

1. Connect Unit 8Angle to the Dial red Port A: SDA GPIO13, SCL GPIO15, 5 V, GND.
2. Compile the configuration and install by USB for the first flash.
3. Connect a phone to the open **8Angle Setup** Wi-Fi network. If the portal does not open, visit
   `http://192.168.4.1` and enter the home network credentials. The portal saves them on the Dial.
4. Add the Dial through the Home Assistant ESPHome integration. If discovery does not appear, enter its IP address.
5. Add the eight light entities to a dashboard. `home-assistant-card.yaml` uses a grid with eight columns;
   replace the example entity IDs with the actual IDs assigned by Home Assistant.

SW=0 forces all eight virtual lights off, including attempts to turn them on through Home Assistant.
Turning knobs while off does not update their brightness. SW=1 reads all current positions and then each knob
controls its corresponding CH1–CH8 entity. A position of zero means off. Brightness is rounded to 0–100%, increasing clockwise and decreasing counterclockwise.
While SW=1, remote changes last until that knob's percentage changes or the switch is cycled.
The Unit's physical RGB LEDs are not driven. The Dial screen is not configured in this minimal package.
The native API and setup AP are intentionally configured without passwords as requested.

Home Assistant stores light brightness on its native 0–255 scale and displays a percentage. Card layouts are
owned by Home Assistant and are not created automatically by the firmware.

This branch is for evaluation. Compilation and software tests do not replace testing the physical Dial and Unit.
Upstream review: esphome/esphome#24382 and esphome/esphome.io#8480.
