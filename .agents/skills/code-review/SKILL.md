---
name: code-review
description: Review guidance for ESPHome pull requests. Use this when reviewing a pull request that changes ESPHome Python, C++, or component code, to check it against the project's coding conventions, embedded-systems memory rules, testing requirements, and breaking-change policy.
---

# Reviewing ESPHome pull requests

ESPHome parses YAML into C++ firmware for memory-constrained microcontrollers
(ESP32, ESP8266, RP2040, LibreTiny). Review changes with that in mind: RAM and
flash are scarce, and code runs unattended for months.

`AGENTS.md` in the repository root is the contributor guide, and the skills it
lists (`component-codegen`, `config-validation`, `automations`,
`embedded-memory`, `component-tests`, `breaking-changes`) hold the detail. They
are the authority when they disagree with this summary. The developer
documentation at https://developers.esphome.io explains the component lifecycle
and the reasoning behind these rules. This skill lists the concrete things worth
flagging in a review; read the matching skill for the detail behind any item.

Findings that block are the ones the diff introduces or changes. A real bug you notice in pre-existing code
the PR does not change, or inside a library, is still worth reporting, marked as pre-existing and not
blocking. Do not ask for drive-by cleanup of pre-existing code the PR did not touch.

For error paths that fail without telling the user (early returns, swallowed
errors, ignored results), the `silent-failure-review` skill has its own checklist.

For `mipi_spi`, `mipi_rgb` or `mipi_dsi` driver PRs, also load the `mipi-display-review` skill.

## Scope: shared code does not ride a component PR

Check the file list first. A PR titled for one component (`[ld2450] ...`) must
not also change code other components build on: `esphome/core/`, the entity
platform components (`esphome/components/sensor/`, `esphome/components/text_sensor/`
including its `filter.*`, `binary_sensor/`, `number/`, ...), the buses
(`esphome/components/{i2c,spi,uart}/`), `network/`, `socket/`, the shared
constants (`esphome/components/const/`, `esphome/const.py`),
`esphome/automation.py`, `esphome/cpp_generator.py` or `esphome/config_validation.py`.
Flag it and ask for the shared change to move into its own PR, which lands first
and is reviewed by that code's owners; the component PR then builds on it. This
holds even when the shared change is small or only the component uses it today.
The exception is a shared change that must update several components in the same
PR so none of them breaks in between (a `[core]` or `[components]` PR that adds a
helper and moves its callers at once).

Not shared code: the component's own platform files (`esphome/components/<c>/sensor.py`,
`text_sensor/__init__.py`, ...), its new `USE_*` lines in `esphome/core/defines.h`,
and its `CODEOWNERS` entry. Another ordinary component the change needs (for example
`esp32_ble_server` under `improv_ble`) is not shared code either, nor is a codegen helper that only this
PR uses.

## YAML language freeze

Until configurations move to yaml.rocks (esphome/backlog#201), flag any PR that adds to the YAML language: a new tag
in `esphome/yaml_util.py`, new behaviour in the `packages` or `substitutions` components (a new entry in the Jinja
`SAFE_GLOBALS` in `substitutions/jinja.py`, or a custom Jinja filter, counts), or new merge, override or remove
semantics (`esphome/config_helpers.py`, `!extend`, `!remove`). Bug fixes to the existing features are fine. This
covers how YAML files are read, included and combined, not a component's own configuration options.

## Memory and embedded constraints (highest value)

Heap allocation after `setup()` is treated as a reliability bug, not a
performance nit, because it fragments a small shared heap. Flag:

- New heap allocation on a hot path or after setup that could be avoided.
- `std::vector` where the size is known at compile time (use `std::array`, or
  `StaticVector<T, N>` when a `push_back` API is needed) or fixed at runtime
  init (use `FixedVector<T>`).
- Listener / child-entity registration lists stored as `std::vector`; these have
  a compile-time-known count and should use `cg.slot_list()` plus
  `SLOT_LIST` (or `cg.slot_counter()` plus `StaticVector`).
- `std::vector<uint8_t>` for a byte buffer that never grows: prefer
  `std::unique_ptr<uint8_t[]>` or `std::array`.
- `std::map` / `std::set` / `std::unordered_map` for small datasets (1-16
  elements): a `std::vector` of a small struct with linear search is lighter.
- `std::deque` anywhere: it allocates 512-byte blocks and should be avoided.
- `std::string` storing a value set once from config: prefer `StringRef` (the
  literal already lives in flash).
- `std::string` / `std::to_string` / string-returning helpers on hot paths where
  a buffer or view API exists.
- A `set_timeout` / `set_interval` / `defer` lambda whose captures exceed 12
  bytes on 32-bit (e.g. `this` plus three 4-byte values), are not trivially
  copyable (a `std::string`, a `std::function`) or hold a `double` or 64-bit
  integer: it is then moved into a heap box each time it is scheduled. Flag it
  on retries, re-armed timeouts and hot-path `defer`; a `set_interval` set up
  once in `setup()` is a single allocation. `[this]` plus two 4-byte values, or
  plus a member function pointer, fits.
- An `ESPPreferenceObject` member that only some configs create (behind `restore: true`, `restore_value` or a
  restore mode) without `#ifdef USE_<NAME>_PREFERENCES` around the member and its `make_entity_preference()`,
  `load()` and `save()` calls, with `to_code` adding the define on the same condition, `defines.h` listing it,
  and a restoring C++ unit test adding it in its `override_manifest`. Entity platforms pass `preferences=` to
  `register_<x>()` / `new_<x>()` instead: check that a platform that never restores passes `False`. Each member
  costs 8 bytes in every build that never restores.

## C++ conventions

- Include what you use: a file referencing a symbol must include the header that
  declares it, even if it currently arrives transitively. New or changed uses of
  a symbol need the matching include.
- Prefix all member access with `this->`.
- Naming: `lower_snake_case` for functions/methods/variables, `UpperCamelCase`
  for classes/structs/enums, `UPPER_SNAKE_CASE` for namespace-scope constants,
  trailing underscore on protected/private fields.
- `enum class` values must be prefixed with the enum name in `UPPER_SNAKE_CASE`
  (e.g. `UARTFlushResult::UART_FLUSH_RESULT_SUCCESS`). Bare names like `SUCCESS`,
  `FAIL`, or `OK` collide with SDK macros on some platforms and break the build.
- Prefer `const`/`enum` over `#define`; `#define` is only for conditional
  compilation and code-generation sizes.
- Never call `millis()` in a `loop()` body; use
  `App.get_loop_component_start_time()`. A rate-limit gate below ~16 ms (the loop
  period) does nothing.
- Pick the timing primitive by cadence: gated `loop()` under 250 ms,
  `set_interval` at 500 ms and above.
- Do not override a base method to return the value it already returns (e.g.
  `get_setup_priority()` returning `setup_priority::DATA`).
- Wrap string literals passed as printf `%s` args in `LOG_STR_LITERAL()`.
- Required, invariant dependencies should be constructor parameters, not setters.
- Almost everything, including `setup()`, `loop()` and every entity, runs only on the main loop and is not
  thread-safe. Tasks and network callbacks reach the loop through the scheduler (`defer()`, `set_timeout()`); RP2's
  lwIP callbacks run in a low-priority interrupt the scheduler supports. Hardware interrupt handlers (ISRs) use
  `enable_loop_soon_any_context()`. Nothing calls a component's `setup()` or `loop()` from outside the loop. Options
  such as a fan's preset modes are usually set at setup, and any later change also happens on the loop. web_server's
  handlers, which run outside the loop on every platform, fill a `*Call` (only reading the entity, which is accepted)
  and defer `call.perform()`. Do not ask for locks or revalidation against an entity changing under a pending call,
  from another task or a callback inside `perform()`; the one exception is a call's stored index into options a
  runtime setter can replace, which the call checks before `perform()` applies it.
- Callback registration methods must be templated (`template<typename F>`), not
  typed as `std::function`, so lightweight forwarders avoid a heap allocation.
- No new listener interfaces (a base class with a virtual `on_*` method), and no new
  subscribers to the old ones. Subscribers go in a `StaticCallbackManager` sized by
  `cg.slot_counter()` and register with `bind_method<&MyComponent::on_x_>(this)`. A base
  class inside `#if` is the usual sign of the old pattern.
- A lambda that only forwards its arguments to a method (`[this](StringRef a, int b) {
  this->on_x_(a, b); }`) repeats the hub's signature and breaks when it changes; it should
  be `bind_method<&MyComponent::on_x_>(this)`.
- New registration names follow `add_<kind>_callback()` in C++ and
  `<component>.request_<kind>_listener()` in Python, without a component prefix.
- Two-space indent, `using` over `typedef`, wrap at 120 columns.

## Use the existing helper

New components often hand-write code a helper already covers. Ask for the
helper; `AGENTS.md` section 4 and the `component-codegen` skill have the detail.

| Seen in the PR | Ask for |
| --- | --- |
| `if (this->x_sensor_ != nullptr) this->x_sensor_->publish_state(v);` | `PUBLISH_STATE(this->x_sensor_, v);` (`esphome/core/entity_base.h`) |
| set warning / `return` / clear warning around a bus result | `if (!this->status_comm_result(ok)) return;` |
| set warning / `return` around an earlier step of a multi-step poll | `if (!this->status_comm_check(ok)) return;` |
| warning set, but no `status_comm_result` or `status_clear_warning` on the success path | the last step uses `status_comm_result(ok)`, or the warning never clears; check early returns too ("device off", a failure that only publishes `NAN`) |
| hand-written `set_x_sensor()` plus `x_sensor_` member | `SUB_SENSOR(x)`, `SUB_BINARY_SENSOR`, `SUB_TEXT_SENSOR`, `SUB_SWITCH`, ... |
| `if CONF_X in config: s = await sensor.new_sensor(config[CONF_X])` plus setter | `sensors = sensor.sub_sensors(config, hub=hub)` then `await sensors(CONF_X)` (calls `hub.set_x_sensor`) |
| hand-written `{"a": MyEnum.MY_ENUM_A, ...}` dict | `MyEnum.options("a", "b", prefix="MY_ENUM_")` |
| loops on `available()` / `read_byte()` | UART `read_available(on_byte)`, `discard_available()`, `LineReader<N>`, `FrameReader<N, HEADER...>`, `LengthFrameReader<N, FrameFormat<...>...>` |
| hand-rolled CRC, checksum or bit loop | `crc8`, `crc16`, `xor_bytes`, `sum16_bytes`, `encode_uint16`, ... (`esphome/core/helpers.h`) |
| integer split into buffer bytes by hand (`buf[0] = v >> 8; buf[1] = v;`) | `put_be16`/`24`/`32`, `put_le16`, `put_le32` (`esphome/core/helpers.h`) |
| bare `mark_failed()`, or `ESP_LOGE` then `mark_failed()` | `this->mark_failed(LOG_STR("reason"))` or `LOG_STR(ESP_LOG_MSG_COMM_FAIL)` |
| button/switch/number/select/text C++ class that only calls the hub | `ApplyButton`, `ApplySwitch`, `ApplyNumber`, `ApplySelect`, `ApplyText` with `apply=` |
| action or condition class that only forwards to the parent | `register_apply_action` / `register_apply_condition` |
| enum-to-string `switch` returning literals | `PROGMEM_STRING_TABLE` with `get_log_str` / `get_progmem_str` |
| `if (x := config.get(CONF_X)) is not None: cg.add(var.set_x(x))` | `cg.add_optional(var.set_x, config.get(CONF_X))`, when the setter takes the value unchanged |
| `x = (x & ~mask) \| (on ? mask : 0)` or a bit-reversal loop | `assign_bits(x, mask, on)`, `reverse_bits(x)` (`esphome/core/helpers.h`) |
| `x < lo ? lo : (x > hi ? hi : x)` | `std::clamp(x, lo, hi)` |
| I2C read, mask, write by hand; private 16-bit register byte helpers | `update_register`, `update_register16`, `read_byte_reg16`, `write_byte_reg16` |
| custom validator that checks which keys are set, or one schema with model checks | `cv.has_exactly_one_key`, `cv.has_at_most_one_key`, `cv.Inclusive`/`cv.Exclusive`, `cv.typed_schema` per model |
| validator that turns a time period into one of a few allowed values | `cv.time_period_enum({10: Rate.RATE_10MS, ...})` (`unit="us"` for microseconds) |
| `unit_of_measurement=`, `device_class=` and `state_class=` written out in `sensor_schema` | `sensor.sensor_schema(kind=sensor.TEMPERATURE)` (or another preset), plus only what it leaves unset (`state_class=` and `accuracy_decimals=` may override) |
| `pin->setup(); pin->digital_write(level);`, often inside `if (pin != nullptr)` | `setup_output_pin(pin, level)` (`esphome/core/gpio_pin.h`), null-safe |
| write level, `delayMicroseconds(n)`, write the opposite level | `pulse_pin(pin, level, n)`; width 0 for back-to-back writes |
| reset pin setup, then low, `delay`, high, `delay` | `pulse_reset(pin, {.high_before_ms = ..., .low_ms = ..., .high_after_ms = ...})`, null-safe |
| `if (cond) this->high_freq_.start(); else this->high_freq_.stop();` | `this->high_freq_.set(cond)` |
| `b >> 4`, `b & 0x0F`, `(hi << 4) \| lo` for 4-bit fields and 12-bit values | `high_nibble`, `low_nibble`, `encode_uint12` (`esphome/core/helpers.h`) |
| `#ifdef USE_ESP8266` around appending a flash string to a buffer | `buf_append_str(buf, size, pos, "...")` / `buf_append_str_p` on every platform |
| `remote_base` protocol whose data is plain fields, with hand-written binary sensor and action registration | `register_simple_protocol(name, protocol, schema, *fields)` |
| buffer sized from the config and allocated in `setup()` | `cg.static_buffer` (`component-codegen` skill) |
| hub keeping a list of child objects that each take a value, or per-child listener classes | `cg.HubFunction` publishers (`component-codegen` skill) |
| `fv.full_config.get()` or `CORE.config` read of another component's keys (`[CONF_LOGGER][CONF_HARDWARE_UART]`) | that component's helper, or a new one added to it: `logger.serial_hardware_uart()` / `logger.configured_hardware_uart()` in final validation, `network.configured_interfaces()` / `debug_scheduler_enabled()` in `to_code`; hardware is claimed through its owner (`use_timer1()`, `zephyr_claim_cdc_acm()`), and `socket.consume_sockets()` adds up a count |


## Cleanups automated reviews keep missing

Multi-pass cleanup reviews of contributor PRs find these again and again, and single-pass reviews
almost never flag them. Look for each one explicitly; the matching `AGENTS.md` section 4 entry has the
detail.

- **Copies within the PR** (the most common finding): two functions, branches, platform files or tests
  that differ in a constant or two. Ask for one helper, loop or table.
- **State that copies other state:** a `write_pending_` bool beside a timer (use the return value of
  `cancel_timeout(ID)`), a `has_x_` bool beside `x_` (use `NAN` or a sentinel), an enum that can be worked
  out from stored fields.
- **Dead guards:** null checks on members codegen always sets, `is_failed()` checks in `loop()`, range checks the
  schema already enforces or on values only codegen or the component's own callers pass, `default:` in a `switch`
  over every value of an `enum class` the component sets itself (not one cast from bus data), calls that set a
  member to its default (`set_cs_pin(nullptr)`).
- **Member layout:** field order that leaves padding, `int`/`uint32_t` for values that fit a `uint8_t`,
  an `enum class` without `: uint8_t`, several `bool` members that could share a byte. Each costs RAM per
  instance.
- **C++ work that belongs in codegen:** scaling, clamping, checksums or register bytes computed at boot
  from config values; ask for the plain value from `to_code`.
- **Two `switch` ladders for one mapping:** encode and decode of the same value pairs should share one
  `static constexpr` table (`PROGMEM` on ESP8266).
- **Compile-time constants:** `static const` or `#define` with a constant value (use `static constexpr`),
  constant tables not in `PROGMEM`, unused constants.
- **Code for one model or feature compiled into every build:** ask for a `cg.add_define()` emitted only
  when the config uses it, with the runtime check inside the `#ifdef`.
- **Failure handling:** `mark_failed()` outside `setup()` (runtime failures set a warning that the next
  success clears), an error enum that only picks a log message.
- **Logging** that does not follow https://developers.esphome.io/architecture/logging/: `ESP_LOGD` on every
  reading, "Setting up" or "initialized" lines in `setup()`, a `dump_config()` made of single-line
  `ESP_LOGCONFIG` calls where related lines fit one call, a name helper that returns `const char *` instead
  of `const LogString *`.
- **Leaf classes** that are not `final`.
- **Unused helpers, includes and imports** left behind; lint does not catch most of them.
- **Methods or arguments the PR adds that nothing calls**: ask to drop them unless they are public API (see
  "Public API" below), such as a lambda method its docs PR documents.
- **Comments that restate the code** or tell its history: a block comment that walks through the next
  ten lines, a docstring that repeats the signature, a derivation that a one-line note plus a datasheet
  section would cover.
- **Tests:** near-identical test functions that differ only in inputs (ask for `pytest.mark.parametrize`
  or a table-driven gtest), tests that repeat another test, test YAML that sets options to their defaults.

## Findings that keep coming back

Automated and maintainer reviews raise these on PR after PR. Check each one; the fix is usually small.

**State shared with another task**

- Use `esphome::Mutex`, not `std::mutex`, for state shared with another task. A flag shared with another task is a
  `std::atomic<uint8_t>`, not a `std::atomic<bool>`: GCC on Xtensa leaves `atomic<bool>::load()` as an out-of-line
  call.

**Lifecycle: before setup, after a failed setup**

- Documented methods and actions can be called before `setup()`, from an `on_boot` automation or another
  component. Check they cope, and that `setup()` does not drop a request queued before it (for example by
  disabling the loop unconditionally).
- Core stops calling a failed component, but actions, lambdas and other components still call its public
  methods. Check those paths, and that a setup that fails partway registers no callbacks and leaves no rail
  powered.

**Data from devices and the network**

- Check a field's length before reading it, check a count in a header against the bytes received, and reject
  malformed input (a fraction where an integer is expected, a truncated sentence) instead of publishing it.
- A templatable value from a user lambda skips the schema's range check: mask or check it at run time where a
  bad value would corrupt other bits or misprogram the hardware.
- Flag busy-waits, polled TX loops and flush loops that hold the main loop for tens of milliseconds at
  realistic settings.

**Build combinations and CI**

- Code under one define must not use symbols declared only under another; check each `USE_*` combination
  the PR's defines allow, and that a lambda-callable API does not exist only when a YAML action is used.
- A new ESP-IDF call or struct field needs an `ESP_IDF_VERSION` guard or `require_idf_version` matching the
  supported floor; check version comparisons across major versions (`>= 5.5.5` is also true for 6.0).
- Flag what CI clang-tidy rejects: unused locals, parameter names that differ between declaration and
  definition, int-to-pointer casts without `NOLINT(performance-no-int-to-ptr)`, `std::move` of a `const &`.
- "Is X configured" checks `CORE.config` keys; `CORE.loaded_integrations` also lists platform parents.
- Validation must reject values the C++ treats as unset (`0xFFFF`), sizes that make the feature useless, and
  options accepted while their parent option is off and then ignored.

**Dependencies**

- A new chip component that duplicates the register map or protocol of an existing one should extend that
  component instead.
- Pin external libraries to a release or full commit SHA, never a branch. A library both the PlatformIO and the
  ESP-IDF builds use is updated in `platformio.ini` and `esphome/idf_component.yml` together.

## Do not raise

Maintainers consistently decline these requests; do not ask for them. Each line names the request, not code to
leave alone.

- Asking to handle configurations or timing nobody runs: inverted or virtual UARTs on a bus line, hundreds of
  entries where a device has a handful, a race that needs a task to stall between two statements.
- Asking to roll back state after a failed flash or NVS write; a failed write means a full or broken partition, and
  keeping the save queued for the next `sync()` is the contract.
- Asking for tests that only repeat a data table, for production code restructured only so the host can test it,
  for host tests of what the host cannot run (NVS, stack size), or for codegen tests of one-line helpers.
- Asking for robustness that costs RAM per instance for a rare case (RAM is weighed at about eight times flash), or
  for helpers that remove duplication but add significant flash or stack.
- Complexity concerns about a handful of items where the alternative allocates on the heap.
- Asking for locks or revalidation around main-loop state (see C++ conventions), or raising permission or
  redaction concerns: ESPHome is a single-user system and configured values are logged like any other.
- Asking a trigger to copy a `StringRef` or `ByteView` argument in case a user lambda keeps it; the argument is
  valid only during the call. Component code that stores one past the call is still a bug.
- Asking to fill an `EventPool` (or a similar pool) at setup as a general rule: some components grow it on first use
  on purpose (espnow), so a device that never uses the feature spends no RAM. Check which the component chose.
- Asking to replace a `set_interval` poll with a `set_timeout` that re-arms itself: the re-armed timeout rebuilds
  its callback and holds an extra scheduler item each time, to save almost no CPU.
- Asking to handle a hypothetical log listener, one the code under review does not register, that reacts to a
  component's own log or debug lines by calling back into it: a raw logger callback, an API log subscriber, or a
  `logger` `on_message` automation (including a `logger.log` action in it) that schedules or cancels timers, changes
  the entity whose update is being logged, or logs again. `on_message` skips the scheduler's own tag, debug output
  such as `debug_scheduler` is a diagnostic aid, and real configurations do not use one.

## Python conventions

- Type-annotate every new function signature (params and return), new dataclass
  fields, and new module-level variables. Import `ConfigType` from
  `esphome.types`.
- Use the walrus operator to avoid a double lookup, e.g.
  `if (blah := config.get(CONF_BLAH)) is not None:`.
- Reuse existing validators from `config_validation.py` (`cv.rename_key`,
  `cv.has_exactly_one_key`, etc.) via `cv.All(...)` instead of hand-rolling.
- A new or changed validator function that wraps, chooses or builds a schema
  must be decorated with `@schema_extractor(...)` and handle `SCHEMA_EXTRACT`,
  or `script/build_language_schema.py` silently drops the keys behind it (see
  the `config-validation` skill).
- `esphome/const.py` is frozen: no new `CONF_` constants there. Define them in
  the component's own `.py`, or in `esphome/components/const/__init__.py` when
  shared. The same constant defined in three or more component files fails CI.
- State that must persist during code generation goes in `CORE.data` namespaced
  under the component `DOMAIN` (a `@dataclass`), not module-level mutable globals.
- Prefer callback-based triggers via `build_callback_automation()`; only use a
  `Trigger<Ts...>` subclass when the forwarder needs mutable state.

## Testing and coverage

- New and changed lines and branches need test coverage, including defensive
  early-returns, error paths, and no-op guards. A mocked-out function is not
  covered; exercise the real call path too.
- Component YAML tests live in `tests/components/<component>/`. Never define
  buses (uart, i2c, spi, modbus) directly in a test file: pull them from
  `tests/test_build_components/common/` through dict-style `packages:` so CI can
  group builds. List-style packages or top-level merge keys block grouping.
- Config-only checks use the `validate.*.yaml` prefix; compiled checks use
  `test.*.yaml`.
- Ask whether each new test would fail with the change reverted: a recorder that cannot tell one bulk write
  from several, an assertion that matches both outcomes, a `sleep` instead of a synchronised wait, a flag set
  directly instead of through `to_code`, a reply indexed before its size is checked.
- Check that the test YAML or C++ test manifest actually builds the new path: TLS compiled out, a `USE_*`
  define never set, a header included but never instantiated, a `common.yaml` that enables every option so
  the default combination is never built.
- No `!extend` or `!remove` in a `test.*.yaml`; add a standalone entity with its own id instead
  (`component-tests` skill).
- A C++ unit test that really waits: `sleep_for()`, `usleep()` or a `steady_clock` deadline where `delay()` would do. The
  unit tests run on a fake clock and `delay()` returns at once; only a wait for a real socket or thread needs real time
  (`component-tests` skill). Do not flag a long `delay()` in `tests/components/`.
- No `#ifdef USE_HOST` test hooks in production headers, and an `__init__.py` in every new
  `tests/component_tests/<c>/`.
- Python tests pass on Linux, macOS and Windows: expected paths built with `Path`, not typed with `/`, and no
  mix of resolved and unresolved paths (`component-tests` skill).
- A change to device behaviour (a driver, a bus, a platform, a fix for a fault
  seen on a device) needs a hardware test report on a head that includes the
  last change to device code. Either form is fine:
  - the `Automated testing results` comment from the `hardware-test` skill, or
  - a manual report from the author with: the commit tested; the board, chip
    and framework; the steps taken, including how the changed path was
    triggered; what happened, with the log lines that show it; and, for a fix,
    the same steps on a `dev` build showing the fault.

  Without either, ask for one and list those items, since an author without AI
  tools tests by hand. "Compiles and runs on my board" does not show the
  changed path ran; for a fix whose trigger is rare, ask how it can be forced
  (a simulated device, an injected error, an AT command, a pulled wire, or the
  skill's recipes); such a simulated run catches a lot but adds to the board
  test rather than replacing it. If the author has no board, note that the change is
  untested on hardware instead of blocking. Validation, codegen-only and
  documentation changes need no board.

## Naming user-facing functions

Documented lambda methods, actions and config keys are public API, so a bad name
is hard to fix once released. Flag:

- A boolean where `true` means off (`display_off(true)`): name the positive
  state, e.g. `set_power(bool on)`.
- A name that differs from a sibling component's name for the same operation.

Before a release, rename outright; after, follow the public API rules below.

## Public API: what it is and what it is not

Judge every "is this a breaking change" or "can this be removed" question against this list. The full policy is
https://developers.esphome.io/contributing/code/#public-api-and-breaking-changes, and the `breaking-changes` skill
has the deprecation patterns.

"Documented" means documented on esphome.io or developers.esphome.io. A comment or docstring in the code does not
count.

Public API:

- What a component documents: its config options, actions and documented lambda methods.
- Every `public` member of `esphome/core/` and the base classes (`Component`, `Sensor`, ...).
- The platform components count as core: `esp32`, `esp8266`, `rp2`, `libretiny` (with `bk72xx`, `rtl87xx`,
  `ln882x`), `nrf52`, `zephyr` and `host`. Their `public` C++ members and the Python helpers other components call
  (`esp32.add_idf_sdkconfig_option()`, `esp32.execute_from_psram()`) are public API, documented or not.
- Documented members of a component with a global accessor, such as `global_wifi_component->is_connected()`.
- Python in `esphome/core/` that existing core components use.

A new helper in core or a platform component that other components call is new public API, so it goes in its own
PR. Before it is added, find every existing site doing the same thing and shape the helper for all of them; a
follow-up PR on top converts those sites. A helper a component uses only inside itself is not covered.

Not public API, so it can change or go without a deprecation:

- Undocumented `public` members of a component, even though a lambda could call them, including the other members
  of a global-accessor component such as `global_wifi_component`. Changing one that lambda users may depend on is
  an undocumented API change: the PR ticks "Undocumented C++ API change", with no deprecation. Changing a
  documented member is a breaking change.
- A `public` member that only code generation calls (a configuration setter `to_code` emits), not meant to be called
  at run time. Changing it needs neither box.
- Other Python, unless it is documented for external components.
- The signature of a lambda that code generation injects.

Changing public API needs a reason, a migration path in the PR description and, where feasible, a deprecation
window (`ESPDEPRECATED` in C++, `cv.rename_key(..., removed_in=...)` in Python). Do not ask for a deprecation of
something that is not public API.

Check the PR template boxes against this:

- "Developer breaking change" is for a change to public API above, including marking a class `final`, not for
  build changes that leave every documented call working.
- "Undocumented C++ API change" is for a change to an undocumented `public` member, not for protected or private
  members or pure additions.
- Neither box is needed for code that has not been in a release yet, or for a member only code generation calls.
- A change to a documented member also updates its esphome.io or developers.esphome.io page in the same release, so
  published examples keep compiling.

## Process and PR hygiene

- PR titles start with a `[tag]` prefix: the component name (e.g. `[uart] ...`)
  or `[core]` for shared code.
- Prose in docs, comments, and commit messages should be plain English. Keep
  inline comments short and only where the code is not self-explanatory; do not
  restate what the code says.
- Verify the PR fills out `.github/PULL_REQUEST_TEMPLATE.md` and adds
  `CODEOWNERS` entries for a new component; a contributor making a substantial
  addition to an existing component can add themselves too.
- Compare the description and docs PR with the code: a promised warning that is
  `ESP_LOGV`, an option documented as requiring another that the schema does not
  enforce, a title left stale after a rework.
