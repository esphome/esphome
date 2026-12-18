# M5Stack Unit 8Encoder tests

`test.esp32-idf.yaml` builds all eight encoder sensors, all eight buttons, and the slide switch.
`test_m5stack_8encoder_config.py` checks channel limits, count limits, initial values, and duplicate inputs per hub.
`test_encoder.cpp` covers saturation, reverse movement, rollover, and recovery baselines.
It belongs directly in the component test directory so the C++ test runner discovers it.

The user verified normal operation on a replacement Unit 8Encoder; the original CH5 button fault was hardware-related.
The subsequent standards-review changes have been compiled and tested in software, but not reflashed on that hardware.
Before proposing the component upstream, test this revision on a real board: rotate and press all eight channels,
check both switch positions, restart with the switch in each position, and disconnect/reconnect the I2C device.
For the factory example, verify all eight local virtual lights in Home Assistant, including switch-off priority.
A failed switch read retains the last state; this example is not a safety interlock.
