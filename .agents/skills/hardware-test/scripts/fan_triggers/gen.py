"""Write fncommon.yaml: template fan F with all six change triggers, bench fans BT (six triggers) and BN (none)."""

import pathlib


def L(msg: str, args: str = "") -> str:
    a = f", {args}" if args else ""
    return f'ESP_LOGI("ftrig", "{msg} t=%u"{a}, (unsigned) millis());'


body = (
    """esphome:
  name: ${name}
  on_boot:
    - priority: -100
      then:
        - lambda: 'ESP_LOGI("ftrig", "BOOTDONE");'
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  power_save_mode: none
api:
  reboot_timeout: 0s
logger:
  logs:
    fan: INFO
    template.fan: INFO
globals:
  - id: bench_fired
    type: int
    initial_value: '0'
button:
  - platform: restart
    name: Restart
  - platform: template
    name: Republish3
    on_press:
      - lambda: 'for (int i = 0; i < 3; i++) id(f).publish_state();'
  - platform: template
    name: Bench
    on_press:
      - lambda: |-
          static constexpr int N = 10000;
          fan::Fan *fans[2] = {id(bench_t), id(bench_n)};
          const char *names[2] = {"T", "N"};
          const uint32_t hz = arch_get_cpu_freq_hz();
          for (auto *x : fans) { x->state = true; x->speed = 2; x->publish_state(); }
          int fired0 = id(bench_fired);
          for (int run = 0; run < 7; run++) {
            for (int k = 0; k < 2; k++) {
              auto *x = fans[k];
              App.feed_wdt();
              uint32_t start = arch_get_cpu_cycle_count();
              for (int i = 0; i < N; i++) x->publish_state();
              uint32_t cyc = arch_get_cpu_cycle_count() - start;
              ESP_LOGI("bench", "BENCH run=%d fan=%s cyc_per=%u.%02u us_total=%u", run, names[k], (unsigned) (cyc / N),
                       (unsigned) ((cyc % N) * 100 / N), (unsigned) ((uint64_t) cyc * 1000000ULL / hz));
              App.feed_wdt();
            }
          }
          ESP_LOGI("bench", "BENCH done fired_during=%d hz=%u", id(bench_fired) - fired0, (unsigned) hz);
fan:
  - platform: template
    id: f
    name: Fan
    speed_count: 5
    has_direction: true
    has_oscillating: true
    preset_modes: [eco, boost]
    restore_mode: RESTORE_DEFAULT_OFF
    on_turn_on:
      - lambda: |-
          static int n = 0;
          """
    + L("FTRIG on n=%d osc=%d", "++n, id(f).oscillating")
    + """
          if (!id(f).oscillating) {
            ESP_LOGI("ftrig", "CHAIN on sets oscillating");
            id(f).make_call().set_oscillating(true).perform();
          }
    on_turn_off:
      - lambda: |-
          static int n = 0;
          """
    + L("FTRIG off n=%d", "++n")
    + """
      - delay: 300ms
      - lambda: 'ESP_LOGI("ftrig", "FTRIG off still state=%d", id(f).state);'
    on_direction_set:
      - lambda: |-
          static int n = 0;
          """
    + L("FTRIG dir n=%d x=%d", "++n, (int) x")
    + """
    on_oscillating_set:
      - lambda: |-
          static int n = 0;
          """
    + L("FTRIG osc n=%d x=%d", "++n, (int) x")
    + """
    on_speed_set:
      - then:
          - lambda: |-
              static int n = 0;
              """
    + L("FTRIG speedA n=%d x=%d", "++n, x")
    + """
      - then:
          - lambda: |-
              static int n = 0;
              """
    + L("FTRIG speedB n=%d x=%d", "++n, x")
    + """
      - then:
          - lambda: |-
              if (x == 2) {
                ESP_LOGI("ftrig", "CHAIN speedC sets speed 3");
                id(f).make_call().set_speed(3).perform();
              }
          - lambda: |-
              """
    + L("FTRIG speedC x=%d now=%d", "x, id(f).speed")
    + """
      - then:
          - delay: 200ms
          - lambda: |-
              """
    + L("FTRIG speedD delayed x=%d now=%d", "x, id(f).speed")
    + """
    on_preset_set:
      - lambda: |-
          static int n = 0;
          """
    + L("FTRIG preset n=%d x='%s'", "++n, x.c_str()")
    + """
  - platform: template
    id: bench_t
    name: BenchT
    internal: true
    speed_count: 5
    has_direction: true
    has_oscillating: true
    preset_modes: [eco, boost]
    restore_mode: NO_RESTORE
"""
)
for t in [
    "on_turn_on",
    "on_turn_off",
    "on_direction_set",
    "on_oscillating_set",
    "on_speed_set",
    "on_preset_set",
]:
    body += f"    {t}:\n      - lambda: 'id(bench_fired)++;'\n"
body += """  - platform: template
    id: bench_n
    name: BenchN
    internal: true
    speed_count: 5
    has_direction: true
    has_oscillating: true
    preset_modes: [eco, boost]
    restore_mode: NO_RESTORE
"""
pathlib.Path("fncommon.yaml").write_text(body, encoding="utf-8")
