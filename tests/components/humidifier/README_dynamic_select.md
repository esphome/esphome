# Dynamic select regression (host)

From the ESPHome repository root, using the project's ESPHome Python environment:

```sh
python -m esphome compile tests/components/humidifier/linked_dynamic_select.host.yaml
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 \
  tests/components/humidifier/.esphome/build/linked-dynamic-select/.pioenvs/linked-dynamic-select/program
```

The fixture builds with ASan and UBSan, grows the actual select's options, publishes the new index while traits mismatch, shrinks the list, triggers synchronization through power, and verifies that the mode becomes unknown, power is retained, and a valid mode recovers. It exits successfully only after `DYNAMIC_SELECT_PASS`. Leak checking is disabled because the host fixture exits directly during startup.

This protects the humidifier adapter, not every ESPHome select consumer. `Select::current_option()` in `select.h` also directly indexes the active index and can be unsafe if arbitrary code mutates traits without updating the select state. `homeassistant/select` maintains its index or clears its state when it changes its own options; other select consumers and externally mutated traits require separate review.
