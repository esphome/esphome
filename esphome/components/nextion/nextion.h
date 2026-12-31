#pragma once

#include <list>
#include <utility>

#include "esphome/components/display/display.h"
#include "esphome/components/display/display_color_utils.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "esphome/core/time.h"

#include "nextion_base.h"
#include "nextion_component.h"

#ifdef USE_NEXTION_TFT_UPLOAD
#ifdef USE_ESP32
#include <esp_http_client.h>
#elif defined(USE_ESP8266)
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#elif defined(USE_LIBRETINY)
#include <HTTPClient.h>
#endif  // USE_ESP32 vs USE_ESP8266 vs USE_LIBRETINY
#endif  // USE_NEXTION_TFT_UPLOAD

namespace esphome::nextion {

class Nextion;
class NextionComponentBase;

using nextion_writer_t = display::DisplayWriter<Nextion>;

#ifdef USE_NEXTION_COMMAND_SPACING
class NextionCommandPacer {
 public:
  /**
   * @brief Creates command pacer with initial spacing
   * @param initial_spacing Initial time between commands in milliseconds
   */
  explicit NextionCommandPacer(uint8_t initial_spacing = 0) : spacing_ms_(initial_spacing) {}

  /**
   * @brief Set the minimum time between commands
   * @param spacing_ms Spacing in milliseconds
   */
  void set_spacing(uint8_t spacing_ms) { spacing_ms_ = spacing_ms; }

  /**
   * @brief Get current command spacing
   * @return Current spacing in milliseconds
   */
  uint8_t get_spacing() const { return spacing_ms_; }

  /**
   * @brief Milliseconds until the next command may be sent, 0 if one may go out now.
   * @param now Current timestamp in milliseconds (use App.get_loop_component_start_time()
   *            for consistency with the rest of the queue timing).
   */
  uint32_t remaining(uint32_t now) const {
    const uint32_t elapsed = now - this->last_command_time_;
    const uint32_t wait = this->spacing_ms_ + this->wire_ms_;
    return elapsed >= wait ? 0 : wait - elapsed;
  }

  /**
   * @brief Record the transmit timestamp for the most recently sent command.
   * @param now Current timestamp in milliseconds, as returned by
   *            App.get_loop_component_start_time(). Must use the same clock
   *            source as remaining() to avoid unsigned underflow.
   */
  void mark_sent(uint32_t now) {
    this->last_command_time_ = now;
    this->wire_ms_ = 0;
  }

  /// Adds the time on the wire of a command sent past the spacing, such as a setup command. The spacing then counts
  /// from the end of the commands sent so in this loop pass.
  void add_wire_time(uint32_t now, uint32_t wire_us) {
    if (this->last_command_time_ != now)
      this->mark_sent(now);
    this->wire_ms_ += (wire_us + 999) / 1000;
  }

  /// Whether a timeout to send held-back commands is planned, see Nextion::plan_pacer_wake_()
  bool is_wake_planned() const { return this->wake_planned_; }
  void set_wake_planned(bool planned) { this->wake_planned_ = planned; }

 private:
  uint8_t spacing_ms_;
  bool wake_planned_{false};
  uint16_t wire_ms_{0};  ///< Time on the wire of the commands sent past the spacing since last_command_time_
  uint32_t last_command_time_{0};
};
#endif  // USE_NEXTION_COMMAND_SPACING

class Nextion final : public NextionBase, public PollingComponent, public uart::UARTDevice {
 public:
#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
  /**
   * @brief Set the maximum number of commands to process in each loop iteration
   * @param value Maximum number of commands (default: 20)
   *
   * Limiting the number of commands per loop helps prevent stack overflows
   * when a large number of commands are queued at once, especially during boot.
   */
  inline void set_max_commands_per_loop(uint16_t value) { this->max_commands_per_loop_ = value; }

  /**
   * @brief Get the current maximum number of commands allowed per loop iteration
   * @return Configured command limit per loop
   */
  inline uint16_t get_max_commands_per_loop() const { return this->max_commands_per_loop_; }
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP
#ifdef USE_NEXTION_MAX_QUEUE_SIZE
  /**
   * @brief Set the maximum allowed queue size
   * @param size Max number of entries allowed in nextion_queue_
   */
  inline void set_max_queue_size(size_t size) { this->max_queue_size_ = size; }

  /**
   * @brief Get the maximum allowed queue size
   * @return Current limit (0 = unlimited)
   */
  inline size_t get_max_queue_size() const { return this->max_queue_size_; }
#endif  // USE_NEXTION_MAX_QUEUE_SIZE

#ifdef USE_NEXTION_COMMAND_SPACING
  /**
   * @brief Set the command spacing for the display
   * @param spacing_ms Time in milliseconds between commands
   */
  void set_command_spacing(uint32_t spacing_ms) { this->command_pacer_.set_spacing(spacing_ms); }
#endif  // USE_NEXTION_COMMAND_SPACING

  /**
   * Set the text of a component to a static string.
   * @param component The component name.
   * @param text The static text to set.
   *
   * Example:
   * ```cpp
   * it.set_component_text("textview", "Hello World!");
   * ```
   *
   * This will set the `txt` property of the component `textview` to `Hello World`.
   */
  void set_component_text(const char *component, const char *text);

  /**
   * Set the text of a component to a formatted string
   * @param component The component name.
   * @param format The printf-style format string.
   * @param ... The arguments to the format.
   *
   * Example:
   * ```cpp
   * it.set_component_text_printf("textview", "The uptime is: %.0f", id(uptime_sensor).state);
   * ```
   *
   * This will change the text on the component named `textview` to `The uptime is:` Then the value of `uptime_sensor`.
   * with zero decimals of accuracy (whole number).
   * For example when `uptime_sensor` = 506, then, `The uptime is: 506` will be displayed.
   */
  void set_component_text_printf(const char *component, const char *format, ...) __attribute__((format(printf, 3, 4)));

  /**
   * Set the integer value of a component
   * @param component The component name.
   * @param value The value to set.
   *
   * Example:
   * ```cpp
   * it.set_component_value("gauge", 50);
   * ```
   *
   * This will change the property `value` of the component `gauge` to 50.
   */
  void set_component_value(const char *component, int32_t value);

  /**
   * Set the picture of an image component.
   * @param component The component name.
   * @param value The picture id.
   *
   * Example:
   * ```cpp
   * it.set_component_picture("pic", 4);
   * ```
   *
   * This will change the image of the component `pic` to the image with ID `4`.
   */
  void set_component_picture(const char *component, uint8_t picture_id) { set_component_picc(component, picture_id); };

  /**
   * Set the background color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_background_color("button", 63488);
   * ```
   *
   * This will change the background color of the component `button` to red.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_background_color(const char *component, uint16_t color);

  /**
   * Set the background color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_background_color("button", "RED");
   * ```
   *
   * This will change the background color of the component `button` to red.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_background_color(const char *component, const char *color);

  /**
   * Set the background color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * it.set_component_background_color("button", blue);
   * ```
   *
   * This will change the background color of the component `button` to blue.
   */
  void set_component_background_color(const char *component, Color color) override;

  /**
   * Set the pressed background color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_background_color("button", 63488);
   * ```
   *
   * This will change the pressed background color of the component `button` to red. This is the background color that
   * is shown when the component is pressed.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_pressed_background_color(const char *component, uint16_t color);

  /**
   * Set the pressed background color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_background_color("button", "RED");
   * ```
   *
   * This will change the pressed background color of the component `button` to red. This is the background color that
   * is shown when the component is pressed.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_pressed_background_color(const char *component, const char *color);

  /**
   * Set the pressed background color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * auto red = Color(255, 0, 0);
   * it.set_component_pressed_background_color("button", red);
   * ```
   *
   * This will change the pressed background color of the component `button` to red. This is the background color that
   * is shown when the component is pressed.
   */
  void set_component_pressed_background_color(const char *component, Color color) override;

  /**
   * Set the foreground color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_foreground_color("button", 63488);
   * ```
   *
   * This will change the foreground color of the component `button` to red.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_foreground_color(const char *component, uint16_t color);

  /**
   * Set the foreground color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_foreground_color("button", "RED");
   * ```
   *
   * This will change the foreground color of the component `button` to red.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_foreground_color(const char *component, const char *color);

  /**
   * Set the foreground color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * it.set_component_foreground_color("button", Color::BLACK);
   * ```
   *
   * This will change the foreground color of the component `button` to black.
   */
  void set_component_foreground_color(const char *component, Color color) override;

  /**
   * Set the pressed foreground color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_foreground_color("button", 63488 );
   * ```
   *
   * This will change the pressed foreground color of the component `button` to red. This is the foreground color that
   * is shown when the component is pressed.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_pressed_foreground_color(const char *component, uint16_t color);

  /**
   * Set the pressed foreground color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_foreground_color("button", "RED");
   * ```
   *
   * This will change the pressed foreground color of the component `button` to red. This is the foreground color that
   * is shown when the component is pressed.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_pressed_foreground_color(const char *component, const char *color);

  /**
   * Set the pressed foreground color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * it.set_component_pressed_foreground_color("button", blue);
   * ```
   *
   * This will change the pressed foreground color of the component `button` to blue. This is the foreground color that
   * is shown when the component is pressed.
   */
  void set_component_pressed_foreground_color(const char *component, Color color) override;

  /**
   * Set the picture id of a component.
   * @param component The component name.
   * @param pic_id The picture ID.
   *
   * Example:
   * ```cpp
   * it.set_component_pic("textview", 1);
   * ```
   *
   * This will change the picture id of the component `textview`.
   */
  void set_component_pic(const char *component, uint16_t pic_id);

  /**
   * Set the background picture id of component.
   * @param component The component name.
   * @param pic_id The picture ID.
   *
   * Example:
   * ```cpp
   * it.set_component_picc("textview", 1);
   * ```
   *
   * This will change the background picture id of the component `textview`.
   */
  void set_component_picc(const char *component, uint16_t pic_id);

  /**
   * Set the font color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_font_color("textview", 63488);
   * ```
   *
   * This will change the font color of the component `textview` to a red color.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_font_color(const char *component, uint16_t color);

  /**
   * Set the font color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_font_color("textview", "RED");
   * ```
   *
   * This will change the font color of the component `textview` to a red color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_font_color(const char *component, const char *color);

  /**
   * Set the font color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * it.set_component_font_color("textview", Color::BLACK);
   * ```
   *
   * This will change the font color of the component `textview` to black.
   */
  void set_component_font_color(const char *component, Color color) override;

  /**
   * Set the pressed font color of a component.
   * @param component The component name.
   * @param color The color (as a uint16_t).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_font_color("button", 63488);
   * ```
   *
   * This will change the pressed font color of the component `button` to a red.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void set_component_pressed_font_color(const char *component, uint16_t color);

  /**
   * Set the pressed font color of a component.
   * @param component The component name.
   * @param color The color (as a string).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_font_color("button", "RED");
   * ```
   *
   * This will change the pressed font color of the component `button` to a red color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void set_component_pressed_font_color(const char *component, const char *color);

  /**
   * Set the pressed font color of a component.
   * @param component The component name.
   * @param color The color (as Color).
   *
   * Example:
   * ```cpp
   * it.set_component_pressed_font_color("button", Color::BLACK);
   * ```
   *
   * This will change the pressed font color of the component `button` to black.
   */
  void set_component_pressed_font_color(const char *component, Color color) override;

  /**
   * Set the coordinates of a component on screen.
   * @param component The component name.
   * @param x The x coordinate.
   * @param y The y coordinate.
   *
   * Example:
   * ```cpp
   * it.set_component_coordinates("pic", 55, 100);
   * ```
   *
   * This will move the position of the component `pic` to the x coordinate `55` and y coordinate `100`.
   */
  void set_component_coordinates(const char *component, uint16_t x, uint16_t y);

  /**
   * Set the font id for a component.
   * @param component The component name.
   * @param font_id The ID of the font (number).
   *
   * Example:
   * ```cpp
   * it.set_component_font("textview", "3");
   * ```
   *
   * Changes the font of the component named `textveiw`. Font IDs are set in the Nextion Editor.
   */
  void set_component_font(const char *component, uint8_t font_id) override;

  /**
   * Send the current time to the nextion display.
   * @param time The time instance to send (get this with id(my_time).now() ).
   */
  void set_nextion_rtc_time(ESPTime time);

  /**
   * Show the page with a given name.
   * @param page The name of the page.
   *
   * Example:
   * ```cpp
   * it.goto_page("main");
   * ```
   *
   * Switches to the page named `main`. Pages are named in the Nextion Editor.
   */
  void goto_page(const char *page);

  /**
   * Show the page with a given id.
   * @param page The id of the page.
   *
   * Example:
   * ```cpp
   * it.goto_page(2);
   * ```
   *
   * Switches to the page named `main`. Pages are named in the Nextion Editor.
   */
  void goto_page(uint8_t page);

  /**
   * Set the visibility of a component.
   *
   * @param component The component name.
   * @param show True to show the component, false to hide it.
   *
   * @see show_component()
   * @see hide_component()
   *
   * Example:
   * ```cpp
   * it.set_component_visibility("textview", true);   // Equivalent to show_component("textview")
   * it.set_component_visibility("textview", false);  // Equivalent to hide_component("textview")
   * ```
   */
  void set_component_visibility(const char *component, bool show) override;

  /**
   * Hide a component.
   * @param component The component name.
   *
   * Example:
   * ```cpp
   * hide_component("button");
   * ```
   *
   * Hides the component named `button`.
   */
  void hide_component(const char *component) override;

  /**
   * Show a component.
   * @param component The component name.
   *
   * Example:
   * ```cpp
   * show_component("button");
   * ```
   *
   * Shows the component named `button`.
   */
  void show_component(const char *component) override;

  /**
   * Enable touch for a component.
   * @param component The component name.
   *
   * Example:
   * ```cpp
   * enable_component_touch("button");
   * ```
   *
   * Enables touch for component named `button`.
   */
  void enable_component_touch(const char *component);

  /**
   * Disable touch for a component.
   * @param component The component name.
   *
   * Example:
   * ```cpp
   * disable_component_touch("button");
   * ```
   *
   * Disables touch for component named `button`.
   */
  void disable_component_touch(const char *component);

  /**
   * Add waveform data to a waveform component
   * @param component_id The integer component id.
   * @param channel_number The channel number to write to.
   * @param value The value to write.
   */
  void add_waveform_data(uint8_t component_id, uint8_t channel_number, uint8_t value);

  void open_waveform_channel(uint8_t component_id, uint8_t channel_number, uint8_t value);

  /**
   * Display a picture at coordinates.
   * @param picture_id The picture id.
   * @param x1 The x coordinate.
   * @param y1 The y coordniate.
   *
   * Example:
   * ```cpp
   * display_picture(2, 15, 25);
   * ```
   *
   * Displays the picture who has the id `2` at the x coordinates `15` and y coordinates `25`.
   */
  void display_picture(uint16_t picture_id, uint16_t x_start, uint16_t y_start);

  /**
   * Fill a rectangle with a color.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width to draw.
   * @param height The height to draw.
   * @param color The color to draw with (number).
   *
   * Example:
   * ```cpp
   * fill_area(50, 50, 100, 100, 63488);
   * ```
   *
   * Fills an area that starts at x coordinate `50` and y coordinate `50` with a height of `100` and width of `100` with
   * the red color.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void fill_area(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, uint16_t color);

  /**
   * Fill a rectangle with a color.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width to draw.
   * @param height The height to draw.
   * @param color The color to draw with (as a string).
   *
   * Example:
   * ```cpp
   * fill_area(50, 50, 100, 100, "RED");
   * ```
   *
   * Fills an area that starts at x coordinate `50` and y coordinate `50` with a height of `100` and width of `100` with
   * the red color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void fill_area(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, const char *color);

  /**
   * Fill a rectangle with a color.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width to draw.
   * @param height The height to draw.
   * @param color The color to draw with (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * fill_area(50, 50, 100, 100, blue);
   * ```
   *
   * Fills an area that starts at x coordinate `50` and y coordinate `50` with a height of `100` and width of `100` with
   * blue color.
   */
  void fill_area(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, Color color);

  /**
   * Draw a line on the screen.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param x2 The ending x coordinate.
   * @param y2 The ending y coordinate.
   * @param color The color to draw with (number).
   *
   * Example:
   * ```cpp
   * it.line(50, 50, 75, 75, 63488);
   * ```
   *
   * Makes a line that starts at x coordinate `50` and y coordinate `50` and ends at x coordinate `75` and y coordinate
   * `75` with the red color.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);

  /**
   * Draw a line on the screen.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param x2 The ending x coordinate.
   * @param y2 The ending y coordinate.
   * @param color The color to draw with (as a string).
   *
   * Example:
   * ```cpp
   * it.line(50, 50, 75, 75, "BLUE");
   * ```
   *
   * Makes a line that starts at x coordinate `50` and y coordinate `50` and ends at x coordinate `75` and y coordinate
   * `75` with the blue color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, const char *color);

  /**
   * Draw a line on the screen.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param x2 The ending x coordinate.
   * @param y2 The ending y coordinate.
   * @param color The color to draw with (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * it.line(50, 50, 75, 75, blue);
   * ```
   *
   * Makes a line that starts at x coordinate `50` and y coordinate `50` and ends at x coordinate `75` and y coordinate
   * `75` with blue color.
   */
  void line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, Color color);

  /**
   * Draw a rectangle outline.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width of the rectangle.
   * @param height The height of the rectangle.
   * @param color The color to draw with (number).
   *
   * Example:
   * ```cpp
   * it.rectangle(25, 35, 40, 50, 63488);
   * ```
   *
   * Makes a outline of a rectangle that starts at x coordinate `25` and y coordinate `35` and has a width of `40` and a
   * length of `50` with the red color.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void rectangle(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, uint16_t color);

  /**
   * Draw a rectangle outline.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width of the rectangle.
   * @param height The height of the rectangle.
   * @param color The color to draw with (as a string).
   *
   * Example:
   * ```cpp
   * it.rectangle(25, 35, 40, 50, "BLUE");
   * ```
   *
   * Makes a outline of a rectangle that starts at x coordinate `25` and y coordinate `35` and has a width of `40` and a
   * length of `50` with the blue color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void rectangle(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, const char *color);

  /**
   * Draw a rectangle outline.
   * @param x1 The starting x coordinate.
   * @param y1 The starting y coordinate.
   * @param width The width of the rectangle.
   * @param height The height of the rectangle.
   * @param color The color to draw with (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * it.rectangle(25, 35, 40, 50, blue);
   * ```
   *
   * Makes a outline of a rectangle that starts at x coordinate `25` and y coordinate `35` and has a width of `40` and a
   * length of `50` with blue color.
   */
  void rectangle(uint16_t x1, uint16_t y1, uint16_t width, uint16_t height, Color color);

  /**
   * Draw a circle outline
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (number).
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void circle(uint16_t center_x, uint16_t center_y, uint16_t radius, uint16_t color);

  /**
   * Draw a circle outline
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (as a string).
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void circle(uint16_t center_x, uint16_t center_y, uint16_t radius, const char *color);

  /**
   * Draw a circle outline
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (as Color).
   */
  void circle(uint16_t center_x, uint16_t center_y, uint16_t radius, Color color);

  /**
   * Draw a filled circled.
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (number).
   *
   * Example:
   * ```cpp
   * it.filled_cricle(25, 25, 10, 63488);
   * ```
   *
   * Makes a filled circle at the x coordinate `25` and y coordinate `25` with a radius of `10` with the red color.
   * Use this [color picker](https://nodtem66.github.io/nextion-hmi-color-convert/index.html) to convert color codes to
   * Nextion HMI colors.
   */
  void filled_circle(uint16_t center_x, uint16_t center_y, uint16_t radius, uint16_t color);

  /**
   * Draw a filled circled.
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (as a string).
   *
   * Example:
   * ```cpp
   * it.filled_cricle(25, 25, 10, "BLUE");
   * ```
   *
   * Makes a filled circle at the x coordinate `25` and y coordinate `25` with a radius of `10` with the blue color.
   * Use [Nextion Instruction Set](https://nextion.tech/instruction-set/#s5) for a list of Nextion HMI colors constants.
   */
  void filled_circle(uint16_t center_x, uint16_t center_y, uint16_t radius, const char *color);

  /**
   * Draw a filled circled.
   * @param center_x The center x coordinate.
   * @param center_y The center y coordinate.
   * @param radius The circle radius.
   * @param color The color to draw with (as Color).
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * it.filled_cricle(25, 25, 10, blue);
   * ```
   *
   * Makes a filled circle at the x coordinate `25` and y coordinate `25` with a radius of `10` with blue color.
   */
  void filled_circle(uint16_t center_x, uint16_t center_y, uint16_t radius, Color color);

  /**
   * Draws a QR code in the screen
   * @param x1 The top left x coordinate to start the QR code.
   * @param y1 The top left y coordinate to start the QR code.
   * @param content The content of the QR code (as a plain text - Nextion will generate the QR code).
   * @param size The size (in pixels) for the QR code. Defaults to 200px.
   * @param background_color The background color to draw with (as rgb565 integer). Defaults to 65535 (white).
   * @param foreground_color The foreground color to draw with (as rgb565 integer). Defaults to 0 (black).
   * @param logo_pic The picture id for the logo in the center of the QR code. Defaults to -1 (no logo).
   * @param border_width The border width (in pixels) for the QR code. Defaults to 8px.
   *
   * Example:
   * ```cpp
   * it.qrcode(25, 25, "WIFI:S:MySSID;T:WPA;P:MyPassW0rd;;");
   * ```
   *
   * Draws a QR code with a Wi-Fi network credentials starting at the given coordinates (25,25).
   */
  void qrcode(uint16_t x1, uint16_t y1, const char *content, uint16_t size = 200, uint16_t background_color = 65535,
              uint16_t foreground_color = 0, int32_t logo_pic = -1, uint8_t border_width = 8);

  /**
   * Draws a QR code in the screen
   * @param x1 The top left x coordinate to start the QR code.
   * @param y1 The top left y coordinate to start the QR code.
   * @param content The content of the QR code (as a plain text - Nextion will generate the QR code).
   * @param size The size (in pixels) for the QR code. Defaults to 200px.
   * @param background_color The background color to draw with (as Color). Defaults to 65535 (white).
   * @param foreground_color The foreground color to draw with (as Color). Defaults to 0 (black).
   * @param logo_pic The picture id for the logo in the center of the QR code. Defaults to -1 (no logo).
   * @param border_width The border width (in pixels) for the QR code. Defaults to 8px.
   *
   * Example:
   * ```cpp
   * auto blue = Color(0, 0, 255);
   * auto red = Color(255, 0, 0);
   * it.qrcode(25, 25, "WIFI:S:MySSID;T:WPA;P:MyPassW0rd;;", 150, blue, red);
   * ```
   *
   * Draws a QR code with a Wi-Fi network credentials starting at the given coordinates (25,25) with size of 150px in
   * red on a blue background.
   */
  void qrcode(uint16_t x1, uint16_t y1, const char *content, uint16_t size,
              Color background_color = Color(255, 255, 255), Color foreground_color = Color(0, 0, 0),
              int32_t logo_pic = -1, uint8_t border_width = 8);

  /** Set the brightness of the backlight.
   *
   * @param brightness The brightness percentage from 0 to 1.0.
   *
   * Example:
   * ```cpp
   * it.set_backlight_brightness(.3);
   * ```
   *
   * Changes the brightness of the display to 30%.
   */
  void set_backlight_brightness(float brightness);

  /**
   * Sets Nextion mode between sleep and awake
   * @param True or false. Sleep=true to enter sleep mode or sleep=false to exit sleep mode.
   */
  void sleep(bool sleep);

  /**
   * @brief Sets the Nextion display's protocol reparse mode.
   *
   * This function toggles the Nextion display's protocol reparse mode between active and passive.
   * In active mode, the display actively parses incoming data.
   * In passive mode, it does not parse data unless specifically instructed to do so.
   * This is useful for managing how the Nextion display interprets incoming commands,
   * especially during initialization or in scenarios where precise control over command processing is needed.
   *
   * @param active_mode A boolean value indicating the desired reparse mode.
   *        - true to set the display to active protocol reparse mode, where it actively parses incoming commands.
   *        - false to set the display to passive protocol reparse mode, where command parsing is done only on explicit
   * instruction.
   *
   * @return bool Returns true if all commands were sent successfully to the Nextion display, indicating that the mode
   * was set as expected. Returns false if any of the commands failed to send, indicating that the desired reparse mode
   * may not be correctly set.
   */
  bool set_protocol_reparse_mode(bool active_mode);

  // ======== Nextion Intelligent Series ========

  /**
   * Set the video id of a component.
   * @param component The component name.
   * @param vid_id The video ID.
   *
   * Example:
   * ```cpp
   * it.set_component_vid("textview", 1);
   * ```
   *
   * This will change the video id of the component `textview`.
   *
   * Note: Requires Nextion Intelligent series display.
   */
  void set_component_vid(const char *component, uint8_t vid_id);

  /**
   * Set the drag availability of a component.
   * @param component The component name.
   * @param drag False: Drag not available, True: Drag available.
   *
   * Example:
   * ```cpp
   * it.set_component_drag("textview", true);
   * ```
   *
   * This will enable drag to the component `textview`.
   *
   * Note: Requires Nextion Intelligent series display.
   */
  void set_component_drag(const char *component, bool drag);

  /**
   * Set the opaqueness (fading) of a component.
   * @param component The component name.
   * @param aph An integer between 0 and 127 related to the opaqueness/fading level.
   *
   * Example:
   * ```cpp
   * it.set_component_aph("textview", 64);
   * ```
   *
   * This will set the opaqueness level of the component `textview` to 64.
   *
   * Note: Requires Nextion Intelligent series display.
   */
  void set_component_aph(const char *component, uint8_t aph);

  /**
   * Set the position of a component.
   * @param component The component name.
   * @param x The new X (horizontal) coordinate for the component.
   * @param y The new Y (vertical) coordinate for the component.
   *
   * Example:
   * ```cpp
   * it.set_component_aph("textview", 64, 35);
   * ```
   *
   * This will move the component `textview` to the column 64 of row 35 of the display.
   *
   * Note: Requires Nextion Intelligent series display.
   */
  void set_component_position(const char *component, uint32_t x, uint32_t y);

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  SLOT_LIST(NextionComponentBase, touch_, register_touch_component, NEXTION_TOUCH_COUNT)
  SLOT_LIST(NextionComponentBase, switchtype_, register_switch_component, NEXTION_SWITCH_COUNT)
  SLOT_LIST(NextionComponentBase, binarysensortype_, register_binarysensor_component, NEXTION_BINARY_SENSOR_COUNT)
  SLOT_LIST(NextionComponentBase, sensortype_, register_sensor_component, NEXTION_SENSOR_COUNT)
  SLOT_LIST(NextionComponentBase, textsensortype_, register_textsensor_component, NEXTION_TEXT_SENSOR_COUNT)

  void setup() override;
  void set_brightness(float brightness) { this->brightness_ = brightness; }
  void update() override;
  void loop() override;
  void set_writer(nextion_writer_t writer) { this->writer_ = writer; }

  // This function has been deprecated
  void set_wait_for_ack(bool wait_for_ack);

  /**
   * Manually send a raw command to the display.
   * A "get" command is accepted, but the returned value is dropped. Use a Nextion sensor or text sensor to read values.
   * @param command The pcommand, like "page 0"
   * @return Whether the send was successful.
   */
  bool send_command(const char *command);

  /**
   * Manually send a raw formatted command to the display.
   * A "get" command is accepted, but the returned value is dropped. Use a Nextion sensor or text sensor to read values.
   * @param format The printf-style command format, like "vis %s,0"
   * @param ... The format arguments
   * @return Whether the send was successful.
   */
  bool send_command_printf(const char *format, ...) __attribute__((format(printf, 2, 3)));

#ifdef USE_NEXTION_TFT_UPLOAD
  /**
   * @brief Set the HTTP timeout for TFT upload requests.
   * @param timeout_ms Timeout in milliseconds. Defaults to 4500ms (4.5s).
   */
  void set_tft_upload_http_timeout(uint16_t timeout_ms) { this->tft_upload_http_timeout_ = timeout_ms; }

#ifdef USE_ESP32
  /**
   * @brief Set the HTTP client TX buffer size for TFT upload requests.
   *
   * The TX buffer must hold the request line, which carries the full URL. After a redirect
   * to a long signed URL (e.g. a GitHub release asset, ~600+ characters) the ESP-IDF default
   * is too small and the request fails with "HTTP_CLIENT: Out of buffer".
   *
   * A value of 0 keeps the ESP-IDF default (default).
   *
   * @param size Buffer size in bytes.
   */
  void set_tft_upload_http_buffer_size_tx(uint16_t size) { this->tft_upload_http_buffer_size_tx_ = size; }

  /**
   * @brief Set the watchdog timeout during TFT upload.
   *
   * The system watchdog timeout is temporarily adjusted to this value
   * during the entire TFT transfer process and restored to the original
   * value after the transfer completes (whether successful or not).
   *
   * A value of 0 means no watchdog adjustment (default).
   *
   * @param timeout_ms Watchdog timeout in milliseconds. 0 = no adjustment.
   */
  void set_tft_upload_watchdog_timeout(uint32_t timeout_ms) { this->tft_upload_watchdog_timeout_ = timeout_ms; }
#endif  // USE_ESP32

  /**
   * @brief Set the number of HTTP retries for TFT upload requests.
   * @param retries Number of retries. Defaults to 5. Range: 1-255.
   */
  void set_tft_upload_http_retries(uint8_t retries) { this->tft_upload_http_retries_ = retries; }

  /**
   * Set the tft file URL.
   */
  void set_tft_url(const std::string &tft_url) { this->tft_url_ = tft_url; }

  /**
   * @brief Uploads the TFT file to the Nextion display.
   *
   * This function initiates the upload of a TFT file to the Nextion display. Users can specify a target baud rate for
   * the transfer. If the provided baud rate is not supported by Nextion, the function defaults to using the current
   * baud rate set for the display. If no baud rate is specified (or if 0 is passed), the current baud rate is used.
   *
   * Supported baud rates are: 2400, 4800, 9600, 19200, 31250, 38400, 57600, 115200, 230400, 250000, 256000, 512000
   * and 921600. Selecting a baud rate supported by both the Nextion display and the host hardware is essential for
   * ensuring a successful upload process.
   *
   * @param baud_rate The desired baud rate for the TFT file transfer, specified as an unsigned 32-bit integer.
   * If the specified baud rate is not supported, or if 0 is passed, the function will use the current baud rate.
   * The default value is 0, which implies using the current baud rate.
   * @param exit_reparse If true, the function exits reparse mode before uploading the TFT file. This parameter
   * defaults to true, ensuring that the display is ready to receive and apply the new TFT file without needing
   * to manually reset or reconfigure. Exiting reparse mode is recommended for most upload scenarios to ensure
   * the display properly processes the uploaded file command.
   * @return bool True: Transfer completed successfully, False: Transfer failed.
   */
  bool upload_tft(uint32_t baud_rate = 0, bool exit_reparse = true);

#endif  // USE_NEXTION_TFT_UPLOAD

  void dump_config() override;

  /**
   * Softreset the Nextion
   */
  void soft_reset();

  /** Add a callback to be notified of sleep state changes.
   *
   * @param callback The void() callback.
   */
  template<typename F> void add_sleep_state_callback(F &&callback) {
    this->sleep_callback_.add(std::forward<F>(callback));
  }

  /** Add a callback to be notified of wake state changes.
   *
   * @param callback The void() callback.
   */
  template<typename F> void add_wake_state_callback(F &&callback) {
    this->wake_callback_.add(std::forward<F>(callback));
  }

  /** Add a callback to be notified when the nextion completes its initialize setup.
   *
   * @param callback The void() callback.
   */
  template<typename F> void add_setup_state_callback(F &&callback) {
    this->setup_callback_.add(std::forward<F>(callback));
  }

  /** Add a callback to be notified when the nextion changes pages.
   *
   * @param callback The void(uint8_t) callback.
   */
  template<typename F> void add_new_page_callback(F &&callback) { this->page_callback_.add(std::forward<F>(callback)); }

  /** Add a callback to be notified when Nextion has a touch event.
   *
   * @param callback The void(uint8_t, uint8_t, bool) callback.
   */
  template<typename F> void add_touch_event_callback(F &&callback) {
    this->touch_callback_.add(std::forward<F>(callback));
  }

  /** Add a callback to be notified when the nextion reports a buffer overflow.
   *
   * @param callback The void() callback.
   */
  template<typename F> void add_buffer_overflow_event_callback(F &&callback) {
    this->buffer_overflow_callback_.add(std::forward<F>(callback));
  }

  // Callbacks for Nextion "custom protocol" frames (0x90..0x93)
#ifdef USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR
  /** Add a callback to be notified when Nextion sends a custom binary sensor protocol frame (0x93).
   *
   * This callback is invoked when a Nextion custom binary sensor frame is received,
   * providing the component name as the key and the decoded boolean value.
   *
   * @param callback The void(const StringRef &key, bool value) callback.
   */
  template<typename F> void add_custom_binary_sensor_callback(F &&callback) {
    this->custom_binary_sensor_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR

#ifdef USE_NEXTION_TRIGGER_CUSTOM_SENSOR
  /** Add a callback to be notified when Nextion sends a custom sensor protocol frame (0x91).
   *
   * This callback is invoked when a Nextion custom sensor frame is received,
   * providing the component name as the key and the decoded integer value.
   *
   * @param callback The void(StringRef key, int32_t value) callback.
   */
  template<typename F> void add_custom_sensor_callback(F &&callback) {
    this->custom_sensor_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SENSOR

#ifdef USE_NEXTION_TRIGGER_CUSTOM_SWITCH
  /** Add a callback to be notified when Nextion sends a custom switch protocol frame (0x90).
   *
   * This callback is invoked when a Nextion custom switch frame is received,
   * providing the component name as the key and the decoded boolean value.
   *
   * @param callback The void(const StringRef &key, bool value) callback.
   */
  template<typename F> void add_custom_switch_callback(F &&callback) {
    this->custom_switch_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SWITCH

#ifdef USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR
  /** Add a callback to be notified when Nextion sends a custom text sensor protocol frame (0x92).
   *
   * This callback is invoked when a Nextion custom text sensor frame is received,
   * providing the component name as the key and the decoded text value.
   *
   * @param callback The void(const StringRef &key, const StringRef &value) callback.
   */
  template<typename F> void add_custom_text_sensor_callback(F &&callback) {
    this->custom_text_sensor_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR

  void update_all_components();

  /**
   * @brief Set the nextion sensor state object.
   *
   * @param[in] queue_type
   * Index of NextionQueueType.
   *
   * @param[in] name
   * Component/variable name.
   *
   * @param[in] state
   * State to set.
   */
  void set_nextion_sensor_state(int queue_type, const std::string &name, float state);
  void set_nextion_sensor_state(NextionQueueType queue_type, const std::string &name, float state);
  void set_nextion_text_state(const std::string &name, const std::string &state);

  void add_no_result_to_queue_with_set(NextionComponentBase *component, int32_t state_value) override;
  void add_no_result_to_queue_with_set(const std::string &variable_name, const std::string &variable_name_to_send,
                                       int32_t state_value) override;

  void add_no_result_to_queue_with_set(NextionComponentBase *component, const std::string &state_value) override;
  void add_no_result_to_queue_with_set(const std::string &variable_name, const std::string &variable_name_to_send,
                                       const std::string &state_value) override;

  void add_to_get_queue(NextionComponentBase *component) override;

#ifdef USE_NEXTION_WAVEFORM
  void add_addt_command_to_queue(NextionComponentBase *component) override;
#endif  // USE_NEXTION_WAVEFORM

  void update_components_by_prefix(const std::string &prefix);

  /**
   * Set the touch sleep timeout of the display using the `thsp` command.
   *
   * Sets internal No-touch-then-sleep timer to specified value in seconds.
   * Nextion will auto-enter sleep mode if and when this timer expires.
   *
   * @param touch_sleep_timeout Timeout in seconds.
   *                           Range: 3 to 65535 seconds (minimum 3 seconds, maximum ~18 hours 12 minutes 15 seconds)
   *                           Use 0 to disable touch sleep timeout.
   *
   * @note Once `thsp` is set, it will persist until reboot or reset. The Nextion device
   *       needs to exit sleep mode to issue `thsp=0` to disable sleep on no touch.
   *
   * @note The display will only wake up by a restart or by setting up `thup` (auto wake on touch).
   *       See set_auto_wake_on_touch() to configure wake behavior.
   *
   * Example:
   * ```cpp
   * // Set 30 second touch timeout
   * it.set_touch_sleep_timeout(30);
   *
   * // Set maximum timeout (~18 hours)
   * it.set_touch_sleep_timeout(65535);
   *
   * // Disable touch sleep timeout
   * it.set_touch_sleep_timeout(0);
   * ```
   *
   * Related Nextion instruction: `thsp=<value>`
   *
   * @see set_auto_wake_on_touch() Configure automatic wake on touch
   * @see sleep() Manually control sleep state
   */
  void set_touch_sleep_timeout(uint16_t touch_sleep_timeout = 0);

  /**
   * Sets which page Nextion loads when exiting sleep mode. Note this can be set even when Nextion is in sleep mode.
   * @param wake_up_page The page id, from 0 to the last page in Nextion. Set 255 (not set to any existing page) to
   * wakes up to current page.
   *
   * Example:
   * ```cpp
   * it.set_wake_up_page(2);
   * ```
   *
   * The display will wake up to page 2.
   */
  void set_wake_up_page(uint8_t wake_up_page = 255);

#ifdef USE_NEXTION_CONF_START_UP_PAGE
  /**
   * Sets which page Nextion loads when connecting to ESPHome.
   * @param start_up_page The page id, from 0 to the last page in Nextion. Set 255 (not set to any existing page) to
   * wakes up to current page.
   *
   * Example:
   * ```cpp
   * it.set_start_up_page(2);
   * ```
   *
   * The display will go to page 2 when it establishes a connection to ESPHome.
   */
  void set_start_up_page(uint8_t start_up_page = 255) { this->start_up_page_ = start_up_page; }
#endif  // USE_NEXTION_CONF_START_UP_PAGE

  /**
   * Sets if Nextion should auto-wake from sleep when touch press occurs.
   * @param auto_wake_on_touch True or false. When auto_wake is true and Nextion is in sleep mode,
   * the first touch will only trigger the auto wake mode and not trigger a Touch Event.
   *
   * Example:
   * ```cpp
   * it.set_auto_wake_on_touch(true);
   * ```
   *
   * The display will wake up by touch.
   */
  void set_auto_wake_on_touch(bool auto_wake_on_touch);

  /**
   * @brief Retrieves the number of commands pending in the Nextion command queue.
   *
   * This function returns the current count of commands that have been queued but not yet processed
   * for the Nextion display. The Nextion command queue is used to store commands that are sent to
   * the Nextion display for various operations like updating the display, changing interface elements,
   * or other interactive features. A larger queue size might indicate a higher processing time or potential
   * delays in command execution. This function is useful for monitoring the command flow and managing
   * the execution efficiency of the Nextion display interface.
   *
   * @return size_t The number of commands currently in the Nextion queue. This count includes all commands
   *                that have been added to the queue and are awaiting processing.
   */
  size_t queue_size() { return this->nextion_queue_.size(); }

  /**
   * @brief Check if the TFT update process is currently running.
   *
   * This method provides a way to determine if the Nextion display is in the
   * process of updating its TFT firmware. When a TFT update is in progress,
   * certain operations or commands may be restricted or could interfere with the
   * update process. By checking the state of the update process, the system can
   * make informed decisions about performing actions that involve communication
   * with the Nextion display.
   *
   * @return true if the TFT update process is active, indicating that the Nextion
   *         display is currently updating its firmware. This implies that caution
   *         should be taken with commands sent to the display to avoid interrupting
   *         the update process.
   * @return false if the TFT update process is not active, indicating that the Nextion
   *         display is not currently updating its firmware and is in a normal operational
   *         state, ready to receive and process commands as usual.
   */
  bool is_updating() override;

  /**
   * @brief Check if the Nextion display is successfully connected.
   *
   * This method returns whether a successful connection has been established with
   * the Nextion display. A connection is considered established when:
   *
   * - The initial handshake with the display is completed successfully, or
   * - The handshake is skipped via USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE flag
   *
   * The connection status is particularly useful when:
   * - Troubleshooting communication issues
   * - Ensuring the display is ready before sending commands
   * - Implementing connection-dependent behaviors
   *
   * @return true if the Nextion display is connected and ready to receive commands
   * @return false if the display is not yet connected or connection was lost
   */
  bool is_connected() { return this->connection_state_.is_connected_; }

  /**
   * @brief Set the maximum age for queue items
   * @param age_ms Maximum age in milliseconds before queue items are removed
   */
  inline void set_max_queue_age(uint16_t age_ms) { this->max_q_age_ms_ = age_ms; }

  /**
   * @brief Get the maximum age for queue items
   * @return Maximum age in milliseconds
   */
  inline uint16_t get_max_queue_age() const { return this->max_q_age_ms_; }

  /**
   * @brief Set the startup override timeout
   * @param timeout_ms Time in milliseconds to wait before forcing setup complete
   */
  inline void set_startup_override_ms(uint16_t timeout_ms) { this->startup_override_ms_ = timeout_ms; }

  /**
   * @brief Get the startup override timeout
   * @return Startup override timeout in milliseconds
   */
  inline uint16_t get_startup_override_ms() const { return this->startup_override_ms_; }

 protected:
#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
  uint16_t max_commands_per_loop_{1000};
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP
#ifdef USE_NEXTION_MAX_QUEUE_SIZE
  size_t max_queue_size_{0};
#endif  // USE_NEXTION_MAX_QUEUE_SIZE

#ifdef USE_NEXTION_COMMAND_SPACING
  NextionCommandPacer command_pacer_{0};

  /// Plans a timeout in wait_ms that sends held-back commands and waveforms as loop() does, unless one is planned
  void plan_pacer_wake_(uint32_t wait_ms);
  /// Whether the pacer holds the next command back now; if so, a wake-up is planned for when it may go out
  bool hold_for_pacer_(uint32_t now);

#ifdef USE_NEXTION_RX_QUIET_WAIT
  /// Milliseconds until the display has sent nothing for RX_QUIET_MS, 0 if a command may go out now
  uint32_t rx_quiet_wait_ms_();
  /// Loop start time (App.get_loop_component_start_time()) of the pass that last read bytes from the display
  uint32_t last_rx_ms_{0};
#endif  // USE_NEXTION_RX_QUIET_WAIT

  /// Whether this display has a spacing above 0, which turns on the limits in must_hold_new_command_()
  bool spacing_enabled_() const { return this->command_pacer_.get_spacing() > 0; }

  /// Milliseconds until the pacer lets the next command out, 0 if it may go out now
  uint32_t pacer_wait_ms_(uint32_t now);

  /// Whether, with a spacing above 0, the queue holds MAX_UNANSWERED_COMMANDS entries
  bool unanswered_limit_reached_() const;

  /// Whether the front entry of the queue went out and waits for its answer
  bool front_is_sent_() const {
    return !this->nextion_queue_.empty() && this->nextion_queue_.front()->pending_command.empty();
  }

  /// Whether the front entry went out at least MAX_COMMAND_ANSWER_WAIT_MS ago and is still unanswered
  bool is_front_answer_lost_(uint32_t now) const;

  /// Drops the sent entries that are unanswered MAX_COMMAND_ANSWER_WAIT_MS after they went out, with the older ones
  void drop_lost_commands_();

  /// Whether a new command must wait in the queue instead of going out right away
  bool must_hold_new_command_() const;

  /// Whether the display sent something that loop() has not read or handled yet
  bool has_unhandled_answers_();

  /**
   * @brief Process any commands in the queue that are pending due to command spacing or a waveform transfer
   *
   * With a spacing above 0 it first drops the sent entries still unanswered after MAX_COMMAND_ANSWER_WAIT_MS. Then
   * it walks the queue, skips the entries that went out, and sends the held ones in order. It stops at a waiting
   * waveform, at MAX_UNANSWERED_COMMANDS unanswered entries, at the loop limit or when the spacing has not elapsed.
   *
   * Called from loop() to retry sending commands that were held back (see must_hold_new_command_()), then the addt
   * of a waiting waveform. A timeout calls it too when the spacing has elapsed before the next loop pass.
   */
  void process_pending_in_queue_();

  /// Whether an addt went out and the display has not answered it with 0xFE yet. The display takes the bytes after its
  /// 0xFE as waveform values, so nothing else may go out before them.
  bool is_addt_sent_() const {
#ifdef USE_NEXTION_WAVEFORM
    // queue_time is 0 until the addt goes out
    return !this->waveform_queue_.empty() && this->waveform_queue_.front()->queue_time != 0;
#else   // USE_NEXTION_WAVEFORM
    return false;
#endif  // USE_NEXTION_WAVEFORM
  }

  /// Whether older commands still wait to go out, an addt waits for its 0xFE, or the filler for a lost 0xFE waits for
  /// its error
  bool must_queue_commands_() const {
    return this->has_unsent_commands_() || this->is_addt_sent_() || this->connection_state_.waveform_filler_pending_;
  }

#ifdef USE_NEXTION_WAVEFORM
  /// When the waveform values last went out
  uint32_t values_sent_time_{0};
#endif  // USE_NEXTION_WAVEFORM

  /**
   * @brief Whether the queue still holds a command that has not reached the wire.
   *
   * The queue is kept in transmit order, so anything still waiting sits at the back.
   */
  bool has_unsent_commands_() const {
    return !this->nextion_queue_.empty() && this->nextion_queue_.back() != nullptr &&
           !this->nextion_queue_.back()->pending_command.empty();
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  std::list<NextionQueue *> nextion_queue_;
  using QueueIterator = std::list<NextionQueue *>::iterator;
  /// Removes the entry at `it`, answered or dropped, and returns the entry after it
  QueueIterator erase_queue_entry_(QueueIterator it);
  /// erase_queue_entry_() for an entry dropped without its answer; moves `it` to the next entry and returns whether
  /// the dropped one was a setup command
  bool drop_queue_entry_(QueueIterator &it);
#ifdef USE_NEXTION_WAVEFORM
  /// Fixed-size ring buffer for waveform queue. Nextion supports at most 4 waveform
  /// channels (IDs 0-3), so 4 entries is both the correct maximum and a safe default.
  StaticRingBuffer<NextionQueue *, 4> waveform_queue_;
  /// Releases the entry at the front of waveform_queue_ and removes it
  void pop_waveform_entry_();
  /// Releases every entry of waveform_queue_ and empties it
  void clear_waveform_queue_();
  /// pop_waveform_entry_() for an addt that sent no values; they stay in the sensor's buffer
  void drop_waveform_entry_();
  /// The display sent 0xFE: the values the addt announced go out
  void send_waveform_values_();
#ifdef USE_NEXTION_COMMAND_SPACING
  /// is_addt_sent_(), but removes the entry of an addt whose 0xFE is taken as lost, see MAX_ADDT_WAIT_MS, and sends
  /// filler for the values it announced. Also holds the commands while the filler's error may come.
  bool must_wait_for_waveform_();
#endif  // USE_NEXTION_COMMAND_SPACING
#endif  // USE_NEXTION_WAVEFORM
  uint16_t recv_ret_string_(std::string &response, uint32_t timeout, bool recv_flag);
  void all_components_send_state_(bool force_update = false);
  uint32_t comok_sent_ = 0;
  bool remove_from_q_(bool report_empty = true);
  void release_queue_entry_(NextionQueue *nb);
  NextionQueue *make_no_result_entry_(const std::string &variable_name);

  /// Payload for deliver_queue_response_(): either a numeric (0x71) or string (0x70) return value.
  struct NextionQueueResponse {
    bool is_string;
    int int_value;
    const std::string *str_value;
  };
  /// Deliver a 0x70/0x71 response to the first query in the queue that was sent and expects a value, then
  /// remove that query. NO_RESULT entries are skipped (their own 0x01 ACK removes them), as are entries whose
  /// command is still waiting to be sent. Invalid entries are dropped. If the first query has the wrong type
  /// (for example a numeric return for a TEXT_SENSOR), it is removed without a state update. A raw "get" sent
  /// with send_command() counts as a query, and its value is dropped.
  void deliver_queue_response_(const LogString *response_name, const NextionQueueResponse &resp);
  void set_numeric_return_(int value);
  void set_string_return_(const std::string &value);

  /**
   * @brief Status flags for Nextion display state management
   *
   * Uses bitfields to pack the boolean states into two bytes instead of one byte per flag.
   */
  struct {
    uint8_t is_connected_ : 1;              ///< Connection established with Nextion display
    uint8_t sent_setup_commands_ : 1;       ///< Initial setup commands have been sent
    uint8_t ignore_is_setup_ : 1;           ///< Temporarily ignore setup state for special operations
    uint8_t nextion_reports_is_setup_ : 1;  ///< Nextion has reported successful initialization
    uint8_t is_updating_ : 1;               ///< TFT firmware update is currently in progress
    uint8_t auto_wake_on_touch_ : 1;        ///< Display should wake automatically on touch (default: true)
    uint8_t waveform_done_pending_ : 1;     ///< Waveform values went out and their 0xFD has not come yet
    uint8_t startup_message_seen_ : 1;      ///< The last message was 0x00 0x00 0x00, after the first setup
    uint8_t waveform_filler_pending_ : 1;   ///< The filler for a lost 0xFE went out, and its error may still come
  } connection_state_{};                    ///< Zero-initialized status flags (all start as false)
#ifdef USE_NEXTION_WAVEFORM
  /// The number of values the addt at the front of waveform_queue_ announced; only that one can be out. After its 0xFE,
  /// the number of values that went out.
  uint8_t addt_count_{0};
#endif  // USE_NEXTION_WAVEFORM

  /// Sends bkcmd=3 and the configured brightness, start page, wake-up page, touch timeout and wake on touch
  void send_setup_commands_();
  /// The display restarted while this device kept running and has lost those settings
  void handle_display_restart_();
  /// The display is awake again: the wake callbacks run, and values that changed meanwhile go out
  void woke_up_();
  void process_nextion_commands_();
  void process_serial_();
  /// Reads and handles what the display sent, then drops expired queue entries; loop() and the pacer wake-up do it
  /// before they send
  void read_answers_and_purge_();
  /// Drop queue entries older than max_q_age_ms_. Called from loop() so it also runs when the
  /// display sends no data at all (disconnected or asleep), which would otherwise grow the queue
  /// without bound.
  void purge_stale_queue_entries_();
  /// Warns about the setup commands removed without an answer, then ends the setup if nothing else waits
  void finish_setup_after_lost_(size_t unanswered_setup);
  /// Marks the display set up once the setup commands are sent and no queue entry waits for an answer
  void finish_setup_if_answered_();
  uint16_t touch_sleep_timeout_ = 0;
  uint8_t wake_up_page_ = 255;
#ifdef USE_NEXTION_CONF_START_UP_PAGE
  uint8_t start_up_page_ = 255;
#endif  // USE_NEXTION_CONF_START_UP_PAGE
  bool auto_wake_on_touch_ = true;

  /**
   * Manually send a raw command to the display and don't wait for an acknowledgement packet.
   * @param command The command to write, for example "vis b0,0".
   */
  bool send_command_(const std::string &command);
  /// Writes the command and the three 0xFF that end it, without the checks of send_command_()
  void write_command_(const char *command);
  void add_no_result_to_queue_(const std::string &variable_name);
  bool add_no_result_to_queue_with_ignore_sleep_printf_(const std::string &variable_name, const char *format, ...)
      __attribute__((format(printf, 3, 4)));
  void add_no_result_to_queue_with_command_(const std::string &variable_name, const std::string &command);

#ifdef USE_NEXTION_COMMAND_SPACING
  /**
   * @brief Add a command to the Nextion queue with a pending command for retry
   *
   * This method creates a queue entry for a command that must_hold_new_command_() or the pacer held back.
   * The command string is stored in the queue item's pending_command field so it can
   * be retried later when spacing allows. This ensures commands are not lost when
   * sent too quickly.
   *
   * If the max_queue_size limit is configured and reached, the command will be dropped.
   *
   * @param variable_name Name of the variable or component associated with the command
   * @param command The actual command string to be sent when spacing allows
   */
  void add_no_result_to_queue_with_pending_command_(const std::string &variable_name, const std::string &command);
#endif  // USE_NEXTION_COMMAND_SPACING

  bool add_no_result_to_queue_with_printf_(const std::string &variable_name, const char *format, ...)
      __attribute__((format(printf, 3, 4)));

  void add_no_result_to_queue_with_set_internal_(const std::string &variable_name,
                                                 const std::string &variable_name_to_send, int32_t state_value,
                                                 bool is_sleep_safe = false);

  void add_no_result_to_queue_with_set_internal_(const std::string &variable_name,
                                                 const std::string &variable_name_to_send,
                                                 const std::string &state_value, bool is_sleep_safe = false);

#ifdef USE_NEXTION_WAVEFORM
  void check_pending_waveform_();
#endif  // USE_NEXTION_WAVEFORM

#ifdef USE_NEXTION_TFT_UPLOAD
#ifdef USE_ESP8266
  WiFiClient *wifi_client_{nullptr};
  BearSSL::WiFiClientSecure *wifi_client_secure_{nullptr};
  WiFiClient *get_wifi_client_();
#endif  // USE_ESP8266
  std::string tft_url_;
  uint32_t content_length_ = 0;
  int tft_size_ = 0;
  uint32_t original_baud_rate_ = 0;
  bool upload_first_chunk_sent_ = false;
  uint16_t tft_upload_http_timeout_{4500};  ///< HTTP timeout in ms (default: 4.5s)
  uint8_t tft_upload_http_retries_{5};      ///< HTTP retry count (default: 5)

#ifdef USE_ESP32
  uint32_t tft_upload_watchdog_timeout_{0};     ///< WDT timeout in ms (0 = no adjustment)
  uint16_t tft_upload_http_buffer_size_tx_{0};  ///< HTTP TX buffer in bytes (0 = ESP-IDF default)

  /**
   * will request 4096 bytes chunks from the web server
   * and send each to Nextion
   * @param esp_http_client_handle_t http_client HTTP client handler.
   * @param int range_start Position of next byte to transfer.
   * @return position of last byte transferred, -1 for failure.
   */
  int upload_by_chunks_(esp_http_client_handle_t http_client, uint32_t &range_start);
#elif defined(USE_ESP8266) || defined(USE_LIBRETINY)
  /**
   * will request chunk_size chunks from the web server
   * and send each to the nextion
   * @param HTTPClient http_client HTTP client handler.
   * @param int range_start Position of next byte to transfer.
   * @return position of last byte transferred, -1 for failure.
   */
  int upload_by_chunks_(HTTPClient &http_client, uint32_t &range_start);
#endif  // USE_ESP32 vs USE_ESP8266/USE_LIBRETINY

  /**
   * Ends the upload process, restart Nextion and, if successful,
   * restarts ESP
   * @param bool url successful True: Transfer completed successfully, False: Transfer failed.
   * @return bool True: Transfer completed successfully, False: Transfer failed.
   */
  bool upload_end_(bool successful);

#endif  // USE_NEXTION_TFT_UPLOAD

  bool check_connect_();

  CallbackManager<void()> setup_callback_{};
  CallbackManager<void()> sleep_callback_{};
  CallbackManager<void()> wake_callback_{};
  CallbackManager<void(uint8_t)> page_callback_{};
  CallbackManager<void(uint8_t, uint8_t, bool)> touch_callback_{};
  CallbackManager<void()> buffer_overflow_callback_{};
#ifdef USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR
  CallbackManager<void(StringRef, bool)> custom_binary_sensor_callback_{};
#endif  // USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR
#ifdef USE_NEXTION_TRIGGER_CUSTOM_SENSOR
  CallbackManager<void(StringRef, int32_t)> custom_sensor_callback_{};
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SENSOR
#ifdef USE_NEXTION_TRIGGER_CUSTOM_SWITCH
  CallbackManager<void(StringRef, bool)> custom_switch_callback_{};
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SWITCH
#ifdef USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR
  CallbackManager<void(StringRef, StringRef)> custom_text_sensor_callback_{};
#endif  // USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR

  nextion_writer_t writer_;
  optional<float> brightness_;

  // Device info populated from comok response (fixed-size, no heap allocation).
  // Sizes derived from Nextion Upload Protocol documentation and observed hardware.
  static constexpr size_t NEXTION_MODEL_MAX = 24;   ///< Max observed ~18 chars from product numbering rules
  static constexpr size_t NEXTION_FW_MAX = 7;       ///< 'S' prefix + integer (e.g. 'S99' or `123`)
  static constexpr size_t NEXTION_SERIAL_MAX = 20;  ///< Consistently 16 hex chars across all documented examples
  char device_model_[NEXTION_MODEL_MAX + 1]{};
  char firmware_version_[NEXTION_FW_MAX + 1]{};
  char serial_number_[NEXTION_SERIAL_MAX + 1]{};
  uint32_t flash_size_ = 0;  ///< Flash size in bytes — plain integer, no string needed

  void remove_front_no_sensors_();

#ifdef NEXTION_PROTOCOL_LOG
  void print_queue_members_();
#endif  // NEXTION_PROTOCOL_LOG
  void reset_(bool reset_nextion = true);

  std::string command_data_;
  uint32_t started_ms_ = 0;

  uint16_t startup_override_ms_ = 8000;  ///< Timeout before forcing setup complete
  uint16_t max_q_age_ms_ = 8000;         ///< Maximum age for queue items in ms
};

}  // namespace esphome::nextion
