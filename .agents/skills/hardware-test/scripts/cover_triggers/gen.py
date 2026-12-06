"""Write cvcommon.yaml: covers with all five triggers each logging a counted line."""

import pathlib

TRIGS = ["on_opened", "on_closed", "on_opening", "on_closing", "on_idle"]


def trig_block(
    cover: str, extra: dict[str, list[str]] | None = None, indent: str = "    "
) -> str:
    out = []
    for t in TRIGS:
        short = t[3:]
        out.append(f"{indent}{t}:")
        out.append(f"{indent}  - lambda: |-")
        out.append(f"{indent}      static int n = 0;")
        out.append(
            f'{indent}      ESP_LOGI("trig", "TRIG {cover} {short} n=%d t=%u", ++n, (unsigned) millis());'
        )
        out.extend(f"{indent}{line}" for line in (extra or {}).get(t, []))
    return "\n".join(out)


head = """esphome:
  name: ${name}
  on_boot:
    - priority: -100
      then:
        - lambda: 'ESP_LOGI("trig", "BOOTDONE");'
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  power_save_mode: none
api:
  reboot_timeout: 0s
logger:
  logs:
    cover: INFO
    template.cover: INFO
globals:
  - id: target
    type: float
    initial_value: '0.0'
  - id: reenter
    type: bool
    initial_value: 'false'
switch:
  - platform: template
    name: Reenter
    optimistic: true
    restore_mode: ALWAYS_OFF
    on_turn_on:
      - lambda: 'id(reenter) = true;'
    on_turn_off:
      - lambda: 'id(reenter) = false;'
button:
  - platform: restart
    name: Restart
  - platform: template
    name: Republish3
    on_press:
      - lambda: |-
          for (int i = 0; i < 3; i++) id(blind).publish_state();
  - platform: template
    name: RepublishTilt
    on_press:
      - lambda: |-
          id(blind).tilt = id(blind).tilt > 0.5f ? 0.1f : 0.9f;
          id(blind).publish_state();
  - platform: template
    name: JumpOpen
    on_press:
      - lambda: |-
          id(blind).position = 1.0f; id(blind).current_operation = cover::COVER_OPERATION_IDLE; id(target) = 1.0f;
          id(blind).publish_state();
  - platform: template
    name: JumpClosed
    on_press:
      - lambda: |-
          id(blind).position = 0.0f; id(blind).current_operation = cover::COVER_OPERATION_IDLE; id(target) = 0.0f;
          id(blind).publish_state();
  - platform: template
    name: OpenWhileMoving
    on_press:
      - lambda: |-
          id(blind).position = 1.0f; id(blind).current_operation = cover::COVER_OPERATION_OPENING;
          id(blind).publish_state();
          id(blind).current_operation = cover::COVER_OPERATION_IDLE; id(target) = 1.0f;
          id(blind).publish_state();
script:
  - id: tilt_kick
    mode: single
    then:
      - lambda: |-
          ESP_LOGI("trig", "KICK tilt republish");
          id(blind).tilt = 0.25f;
          id(blind).publish_state();
interval:
  - interval: 100ms
    then:
      - lambda: |-
          auto *c = id(blind);
          if (c->current_operation == cover::COVER_OPERATION_IDLE) return;
          float d = id(target) - c->position;
          if (fabsf(d) <= 0.02f) {
            c->position = id(target);
            c->current_operation = cover::COVER_OPERATION_IDLE;
          } else {
            c->position += d > 0 ? 0.02f : -0.02f;
          }
          c->publish_state();
cover:
  - platform: template
    id: blind
    name: Blind
    has_position: true
    optimistic: false
    restore_mode: RESTORE
    open_action:
      - lambda: |-
          id(target) = 1.0f;
          if (id(blind).position != 1.0f) id(blind).current_operation = cover::COVER_OPERATION_OPENING;
    close_action:
      - lambda: |-
          id(target) = 0.0f;
          if (id(blind).position != 0.0f) id(blind).current_operation = cover::COVER_OPERATION_CLOSING;
    stop_action:
      - lambda: |-
          id(target) = id(blind).position;
          id(blind).current_operation = cover::COVER_OPERATION_IDLE;
    position_action:
      - lambda: |-
          id(target) = pos;
          if (pos > id(blind).position) id(blind).current_operation = cover::COVER_OPERATION_OPENING;
          else if (pos < id(blind).position) id(blind).current_operation = cover::COVER_OPERATION_CLOSING;
    tilt_action:
      - lambda: 'id(blind).tilt = tilt;'
"""
extra_a = {
    "on_opened": ["  - script.execute: tilt_kick"],
    "on_opening": [
        "  - lambda: |-",
        '      if (id(reenter)) { ESP_LOGI("trig", "REENTER opening republish"); id(blind).publish_state(false); }',
    ],
}
body = head + trig_block("A", extra_a) + "\n"
body += (
    """  - platform: copy
    id: blind_copy
    name: Blind Copy
    source_id: blind
"""
    + trig_block("C")
    + "\n"
)
body += (
    """  - platform: template
    id: shade
    name: Shade
    optimistic: true
    assumed_state: true
    restore_mode: RESTORE
    open_action:
      - logger.log: shade open
    close_action:
      - logger.log: shade close
"""
    + trig_block("B")
    + "\n"
)
body += """  - platform: template
    id: republish
    name: Republish
    has_position: true
    optimistic: false
    restore_mode: NO_RESTORE
    on_opened:
      - lambda: |-
          static int n = 0;
          ESP_LOGI("trig", "TRIG P opened n=%d t=%u", ++n, (unsigned) millis());
          id(republish).current_operation = cover::COVER_OPERATION_CLOSING;
          id(republish).publish_state(false);
    on_closing:
      - lambda: |-
          static int n = 0;
          ESP_LOGI("trig", "TRIG P closing n=%d t=%u", ++n, (unsigned) millis());
    on_idle:
      - lambda: |-
          static int n = 0;
          ESP_LOGI("trig", "TRIG P idle n=%d t=%u", ++n, (unsigned) millis());
  - platform: template
    id: bench_t
    name: BenchT
    internal: true
    has_position: true
    restore_mode: NO_RESTORE
"""
for t in TRIGS:
    body += f"    {t}:\n      - lambda: 'id(bench_fired)++;'\n"
body += """  - platform: template
    id: bench_n
    name: BenchN
    internal: true
    has_position: true
    restore_mode: NO_RESTORE
"""
body = body.replace(
    "globals:\n",
    """globals:
  - id: bench_fired
    type: int
    initial_value: '0'
""",
    1,
)
body = body.replace(
    "button:\n",
    """button:
  - platform: template
    name: RepublishFirst
    on_press:
      - lambda: |-
          ESP_LOGI("trig", "REPUBLISH first publish open idle");
          id(republish).position = 1.0f; id(republish).current_operation = cover::COVER_OPERATION_IDLE;
          id(republish).publish_state(false);
          ESP_LOGI("trig", "REPUBLISH end op=%u", (unsigned) id(republish).current_operation);
  - platform: template
    name: Bench
    on_press:
      - lambda: |-
          static constexpr int N = 10000;
          cover::Cover *covers[2] = {id(bench_t), id(bench_n)};
          const char *names[2] = {"T", "N"};
          const uint32_t hz = arch_get_cpu_freq_hz();
          for (auto *c : covers) { c->position = 0.3f; c->current_operation = cover::COVER_OPERATION_IDLE; c->publish_state(false); }
          int fired0 = id(bench_fired);
          for (int run = 0; run < 7; run++) {
            for (int k = 0; k < 2; k++) {
              for (int pat = 0; pat < 2; pat++) {
                auto *c = covers[k];
                App.feed_wdt();
                uint32_t start = arch_get_cpu_cycle_count();
                for (int i = 0; i < N; i++) {
                  if (pat == 1) c->position = (i & 1) ? 0.6f : 0.3f;
                  c->publish_state(false);
                }
                uint32_t cyc = arch_get_cpu_cycle_count() - start;
                c->position = 0.3f;
                ESP_LOGI("bench", "BENCH run=%d cover=%s pat=%s cyc_per=%u.%02u us_total=%u", run, names[k],
                         pat ? "move" : "same", (unsigned) (cyc / N), (unsigned) ((cyc % N) * 100 / N),
                         (unsigned) ((uint64_t) cyc * 1000000ULL / hz));
                App.feed_wdt();
              }
            }
          }
          ESP_LOGI("bench", "BENCH done fired_during=%d hz=%u", id(bench_fired) - fired0, (unsigned) hz);
""",
    1,
)
pathlib.Path("cvcommon.yaml").write_text(body, encoding="utf-8")
