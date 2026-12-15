# ESPHome Builder quick start

Paste builder.yaml into a new ESPHome Builder device and change the eight light entity IDs.
Use ESPHome 2026.11.3 or newer. Connect Unit 8Encoder to Dial V1.1 PORT.A.
Flash by USB the first time. Connect your phone to "Dial-8Encoder Setup" (password "dial8encoder",
or the ap_password you selected). Open http://192.168.4.1 if the captive portal does not appear.
Select your 2.4 GHz Wi-Fi and save its password. The device stores the credentials across restarts.

The native API has no encryption key in this example, and ESPHome OTA has no password.
Home Assistant can add the device without an API key. Enable "Allow the device to perform Home Assistant actions"
in the ESPHome integration options to control the existing light.ch1 through light.ch8 entities.
The device creates no virtual lights or dashboard. Brightness starts at 50 percent; SW controls all channels.
