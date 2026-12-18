# Sofucor RF protocol

This branch adds the Sofucor RF protocol from
[juanboro/esphome](https://github.com/juanboro/esphome/tree/remote_sofucor_fan).
It replaces the entire `remote_base` component, so use it with an ESPHome version
compatible with the `dev` revision on which this branch is based.

```yaml
external_components:
  - source: github://ckuethe/esphome@remote_sofucor_fan
    components: [remote_base]

remote_receiver:
  pin: GPIO4
  dump: sofucor
  idle: 6ms

remote_transmitter:
  pin: GPIO5
  carrier_duty_percent: 100%

button:
  - platform: template
    name: Fan command
    on_press:
      - remote_transmitter.transmit_sofucor:
          address: 0x1234
          command: 0x56
```

Use an RF receiver and transmitter compatible with your remote's frequency and
modulation. Adjust the GPIO pins for your hardware. Press each remote button and
read its address and command from the ESPHome logs; the values above are only
examples. `on_sofucor` triggers and `remote_receiver` binary sensors also support
the protocol. This does not create a fan entity or track the fan's state.
