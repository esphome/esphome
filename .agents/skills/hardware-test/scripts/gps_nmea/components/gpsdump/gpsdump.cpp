#include "gpsdump.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>

#include "esphome/core/log.h"

namespace esphome::gpsdump {

void GPSDump::setup() {
  this->set_interval(10000, [this]() {
    ESP_LOGI("L", "gga=%" PRIu32 " missed=%" PRIu32 " odd=%" PRIu32, this->gga_, this->missed_, this->odd_);
  });
#if defined(USE_GPS_FIELD_AGE) || defined(USE_GEOLOCATION_FIELD_AGE)
  this->set_interval(500, [this]() {
    ESP_LOGI("A", "loc=%" PRIu32 " sat=%" PRIu32 " time=%" PRIu32 " geo=%" PRIu32 " date=%" PRIu32,
             this->get_age(gps::GPS_FIELD_LOCATION), this->get_age(gps::GPS_FIELD_SATELLITES),
             this->get_age(gps::GPS_FIELD_TIME), this->get_age(gps::GPS_FIELD_GEOID_SEPARATION),
             this->get_age(gps::GPS_FIELD_DATE));
  });
#endif
}

void GPSDump::on_update(const gps::GPSData &d) {
  if (d.is_updated(gps::GPS_FIELD_ALTITUDE)) {
    this->gga_++;
    const int32_t step = d.altitude_e3 - this->last_alt_e3_;
    if (this->gga_ > 1) {
      // odd: a step that is not a whole number of epochs (repeated, backwards, a marker value or a long gap)
      if (step >= 10 && step <= 10000 && step % 10 == 0) {
        this->missed_ += step / 10 - 1;
      } else {
        this->odd_++;
      }
    }
    this->last_alt_e3_ = d.altitude_e3;
  }
  char lat[16], lon[16], alt[16], kn[16], crs[16], hdop[16];
  dec_(lat, sizeof(lat), d.latitude_e7, 7);
  dec_(lon, sizeof(lon), d.longitude_e7, 7);
  dec_(alt, sizeof(alt), d.altitude_e3, 3);
  dec_(kn, sizeof(kn), d.speed_e3, 3);
  dec_(crs, sizeof(crs), d.course_e2, 2);
  dec_(hdop, sizeof(hdop), d.hdop_e2, 2);
// USE_GEOLOCATION_* once gps moves onto the geolocation hub (esphome#23293)
#if (defined(USE_GPS_MILLISECOND) || defined(USE_GEOLOCATION_MILLISECOND)) && \
    (defined(USE_GPS_GEOID_SEPARATION) || defined(USE_GEOLOCATION_GEOID_SEPARATION))
  char geoid[16];
  dec_(geoid, sizeof(geoid), d.geoid_separation_e3, 3);
  ESP_LOGD("D",
           "t=%02u%02u%02u d=%02u%02u%02u lat=%s lon=%s alt=%s kn=%s crs=%s sat=%u hdop=%s v=%04X ms=%u geoid=%s "
           "gs=%.9g",
           d.hour, d.minute, d.second, d.day, d.month, d.year % 100, lat, lon, alt, kn, crs, d.satellites, hdop,
           d.valid, d.millisecond, geoid, d.has(gps::GPS_FIELD_GEOID_SEPARATION) ? d.geoid_separation() : NAN);
#else
  ESP_LOGD("D", "t=%02u%02u%02u d=%02u%02u%02u lat=%s lon=%s alt=%s kn=%s crs=%s sat=%u hdop=%s v=%04X", d.hour,
           d.minute, d.second, d.day, d.month, d.year % 100, lat, lon, alt, kn, crs, d.satellites, hdop, d.valid);
#endif
}

void GPSDump::dec_(char *out, size_t n, int64_t v, int places) {
  int64_t scale = 1;
  for (int i = 0; i < places; i++)
    scale *= 10;
  const int64_t a = v < 0 ? -v : v;
  snprintf(out, n, "%s%" PRId64 ".%0*" PRId64, v < 0 ? "-" : "", a / scale, places, a % scale);
}

}  // namespace esphome::gpsdump
