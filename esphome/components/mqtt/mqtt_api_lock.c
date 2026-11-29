// esp-mqtt's client lock, which its public API does not expose. C, because the private header uses _Atomic.

// Compiled only with esp-mqtt's private headers (see mqtt/__init__.py); static analysis skips it
#ifdef USE_MQTT_IDF_API_LOCK_HEADERS

#include "mqtt_client_priv.h"

SemaphoreHandle_t esphome_mqtt_api_lock(esp_mqtt_client_handle_t client) { return client->api_lock; }

#endif  // USE_MQTT_IDF_API_LOCK_HEADERS
