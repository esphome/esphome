# gps NMEA parser fed from the host (esphome#23402, esphome#23427)

- Kit in `scripts/gps_nmea/` (no GPS module needed): `common.yaml` puts the gps UART on GPIO3 (UART0 RX) next to the
  logger on UART0 at the same baud, so `nmea_feed.py` writes NMEA into the board's USB bridge and reads the log on the
  same port. `components/gpsdump` is a GPSListener that logs a D line per GGA or RMC sentence (the parser's scaled
  integers as exact decimals, `v=` the valid bits) and an L line every 10 s (GGA count, epochs missed by the altitude
  step, odd steps that are not a whole number of epochs); the gps sensors log S lines and the gps time source a T
  line on each sync. `gpsdump: opt: true` compiles in field ages, milliseconds and the geoid separation
  (esphome#23427): `ms= geoid= gs=` on D lines and an A line of field ages every 500 ms.
  gpsdump accepts both the `USE_GPS_*` and the `USE_GEOLOCATION_*` define names (esphome#23293).
- Run: build `example-esp8266.yaml` or `example-esp32.yaml` (copy, set the name), upload, then
  `nmea_feed.py PORT OUT SCENARIO --reset` and `analyze.py OUT` (or `analyze_opt.py OUT` for `ms`, `geoid`, `age`).
  Every block sent is logged into OUT as `[feed] ...` and the exact expected values of each fix epoch as
  `[exp] ...`; `analyze.py` matches the last D line of each GPS second, gives the internal position error in metres,
  the S values' distance from float32 of the exact decimal in float32 steps, and every bad-input marker (altitude
  >= 7000 m, satellites >= 50, speed >= 700 kn) that reached the parser. Fix epochs must also set all eight valid
  bits; no-fix epochs before the first fix must set only satellites and HDOP, with no T line and no sensor position.
  A sensor state more than 2 float32 steps off, or a location age more than 1.5 s from the host time in `age`, fails
  too. Both analyzers print FAIL and exit 1 on any problem.
- Scenarios (made-up tracks): `values` (multi-talker epochs over both hemispheres, 5 and 7 minute decimals),
  `nofix` (receiver-clock no-fix data, a stale position, then a fix), `bad` and `bad2` (bad lines between good epochs,
  line ending and noise variants, stricter field checks), `time` (leap day and year end), `load` (10 Hz for
  `--seconds`, altitude +1 cm per epoch; set `logger: level: INFO` so only L lines go out), `ms`, `geoid`, `age`, and
  `replay` (`sim7670g-nofix-sample.nmea`, a no-fix recording from a SIM7670G).
- Scenarios that check a first value (geoid empty before any value, NaN at boot) need `--reset`, or the state left by
  the previous scenario hides it.
- Use a D1 mini for load counts: with 10 Hz input a NodeMCU's UART0 lost 0 to 70 epochs per 90 s run (the same on
  both heads), a D1 mini 0 to 1 per 600 s.
- An FTDI log path (M5Stack Atom Lite, 115200 only) garbles about 1 line in 50 while the host also writes; the
  device counters stay right, so count on the device, not by log lines.
- A SIM7670G with no fix sends RMC `V` dated 060180 and GGA quality 0 (TinyGPS++ read that date as 2080-01-06).
  Turn GNSS on with `AT+CGNSSPWR=1` and `AT+CGNSSTST=1`; `AT+CGNSSPORTSWITCH=0,1` sends the NMEA to the module UART
  (the gps component on the modem UART), `0,0` to the module's own USB NMEA port (for a recording). After an image
  that left the module in PPP/CMUX, it ignores AT on its UART: send `AT+CRESET` on the module's USB AT port first.
