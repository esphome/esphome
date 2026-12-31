# ESPHome AI Collaboration Guide

This document provides essential context for AI models interacting with this project. Adhering to these guidelines will ensure consistency and maintain code quality.

## 1. Project Overview & Purpose

*   **Primary Goal:** ESPHome is a system to configure microcontrollers (like ESP32, ESP8266, RP2040, and LibreTiny-based chips) using simple yet powerful YAML configuration files. It generates C++ firmware that can be compiled and flashed to these devices, allowing users to control them remotely through home automation systems.
*   **Business Domain:** Internet of Things (IoT), Home Automation.

## 2. Core Technologies & Stack

*   **Languages:** Python (>=3.12), C++ (gnu++20)
*   **Frameworks & Runtimes:** PlatformIO, Arduino, ESP-IDF.
*   **Build Systems:** PlatformIO is the primary build system. CMake is used as an alternative.
*   **Configuration:** YAML.
*   **Key Libraries/Dependencies:**
    *   **Python:** `voluptuous` (for configuration validation), `PyYAML` (for parsing configuration files), `paho-mqtt` (for MQTT communication), `aioesphomeapi` (for the native API).
    *   **C++:** `ArduinoJson` (for JSON serialization/deserialization), `AsyncMqttClient-esphome` (for MQTT), `ESPAsyncWebServer` (for the web server).
*   **Package Manager(s):** `pip` (for Python dependencies), `platformio` (for C++/PlatformIO dependencies).
*   **Communication Protocols:** Protobuf (for native API), MQTT, HTTP.

## 3. Architectural Patterns

*   **Overall Architecture:** The project follows a code-generation architecture. The Python code parses user-defined YAML configuration files and generates C++ source code. This C++ code is then compiled and flashed to the target microcontroller using PlatformIO.

*   **Directory Structure Philosophy:**
    *   `/esphome`: Contains the core Python source code for the ESPHome application.
    *   `/esphome/components`: Contains the individual components that can be used in ESPHome configurations. Each component is a self-contained unit with its own C++ and Python code.
    *   `/tests`: Contains all unit and integration tests for the Python code.
    *   `/docker`: Contains Docker-related files for building and running ESPHome in a container.
    *   `/script`: Contains helper scripts for development and maintenance.

*   **Core Architectural Components:**
    1.  **Configuration System** (`esphome/config*.py`): Handles YAML parsing and validation using Voluptuous, schema definitions, and multi-platform configurations.
    2.  **Code Generation** (`esphome/codegen.py`, `esphome/cpp_generator.py`): Manages Python to C++ code generation, template processing, and build flag management.
    3.  **Component System** (`esphome/components/`): Contains modular hardware and software components with platform-specific implementations and dependency management.
    4.  **Core Framework** (`esphome/core/`): Manages the application lifecycle, hardware abstraction, and component registration.

*   **Platform Support:**
    1.  **ESP32** (`components/esp32/`): Espressif ESP32 family. Supports multiple variants (Original, C2, C3, C5, C6, H2, P4, S2, S3) with ESP-IDF framework. Arduino framework supports only a subset of the variants (Original, C3, S2, S3).
    2.  **ESP8266** (`components/esp8266/`): Espressif ESP8266. Arduino framework only, with memory constraints.
    3.  **RP2040** (`components/rp2040/`): Raspberry Pi Pico/RP2040. Arduino framework with PIO (Programmable I/O) support.
    4.  **LibreTiny** (`components/libretiny/`): Realtek and Beken chips. Supports multiple chip families and auto-generated components.

## 4. Coding Conventions & Style Guide

**Read the developer documentation before writing a component.** https://developers.esphome.io covers the
component lifecycle, the main loop, and the reasoning behind the rules below in far more depth than this
file does, and it is the authority when they disagree. The most useful starting points:

*   https://developers.esphome.io/architecture/components/ - component lifecycle, `setup()`, `loop()`,
    setup priorities, and how a component is registered.
*   https://developers.esphome.io/architecture/components/advanced/ - choosing between `loop()`,
    `set_interval`, `set_timeout` and `defer`; waking the loop from another thread; the RAM cost of each.
*   https://developers.esphome.io/contributing/code/ - contribution rules, public API and breaking changes.

*   **Skills:** detailed recipes live in skills under `.agents/skills/` (also reachable as `.claude/skills/` and
    `.github/skills/`). Load the matching skill before doing that kind of work; agents without skill support
    should read the `SKILL.md` file directly.
    *   `component-codegen`: component files and metadata, `to_code`, hub child entities, codegen helpers,
        `CORE.data` state.
    *   `config-validation`: schemas, validators, `CONF_` constants, and keeping schema extraction working.
    *   `automations`: triggers, actions, conditions and callback registration.
    *   `embedded-memory`: container and string choices that avoid heap use after `setup()`.
    *   `component-tests`: YAML build tests, bus packages and CI grouping, C++ unit tests, integration tests,
        Python tests on every CI platform.
    *   `breaking-changes`: what is public API, deprecation patterns and migration notes.
    *   `pr-workflow`, `code-review`, `hardware-test`, `display-test`: creating PRs, reviewing them, and testing
        on real boards and panels.
    *   `silent-failure-review`: code paths in a branch's diff that fail without telling the user, checked
        before a PR goes up for review.
    *   `mipi-display-review`: what display maintainers ask for in the `mipi_spi`, `mipi_rgb` and `mipi_dsi`
        drivers and models.

*   **Formatting:**
    *   **Python:** Uses `ruff` for linting and formatting. Configuration is in `pyproject.toml`.
    *   **C++:** Uses `clang-format` for formatting. Configuration is in `.clang-format`.

*   **Naming Conventions:**
    *   **Python:** Follows PEP 8. Use clear, descriptive names following snake_case.
    *   **C++:** Follows the Google C++ Style Guide with these specifics (following clang-tidy conventions):
        - Function, method, and variable names: `lower_snake_case`
        - Class/struct/enum names: `UpperCamelCase`
        - Top-level constants (global/namespace scope): `UPPER_SNAKE_CASE`
        - Function-local constants: `lower_snake_case`
        - Protected/private fields: `lower_snake_case_with_trailing_underscore_`
        - Favor descriptive names over abbreviations
        - Device components are named brand plus model (`siemens_ira211`), without a protocol-family prefix
        - Enumerator names: prefix every value of an `enum class` with the enum name converted to
          `UPPER_SNAKE_CASE` (e.g. `UARTFlushResult::UART_FLUSH_RESULT_SUCCESS`). Never use bare
          names like `SUCCESS`, `FAILURE`, `OK`, or `FAIL`: platform SDK headers define macros with
          these common names (for example the Realtek SDKs used by LibreTiny define
          `#define SUCCESS 0` in `basic_types.h`), and the preprocessor replaces the enumerator
          before the compiler sees it, breaking the build and clang-tidy on those platforms.

*   **Python Idioms:**
    *   **Assignment expressions (PEP 572):** Prefer the walrus operator (`:=`) wherever it removes a redundant lookup or a throwaway temporary. The most common case in component code is presence-checking a config key and then indexing it separately — fetch once with `.get()` and bind in the condition instead:
        ```python
        # Bad - looks up CONF_BLAH twice
        if CONF_BLAH in config:
            cg.add(var.set_blah_ms(config[CONF_BLAH].total_milliseconds))

        # Good - single lookup, value bound inline
        if (blah := config.get(CONF_BLAH)) is not None:
            cg.add(var.set_blah_ms(blah.total_milliseconds))
        ```
        The same applies to `while` loops and comprehensions where it avoids recomputing a value. Don't contort code to use it — reach for `:=` only when it genuinely cuts repetition or an extra assignment line.
        When the setter takes the value unchanged, use `cg.add_optional(var.set_blah, config.get(CONF_BLAH))`
        instead; it is not awaited, and it skips only `None`, so `0` and `False` are still set.

*   **C++ Field Visibility:**
    *   **Prefer `protected`:** Use `protected` for most class fields to enable extensibility and testing. Fields should be `lower_snake_case_with_trailing_underscore_`.
    *   **Use `private` for safety-critical cases:** Use `private` visibility when direct field access could introduce bugs or violate invariants:
        1. **Pointer lifetime issues:** When setters validate and store pointers from known lists to prevent dangling references.
           ```cpp
           // Helper to find matching string in vector and return its pointer
           inline const char *vector_find(const std::vector<const char *> &vec, const char *value) {
             for (const char *item : vec) {
               if (strcmp(item, value) == 0)
                 return item;
             }
             return nullptr;
           }

           class ClimateDevice {
            public:
             void set_custom_fan_modes(std::initializer_list<const char *> modes) {
               this->custom_fan_modes_ = modes;
               this->active_custom_fan_mode_ = nullptr;  // Reset when modes change
             }
             bool set_custom_fan_mode(const char *mode) {
               // Find mode in supported list and store that pointer (not the input pointer)
               const char *validated_mode = vector_find(this->custom_fan_modes_, mode);
               if (validated_mode != nullptr) {
                 this->active_custom_fan_mode_ = validated_mode;
                 return true;
               }
               return false;
             }
            private:
             std::vector<const char *> custom_fan_modes_;  // Pointers to string literals in flash
             const char *active_custom_fan_mode_{nullptr};  // Must point to entry in custom_fan_modes_
           };
           ```
        2. **Invariant coupling:** When multiple fields must remain synchronized to prevent buffer overflows or data corruption.
           ```cpp
           class Buffer {
            public:
             void resize(size_t new_size) {
               auto new_data = std::make_unique<uint8_t[]>(new_size);
               if (this->data_) {
                 std::memcpy(new_data.get(), this->data_.get(), std::min(this->size_, new_size));
               }
               this->data_ = std::move(new_data);
               this->size_ = new_size;  // Must stay in sync with data_
             }
            private:
             std::unique_ptr<uint8_t[]> data_;
             size_t size_{0};  // Must match allocated size of data_
           };
           ```
        3. **Resource management:** When setters perform cleanup or registration operations that derived classes might skip.
    *   **Provide `protected` accessor methods:** When derived classes need controlled access to `private` members.

*   **C++ Preprocessor Directives:**
    *   **Avoid `#define` for constants:** Using `#define` for constants is discouraged and should be replaced with `const` variables or enums.
    *   **A constant with a compile-time initializer is `static constexpr`,** not `static const`, at namespace scope
        and inside functions; `static const` is only for a value computed at run time. A function-local
        `static constexpr` table is a static constant to clang-tidy, so it is `UPPER_SNAKE_CASE` too.
    *   **Use `#define` only for:**
        - Conditional compilation (`#ifdef`, `#ifndef`)
        - Compile-time sizes calculated during Python code generation (e.g., configuring `std::array` or `StaticVector` dimensions via `cg.add_define()`)

*   **C++ Additional Conventions:**
    *   **Member access:** Prefix all class member access with `this->` (e.g., `this->value_` not `value_`)
    *   **Indentation:** Use spaces (two per indentation level), not tabs
    *   **Type aliases:** Prefer `using type_t = int;` over `typedef int type_t;`
    *   **Line length:** Wrap lines at no more than 120 characters
    *   **Timing in `loop()`:** Never call `millis()` in a `loop()` body. The current tick's timestamp is
        already cached - use `App.get_loop_component_start_time()` (from `esphome/core/application.h`).
        Only reach for `millis()` when you genuinely need sub-tick resolution inside a long operation.
    *   **The main loop runs every 16 ms.** A rate-limit gate shorter than that does nothing: the check
        passes on essentially every pass of the loop, so it costs a comparison and buys nothing. Pick an
        interval comfortably coarser than 16 ms, or drop the gate entirely and accept running every loop.
        ```cpp
        // Bad - a 10ms gate against a 16ms loop never holds anything back
        static constexpr uint32_t POLL_INTERVAL_MS = 10;
        const uint32_t now = millis();
        if (now - this->last_poll_ < POLL_INTERVAL_MS)
          return;
        this->last_poll_ = now;
        ```
        ```cpp
        // Good - an interval that actually rate limits, off the cached timestamp
        static constexpr uint32_t POLL_INTERVAL_MS = 100;
        RateLimiter<POLL_INTERVAL_MS> poll_;  // member
        if (!this->poll_.allow(App.get_loop_component_start_time()))
          return;
        ```
        Pick the primitive by cadence: under 250 ms use a gated `loop()`; 500 ms and above use
        `set_interval`. Full reasoning, including why `set_interval` costs more below 500 ms:
        https://developers.esphome.io/architecture/components/advanced/#quick-rule-of-thumb
    *   **Repeating work:** use `set_interval`, never a `set_timeout` that re-arms itself; every re-arm
        rebuilds the callback and re-queues a scheduler item, and the period drifts.
    *   **Scheduler ids:** name a timer only when it must be cancelled or replaced, and use a
        `static constexpr uint32_t` id, never a string. Ids are per component instance and cannot clash with other
        components, so number them from 0 and keep all of a component's ids together in one place.
        ```cpp
        static constexpr uint32_t READ_TIMEOUT_ID = 0;
        this->set_timeout(READ_TIMEOUT_ID, 50, [this]() { this->read_(); });
        ```
    *   **Scheduler lambdas capture at most 12 bytes:** `set_timeout`, `set_interval` and `defer` keep a trivially
        copyable lambda of at most 12 bytes on 32-bit, with no `double` or 64-bit capture, inside the scheduler item;
        anything else is moved into a heap box each time it is scheduled, which matters for retries, re-armed timeouts
        and `defer` on a hot path. `[this]` plus two 4-byte values, or plus a member function pointer, fits. Keep
        larger state in members and capture `[this]`, or capture a small index instead.
        ```cpp
        // Bad - this plus three uint32_t is 16 bytes on 32-bit, allocates on every retry
        this->set_timeout(RETRY_ID, 10, [this, reg, value, mask]() { this->write_masked_(reg, value, mask); });
        // Good - this plus a member function pointer is 12 bytes, stored in the scheduler item
        this->set_timeout(RETRY_ID, 10, [this, configure = config.configure]() { (this->*configure)(); });
        ```
    *   **Don't override a default with the same value:** if a base class method already returns what you
        want, do not override it. `Component::get_setup_priority()` returns `setup_priority::DATA`, so a
        component that wants `DATA` should simply leave it alone.
        ```cpp
        // Bad - this is exactly what the base class already does
        float get_setup_priority() const override { return setup_priority::DATA; }
        ```
    *   **Constant data lives in RAM on ESP8266** unless marked `PROGMEM`: `const` tables, class-scope
        constant arrays, and in-class `std::array` initializers (a `.rodata` template plus a copy). Mark the
        table `PROGMEM` and read it with `progmem_memcpy()` or `progmem_read_byte()` (`esphome/core/hal.h`);
        for a table of structs read the whole entry with `const auto &e = progmem_load(&TABLE[i])` (a copy on ESP8266,
        the entry itself elsewhere) and return it as `progmem_ref_t<T>`, never a pointer into flash.
        On other platforms they are a plain `memcpy` and dereference, so no `#ifdef` is needed. Declare log tags with
        `ESPHOME_LOG_TAG(TAG, "name")`, pass status text as `LOG_STR`, e.g.
        `this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL))`. An action that only forwards a byte payload is
        registered with `automation.ApplyBytes` (see Actions below), which keeps a constant payload in flash;
        `TEMPLATABLE_BYTES` is for a `play()` that does more with the bytes.
    *   **Fixed sets of names** (status words, model names): a `PROGMEM_STRING_TABLE` (`esphome/core/progmem.h`),
        logged with `get_log_str` and `LOG_STR_ARG`, published on a text sensor with
        `publish_state(Table::get_progmem_str(idx, fallback))`, which copies it out of flash on ESP8266.
        A `dump_config` helper that picks a name returns `const LogString *` from `LOG_STR(...)`.
    *   **CRCs and bit tricks** come from `esphome/core/helpers.h` (`crc8`, `crc16`, `xor_bytes`, `sum16_bytes`,
        `reverse_bits`, `encode_uint16`, `encode_value_le`, `sign_extend<BITS>`, `bcd_to_uint8`, `assign_bits`,
        `high_nibble`, `low_nibble`, `encode_uint12`); pick the helper's arguments instead of writing a loop.
        `put_be16`/`24`/`32`, `put_le16` and `put_le32` write an integer into a byte buffer and return the pointer
        past it. 7-byte BCD RTC calendars use
        `time::decode_bcd_calendar<LAYOUT>` and `encode_bcd_calendar<LAYOUT>` with `EPSON_BCD_CALENDAR`,
        `DS_BCD_CALENDAR` or `PCF_BCD_CALENDAR`.
    *   **Bus helpers:** UART drains with `read_available(on_byte)` and `discard_available()`, text lines with
        `LineReader<N>`, fixed-length binary frames with `FrameReader<N, HEADER...>`, frames that give their own length
        with `LengthFrameReader<N, FrameFormat<FrameHeader<...>, PayloadLengthU16LE<LengthField{...}>>...>` fed by
        `read_frames(reader, handler, now, last_rx)`, which frees frames a bad length holds; I2C has `update_register`,
        `update_register16`, `read_byte_reg16` and `write_byte_reg16` for 16-bit register addresses,
        `write_registers` (PROGMEM `I2CRegValue` table), `check_chip_id` and `read_bytes_16_le`. SPI has `read_register`,
        `read_registers`, `write_register` and `write_registers`; each uses one chip-select window and sends the header
        as given, so the caller adds the read or write flag (`reg | 0x80`, `{INSTRUCTION_READ, reg}`). SPI
        `write_registers` is a burst write, unlike I2C's. Call them from one wrapper per access type.
        `if (!this->status_comm_result(ok)) return;` sets or clears the warning; an earlier step of a multi-step
        poll uses `status_comm_check(ok)`, which only sets it, so the last step must clear it; in `setup()`,
        `if (!this->setup_check(ok)) return;` marks the component failed on error. An ESP32 BLE client node writes with
        `this->parent_->write_char(handle, data, len)` and looks a characteristic up with
        `find_char_handle(service, chr, notify)`; both log the failure.
    *   **Output pins** (`esphome/core/gpio_pin.h`): `setup_output_pin(pin, level)` sets a pin up at its starting
        level and does nothing for a null pin, so an optional pin needs no check.
        `pulse_pin(pin, level, width_us)` drives a clock, latch or strobe pulse; width 0 writes the two levels back
        to back, and the pin must not be null. `pulse_reset(pin, {.low_ms = 10, .high_after_ms = 5})` sets up an
        active-low reset pin and drives its whole reset sequence (`.high_before_ms` drives it high first); it is
        null-safe too.
    *   **Pin interrupt that only wakes `loop()`:** `setup_wake_interrupt(pin, this, gpio::INTERRUPT_FALLING_EDGE)`
        (`esphome/core/gpio.h`) sets the pin up and attaches one ISR shared by every component; it returns false for
        a null or expander pin, which is then polled.
    *   **Addressable LED strip with a color buffer:** derive from `light::BufferedAddressableLight`, which gives
        `size()`, `get_traits()`, `clear_effect_data()`, `num_leds_` and `internal_accessor_`; code generation passes
        the LED count and channel colors to the constructor, and `setup()` points `accessor_` at `internal_accessor_`
        once the buffer is ready.
    *   **Callbacks to other components:** keep the subscribers in a `StaticCallbackManager` sized by
        `cg.slot_counter()`, and register them with a templated method. Each subscriber's `to_code` requests one
        slot (an `add()` past the last slot is dropped silently), and its `setup()` registers one of its methods
        with `bind_method` (`esphome/core/helpers.h`), stored in two words without the heap. Name them
        `add_<kind>_callback()` in C++ and `<component>.request_<kind>_listener()` in Python, with no component
        prefix in either.
        ```cpp
        #ifdef ESPHOME_LEVEL_CALLBACK_COUNT  // emitted only once a subscriber requests a slot
        template<typename F> void add_level_callback(F &&cb) { this->level_callbacks_.add(std::forward<F>(cb)); }
        StaticCallbackManager<ESPHOME_LEVEL_CALLBACK_COUNT, void(uint8_t)> level_callbacks_;
        #endif
        // subscriber: names the handler instead of repeating the callback's argument types
        parent->add_level_callback(bind_method<&MyComponent::on_level_>(this));
        // when the arguments are not needed
        parent->add_level_callback([this](auto &&...) { this->update(); });
        ```
        *   If the count is not known at build time (rare), use `LazyCallbackManager` instead.
        *   A slot for exactly one subscriber (a filter, a raw data stream) is an `InstanceCallback<R(Args...)>`
            member declared with `{}`. It never allocates and can be passed through layers; the subscriber fills
            it with `bind_method<&MyComponent::accept_>(this)` too.
        *   Do not add listener interfaces (a base class with a virtual `on_*` method), and do not add subscribers
            to the old ones. They add a vtable, and a subscriber that listens only in some builds needs its base
            classes inside `#if` blocks.
    *   **Fast loop on a condition:** `this->high_freq_.set(condition)` on a `HighFrequencyLoopRequester`, not an
        `if` that picks `start()` or `stop()`.
    *   **At most once per interval** (a warning that could repeat every loop): a `RateLimiter<INTERVAL_MS>` member
        (`esphome/core/helpers.h`, 4 bytes, the first call passes or, just before the `millis()` wrap, waits at most one
        interval) and `if (this->drop_log_.allow(now))`, not a hand-written timestamp and `warned_` flag; `ready(now)`
        and `mark(now)` when the action can fail.
    *   **Text into a fixed buffer:** `buf_append_str(buf, size, pos, "literal")` (a literal only) and
        `buf_append_str_p(...)` for a `PGM_P` string already in flash work on every platform, so no
        `#ifdef USE_ESP8266` is needed around them.
    *   **A hub's pointer to a child entity** comes from `SUB_SENSOR(name)`, `SUB_BINARY_SENSOR`, `SUB_TEXT_SENSOR`,
        `SUB_SWITCH`, `SUB_NUMBER`, `SUB_SELECT` or `SUB_BUTTON`, which declare the `set_<name>_<type>()` setter and
        the `<name>_<type>_` member (`SUB_SWITCH(turbo)` gives `set_turbo_switch()`); do not write the pair by hand.
        A child sensor that skips repeated values is `SUB_SENSOR_WITH_DEDUP(name, type)`. One per numbered group
        (target, zone, phase) is `SUB_SENSOR_INDEXED(name, array, field)` (`_WITH_DEDUP` twin), whose
        `set_<name>_sensor(idx, s)` stores into `this->array[idx].field`.
        Publish to an optional child with `PUBLISH_STATE(this->x_sensor_, value);`, not a hand-written null check.
    *   **An unset float is `NAN`**, not `optional<float>`; the optional costs 4 to 8 bytes of padding per member.
    *   **A preference only some configs use** (`restore: true`, `restore_value`, a restore mode) is compiled only
        for them: the `ESPPreferenceObject` member and every `make_entity_preference()`, `load()` and `save()` sit
        inside `#ifdef USE_<NAME>_PREFERENCES`, which `to_code` adds on the same condition and `esphome/core/defines.h`
        lists. Entity platforms pass `preferences=` to `register_<x>()` / `new_<x>()` instead. A C++ unit test that
        restores adds the define in its `override_manifest`. A preference every instance creates needs no define.
    *   **`PollingComponent` first runs `update()`** after a random share of the interval; call `this->update()` at the
        end of `setup()` when the entities need a state at boot.
    *   **A multi-step command sequence** leaves the step pending when the answer is malformed, so the existing
        resend and give-up logic handles it; never advance on an answer that was only logged.
    *   **A global feature define** says the code is compiled in, not that this instance uses it: keep the
        per-instance check (`if (this->aux_device_ == ...)`) inside the `#ifdef`.
    *   **Model-specific code** sits behind a define the Python side emits only for configs that use that model
        (`cg.add_define("USE_SELEC_METER_EM4M")`), so the other models' builds leave it out; the runtime model check
        stays inside the `#ifdef`.
    *   **Failures after `setup()`:** `mark_failed()` is for `setup()` only. A runtime read or write failure
        sets `status_set_warning()` and the next success of the last step clears it; writes skip work when
        `is_failed()`.
    *   **`dump_config()` already prints the failure reason:** for a failed component, core prints
        `<component> is marked FAILED: <reason>` right after the component's `dump_config()`, using the reason
        passed to `mark_failed()`. So `dump_config()` never checks `is_failed()` to log a failure, and no
        `error_code_` member exists only to pick that message. Pass the reason where setup fails instead:
        `this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL))` for a failed bus transfer, a short specific reason
        otherwise (`LOG_STR("Wrong chip ID")`). Core also logs it at that moment, so no `ESP_LOGE` repeats it
        before `mark_failed()`; keep a separate line only when it prints a value read at run time, such as the
        chip ID that did not match. Only the first reason is kept, so do not call `status_set_error()` before
        `mark_failed()` and do not mark the component failed again after a helper already did.
    *   **Fixed platform facts compile to nothing:** gate on `#ifdef USE_ESP8266` and friends, not on a
        runtime check of something the build already knows.
    *   **Logging string literals:** wrap literals passed as `%s` arguments in `LOG_STR_LITERAL()` so they
        can be stored in flash rather than RAM.
        ```cpp
        // Bad
        ESP_LOGV(TAG, "Key %u %s", key, pressed ? "pressed" : "released");

        // Good
        ESP_LOGV(TAG, "Key %u %s", key, pressed ? LOG_STR_LITERAL("pressed") : LOG_STR_LITERAL("released"));
        ```
    *   **Constructor parameters vs setters:** Component properties that are both **required** and **invariant**
        (never change after construction) should be constructor parameters rather than set via setter methods.
        This makes the dependency explicit and prevents use of the object in an incompletely-initialized state.
        In code generation, when calling `cg.new_Pvariable()` or the relevant helper function to create the component, pass these as arguments.
        ```cpp
        // Good - required invariant dependency as constructor parameter
        class SourceTextSensor : public text_sensor::TextSensor, public Component {
         public:
          explicit SourceTextSensor(text::Text *source) : source_(source) {}
         protected:
          text::Text *source_;
        };
        ```
        ```cpp
        // Bad - required invariant dependency as setter
        class SourceTextSensor : public text_sensor::TextSensor, public Component {
         public:
          void set_source(text::Text *source) { this->source_ = source; }
         protected:
          text::Text *source_{nullptr};
        };
        ```
    *   **No state that copies other state:** a flag that mirrors a timer, a `has_x_` bool beside `x_`, or an enum
        that can be worked out from fields already stored is a second source of truth. Use the source:
        `pending = this->cancel_timeout(ID)`, an unset value of `NAN` or an out-of-range sentinel.
    *   **No dead guards:** do not check what the caller or core already guarantees: a member that codegen always
        sets, `is_failed()` in `loop()` (core stops calling it), a value the config validation already limits, a
        `default:` in a `switch` over every value of an `enum class` the component sets itself (keep it when the
        value is cast from bus data).
    *   **No code or tests for hypothetical log listeners:** do not handle or test a `logger` `on_message` automation
        or log callback that calls back into the component that is logging, such as one that saves a preference while
        it is written. This does not cover a listener the code registers itself or checks that already exist (as in
        `filesystem` and `storage`), and it is only about log listeners; judge other unlikely cases on their own.
    *   **Entities belong to the main loop:** almost everything, including `setup()`, `loop()` and every entity,
        runs only on the main loop and is not thread-safe. Code on another task or in a network callback gets work
        onto the loop through the scheduler (`defer()`, `set_timeout()`), including RP2's lwIP callbacks, which run in a
        low-priority interrupt the scheduler supports; a hardware interrupt handler (ISR) instead records the work
        and calls `enable_loop_soon_any_context()`. Never call a
        component's `setup()` or `loop()` from outside the loop. Options such as a fan's preset modes or a select's
        options are usually set during setup, and a later change happens on the loop too. web_server shows the
        pattern: its request handlers run outside the main loop on every platform, fill a `*Call` there (only
        reading the entity, which is accepted) and defer `call.perform()`. Do not add locks or revalidation against
        an entity changing under a pending call, from another task or a callback inside `perform()`, or ask for
        them. One exception: a call that stores an index into options a runtime setter can replace checks that
        index before `perform()` applies it.
    *   **Member layout:** order fields so the compiler adds no padding (usually largest first), store small codes
        as `uint8_t`, declare `enum class X : uint8_t`, and pack flags into one byte.
    *   **Work out constants in Python:** math that only depends on the configuration (register bytes, scale
        factors, thresholds, checksums) is done in `to_code` and passed as a plain value, not done in C++ at
        boot.
    *   **One table for both directions:** a value that is encoded and decoded through the same mapping uses one
        `static constexpr` (`PROGMEM` on ESP8266) table of `{value, code}` pairs, not two `switch` ladders.
    *   **Logging:** follow https://developers.esphome.io/architecture/logging/ for log levels and `dump_config()`.
        In short: a reading is logged with `ESP_LOGV`, not `ESP_LOGD` on every update; `setup()` logs no
        "Setting up" or "initialized" line (core logs setup); `dump_config()` combines related lines into one
        `ESP_LOGCONFIG` call, within the 512-byte log buffer.
    *   **Leaf classes are `final`:** a component or entity class nothing derives from is declared `final`.
    *   **No copies within the PR:** two functions, branches or platform files that differ in a constant or two
        become one helper, loop or table; helpers, includes and imports nothing uses are deleted.

*   **Component Code Generation:** every component's `__init__.py` defines `DOMAIN` (its own name, checked by
    CI). Hub entities go in platform files (`sensor.py`, ...) that take the hub's id, not under the hub's own
    key. File layout, metadata, the `to_code` pattern, `sub_sensors` and the other codegen helpers are in the
    `component-codegen` skill.

*   **Another component's configuration:** never read another component's keys from `fv.full_config` or
    `CORE.config` (`full_config[CONF_LOGGER].get(CONF_HARDWARE_UART)`); that copies its schema, defaults and
    meaning into your code, which breaks silently when they change. Ask the owning component instead, or add a
    helper to it: in final validation `logger.serial_hardware_uart()` and `logger.configured_hardware_uart()`, in
    `to_code` `network.configured_interfaces()` and `debug_scheduler_enabled()` (`esphome.core.config`). A
    hardware resource is claimed through its owner, whose check fails the build on a conflict:
    `use_timer1()` (one user of the ESP8266 timer 1), `zephyr_claim_cdc_acm()` (one user per port, except a
    write-only user on a port that allows it); `socket.consume_sockets()` adds up a count instead. Reading your
    own hub's config is fine: `fv.get_declaring_config(id)` and `fv.platform_entries(...)`.

*   **Automations (Triggers, Actions, Conditions):** prefer `build_callback_automation()` over a `Trigger`
    class, and `register_apply_action` / `register_apply_condition` over a C++ class that only forwards to its
    parent. Callback registration methods are always `template<typename F>`, never `std::function`. Details
    and examples are in the `automations` skill.

*   **Type Hints:** Type-hint all function signatures, including test functions and config validators (e.g. `def validate_x(config: ConfigType) -> ConfigType:`, `def test_x() -> None:`). Import `ConfigType` from `esphome.types`.
    An intentionally empty body (an unused `register_dumper` builder, for example) gets a one-line docstring, not `pass`.

*   **Sensor schemas:** `sensor.sensor_schema(kind=sensor.TEMPERATURE)` (also `HUMIDITY`, `PRESSURE`, `VOLTAGE`,
    `CURRENT`, `POWER`, `ENERGY_KWH`, `ILLUMINANCE`, `DISTANCE_MM`, ... in `esphome/components/sensor`) sets a
    default state class (measurement, or total increasing for energy) and whichever of the unit, device class,
    icon (`DURATION_H`, `PM25`, ...) and default accuracy the preset defines. Pass only what it leaves unset;
    `accuracy_decimals` and `state_class` may override its defaults (a running total is
    `kind=sensor.DURATION_S, state_class=STATE_CLASS_TOTAL_INCREASING`), and passing a unit, device class or
    icon the preset already sets is an error.

*   **Configuration Validation:** follow the `config-validation` skill. In short: one `cv.typed_schema` per
    model, reuse validators from `config_validation.py`, and never add `CONF_` constants to the frozen
    `esphome/const.py`.
    *   **Schema extraction:** whenever config validation code is added or changed, make sure
        `script/build_language_schema.py` still extracts the full schema. The dumper cannot see inside a plain
        function, so a validator function that wraps, chooses or builds a schema must be decorated with
        `@schema_extractor(...)` and return the schema data when called with `SCHEMA_EXTRACT` (both from
        `esphome.schema_extractors`). CI does not catch a missing schema; build the schema and check the
        component's JSON as the `config-validation` skill describes.

## 5. Key Files & Entrypoints

*   **Main Entrypoint(s):** `esphome/__main__.py` is the main entrypoint for the ESPHome command-line interface.
*   **Configuration:**
    *   `pyproject.toml`: Defines the Python project metadata and dependencies.
    *   `platformio.ini`: Configures the PlatformIO build environments for different microcontrollers.
    *   `.pre-commit-config.yaml`: Configures the lint and format hooks, run by `prek`.
*   **CI/CD Pipeline:** Defined in `.github/workflows`.
*   **Static Analysis & Development:**
    *   `esphome/core/defines.h`: A comprehensive header file containing all `#define` directives that can be added by components using `cg.add_define()` in Python. This file is used exclusively for development, static analysis tools, and CI testing - it is not used during runtime compilation. When developing components that add new defines, they must be added to this file to ensure proper IDE support and static analysis coverage. The file includes feature flags, build configurations, and platform-specific defines that help static analyzers understand the complete codebase without needing to compile for specific platforms.

## 6. Development & Testing Workflow

*   **Local Development Environment:** Use the provided Docker container or create a Python virtual environment and install dependencies from `requirements_dev.txt`.
*   **Running Commands:** Use the `script/run-in-env.py` script to execute commands within the project's virtual environment. For example, to run the linter: `python3 script/run-in-env.py prek run`.
*   **Testing:**
    *   **Python:** Run unit tests with `pytest`.
    *   **C++:** Use `clang-tidy` for static analysis.
    *   **Component tests:** YAML build tests live in `tests/components/<component>/` and run with
        `script/test_build_components -c <component>`. Never define buses directly in test YAML: include the
        shared packages from `tests/test_build_components/common/` with dict-style `packages:`. Test file naming,
        `validate.*.yaml` config-only tests, CI grouping, C++ unit tests and integration tests are in the
        `component-tests` skill. Tests that differ only in their inputs are one `pytest.mark.parametrize` test
        or a table-driven gtest. In a C++ unit test `delay()` moves the clock on and returns at once: wait with
        it, never with a real sleep, unless the test waits for a socket or another thread.
    *   **On a real board:** a change to what a device does (a driver, a bus, a platform, a fix for a fault seen on a
        device) is tested with the `hardware-test` skill on a board it targets, and once the PR is open its results are
        posted on it as a comment, not in the description. "It compiles and runs on my board" does not show that the
        changed path ran. When the fault cannot be made to happen on demand, simulate the device or inject the fault as
        the skill's recipes do (a fake device on a UART loopback, an I2C fault bus, AT commands through a modem
        passthrough). A contributor who tests by hand posts the same facts: the commit, the board and framework, the
        steps including how the changed path was triggered, the log lines that show the result, and for a fix the same
        steps on a `dev` build. Validation, codegen-only and documentation changes need no board.

*   **Debugging and Troubleshooting:**
    *   **Debug Tools:**
        - `esphome config <file>.yaml` to validate configuration.
        - `esphome compile <file>.yaml` to compile without uploading.
        - Use component-specific debug logging.
    *   **Common Issues:**
        - **Import Errors**: Check component dependencies and `PYTHONPATH`.
        - **Validation Errors**: Review configuration schema definitions.
        - **Build Errors**: Check platform compatibility and library versions.
        - **Runtime Errors**: Review generated C++ code and component logic.

## 7. Specific Instructions for AI Collaboration

*   **Contribution Workflow (Pull Request Process):** the `pr-workflow` skill walks through these steps.
    1.  **Fork & Branch:** Create a new branch based on the `dev` branch (always use `git checkout -b <branch-name> dev` to ensure you're branching from `dev`, not the currently checked out branch).
    2.  **Make Changes:** Adhere to all coding conventions and patterns.
    3.  **Test:** Create component tests for all supported platforms and run the full test suite locally. A change
        to device behaviour is also tested on a board with the `hardware-test` skill (section 6).
    4.  **Lint:** Run `prek` to ensure code is compliant.
    5.  **Commit:** Commit your changes. There is no strict format for commit messages.
    6.  **Pull Request:** Submit a PR against the `dev` branch. The Pull Request title must start with a `[tag]` prefix. For component work, use the component name (e.g., `[display] Fix bug`, `[abc123] Add new component`); for changes to shared/core code that isn't tied to a single component, use `[core]` (e.g., `[core] Add validator`). Changes to shared code (`esphome/core/`, entity platform components such as `esphome/components/sensor/` or `esphome/components/text_sensor/`, buses, shared constants in `esphome/components/const/`, codegen) go in their own PR, never inside a component PR, unless the shared change must update several components at once to avoid breaking them; a component's own `USE_*` lines in `esphome/core/defines.h` are fine. Update documentation, examples, and add `CODEOWNERS` entries as needed. Pull requests should always be made using the `.github/PULL_REQUEST_TEMPLATE.md` template - fill out all sections completely without removing any parts of the template.
    7.  **Fixes for a release branch:** a fix that should ship in a beta or patch release goes to `dev` like any other
        PR, with the milestone of that release; the release manager cherry-picks the squash-merge commit of each PR in
        the milestone onto `beta` or `release`.
        Test the cherry-pick of the PR's whole change onto that branch. If it conflicts, make one commit on top of that
        branch with the whole PR and the conflicts resolved, push it to a branch of your fork, and declare it in the PR
        body with one block per branch:
        ````markdown
        ```release-cherry-pick
        branch: release
        commit: <full 40-character SHA>
        ```
        ````
        `branch` is `release` for patch releases and `beta` for beta releases. A malformed block is ignored, and the
        merge commit is picked instead. Use the block, not a commit mentioned in prose. Keep that branch until the release
        is out, and make a new commit and update the block if the PR changes afterwards or the commit no longer applies.
    8.  **Comments:** When commenting on GitHub PRs or issues, don't tag contributors, especially bots. Avoid referring to list items (e.g. from reviews) with the form #nn - this will be interpreted by GitHub as a reference to issue or PR nn. Keep comments short and exclude irrelevant details, backstories, restatement of previous comments and anything that is already obvious to the reader.

*   **Documentation Contributions:**
    *   Documentation is hosted in the separate `esphome/esphome.io` repository.
    *   The contribution workflow is the same as for the codebase.
    *   When editing a component's documentation page, also update the corresponding component index page to ensure both pages remain in sync.

*   **Best Practices:**
    *   **Component Development:** Keep dependencies minimal, provide clear error messages, and write comprehensive docstrings and tests.
    *   **Code Generation:** Generate minimal and efficient C++ code. Validate all user inputs thoroughly. Support multiple platform variations.
    *   **Configuration Design:** Aim for simplicity with sensible defaults, while allowing for advanced customization.
    *   **Embedded Systems Optimization:** ESPHome targets resource-constrained microcontrollers. Be mindful of flash size and RAM usage.

        **Heap allocation after `setup()` should be avoided unless absolutely unavoidable.** ESP devices run for
        months with small shared heaps, and repeated allocations fragment them until a large allocation fails; we
        have seen field crashes caused by this. ESPHome treats runtime heap allocation as a long-term reliability
        bug, not a performance issue. Prefer `std::array`, `StaticVector` (a hub's child list is one
        `SLOT_LIST` line sized by `cg.slot_list()`; `cg.slot_counter()` when the C++ side registers itself),
        `FixedVector` and `StringRef` over growing `std::vector`, `std::map`, `std::deque` and `std::string`.
        The `embedded-memory` skill has the full container guidelines.

    *   **State Management:** keep code generation state in `CORE.data`, namespaced under the component's
        `DOMAIN` in a `@dataclass` read through `_get_data = core_data_accessor(DOMAIN, MyComponentData)`, never in
        module-level mutable globals (see the `component-codegen` skill). Write the getter by hand only when first use
        must do more than create a top-level entry, such as scheduling a job or nesting under another component's key.

*   **Security:** Be mindful of security when making changes to the API, web server, or any other network-related code. Do not hardcode secrets or keys.

*   **Dependencies & Build System Integration:**
    *   **Python:** When adding a new Python dependency, add it to the appropriate `requirements*.txt` file and `pyproject.toml`.
    *   **C++ / PlatformIO:** When adding a new C++ dependency, add it to `platformio.ini` and use `cg.add_library`.
    *   **Build Flags:** Use `cg.add_build_flag(...)` to add compiler flags.

## 8. Public API and Breaking Changes

*   Only features documented at [esphome.io](https://esphome.io) are public API for components; all `public`
    members of `esphome/core/` and base classes are public API. Aim for a 6-month deprecation window
    (`ESPDEPRECATED` in C++, `cv.rename_key(..., removed_in=...)` for config keys) and document the migration
    path in the PR description. The `breaking-changes` skill has the full policy, checklist and patterns.

*   **The YAML language is frozen** until ESPHome configurations move to yaml.rocks
    ([esphome/backlog#201](https://github.com/esphome/backlog/issues/201)). Do not add YAML tags beyond the existing
    `!include`, `!include_dir_*`, `!secret`, `!env_var`, `!lambda`, `!literal`, `!extend` and `!remove`, new
    `packages:` or `substitutions:` behaviour (including new Jinja globals or filters), or new ways to merge,
    override or remove parts of a configuration.
    Bug fixes to the existing features are still accepted. A component's own configuration options are not part of
    this freeze.

## 9. English Language

The project uses English for non-code content. When drafting documentation, code comments, commit messages,
PR descriptions, and similar text, avoid technical jargon. Instead, express concepts in plain English,
using standard technical terms only when required. Ensure the text is readily comprehensible to a wide
audience, including non-native English speakers.

## 10. Code Comments

Code comments on individual lines should be used only where necessary to flag issues that may not be obvious
on a simple reading of the code. Keep them short (e.g. 1 or 2 lines).

Function and method comment blocks may include more detail as required to make
calling contracts clear and document parameter usage, but should still be kept concise.

Avoid redundancy and repetition; comments should never simply restate what the code already says.
