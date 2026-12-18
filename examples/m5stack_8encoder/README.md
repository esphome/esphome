# Dial 8Encoder virtual lights

Paste builder.yaml into ESPHome Builder (2026.11.3 or newer) and flash by USB.
Connect Unit 8Encoder to Dial V1.1 PORT.A. Connect your phone to Dial-8Encoder Setup,
no password required, and open http://192.168.4.1 to configure Wi-Fi.
No API key or Home Assistant action permission is needed.

The device exposes eight dimmable light entities named CH1 through CH8 through its native API.
These are virtual lights; the Unit's physical RGB LEDs are not driven.
SW=0 forces all lights off and ignores rotary/button input, including brightness changes.
SW=1 turns all eight on at their remembered brightness (50% for a zero/uninitialized brightness).
Each encoder changes its channel by one percent per hardware count; pressing toggles that channel.
Turning a knob while its channel is off turns it on at the adjusted brightness.
Home Assistant brightness changes are used as the starting point for the next knob movement.
Turning a light on from HA while SW=0 is immediately reverted to off.
The API is unencrypted and OTA has no password in this onboarding example.

The shared channel.yaml package defines each channel once; the factory configuration instantiates it eight times.
The switch is sampled before the encoder and button inputs in each driver pass. A failed read sets a communication
warning and leaves the last state unchanged. This virtual-light example is not a safety interlock.
