# M5Stack Unit 8Encoder tests

`test.esp32-idf.yaml` builds all eight encoder sensors, all eight buttons, and the slide switch.
`test_config.py` checks channel limits, count limits, initial values, and button/switch configuration.
`test_encoder.cpp` covers saturation, reverse movement, rollover, and recovery baselines.

Hardware acceptance is still required before proposing the component upstream. Connect the unit to an I2C bus,
check address 0x41, rotate all channels, test press/release and both switch positions, and disconnect/reconnect
the unit while observing logs and entities. Test the Home Assistant actions with existing dimmable light entities.
