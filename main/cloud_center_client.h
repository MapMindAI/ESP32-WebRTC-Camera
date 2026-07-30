/* Cloud Center device self-registration + on-device status page

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CLOUD_CENTER_URL_MAX_LEN 128
#define CLOUD_CENTER_ERROR_MAX_LEN 64
#define CLOUD_CENTER_MQTT_HOST_MAX_LEN 64
#define CLOUD_CENTER_MQTT_USERNAME_MAX_LEN 48
#define CLOUD_CENTER_MQTT_PASSWORD_MAX_LEN 48
#define CLOUD_CENTER_JANUS_URL_MAX_LEN 128
#define CLOUD_CENTER_JANUS_PIN_MAX_LEN 48

typedef struct {
  bool configured;
  char cloud_center_url[CLOUD_CENTER_URL_MAX_LEN];
} cloud_center_config_t;

typedef struct {
  bool last_ok;
  char last_error[CLOUD_CENTER_ERROR_MAX_LEN];
  int64_t last_attempt_ms;
  int64_t last_success_ms;
} cloud_center_status_t;

/**
 * @brief  Everything a device needs to connect, as handed back by
 *         POST /device/register (see doc/design.md §3) and saved to NVS.
 */
typedef struct {
  bool provisioned;
  char mqtt_host[CLOUD_CENTER_MQTT_HOST_MAX_LEN];
  uint16_t mqtt_port;
  char mqtt_username[CLOUD_CENTER_MQTT_USERNAME_MAX_LEN];
  char mqtt_password[CLOUD_CENTER_MQTT_PASSWORD_MAX_LEN];
  bool has_video;
  // Janus's plain HTTP long-poll REST endpoint (e.g. "http://host:8088/janus"),
  // NOT the WebSocket transport (8188) browsers use — two different Janus
  // transports onto the same room (doc/design.md §4.4).
  char janus_http_url[CLOUD_CENTER_JANUS_URL_MAX_LEN];
  uint32_t janus_room_id;
  char janus_room_pin[CLOUD_CENTER_JANUS_PIN_MAX_LEN];
} cloud_center_provisioning_t;

/**
 * @brief  Start the always-on Cloud Center status HTTP server and the background
 *         registration task
 *
 * Serves a small status/config page (device's own station IP, port 8081) where an
 * operator can view/set the Cloud Center URL. If no config is saved yet, the
 * background task idles — the device stays fully standalone-capable with no Cloud
 * Center configured. Once configured, the task self-registers this device with the
 * Cloud Center (POST /device/register) once, retrying on failure until it succeeds;
 * it does not repeat the call afterward (the Cloud Center tracks liveness from MQTT
 * traffic, not repeated registration — see doc/design.md §4.3).
 *
 * Idempotent: safe to call again while already running.
 *
 * @return
 *      - ESP_OK  On success
 *      - Others  Failed to start the HTTP server
 */
esp_err_t cloud_center_client_start(void);

/**
 * @brief  Save the Cloud Center URL to NVS and trigger an immediate registration attempt
 *
 * @param[in]  url  Cloud Center base URL, e.g. "http://192.168.1.50:8092" (the
 *                  LAN-only device-registration listener, not the dashboard port)
 *
 * @return
 *      - ESP_OK                 On success
 *      - ESP_ERR_INVALID_ARG    Missing or oversized field
 *      - Others                 Failed to write to NVS
 */
esp_err_t cloud_center_client_set_config(const char* url);

/**
 * @brief  Get the currently saved Cloud Center config
 */
void cloud_center_client_get_config(cloud_center_config_t* out);

/**
 * @brief  Get the last registration attempt's outcome
 */
void cloud_center_client_get_status(cloud_center_status_t* out);

/**
 * @brief  Get the saved provisioning data (MQTT/Janus connection info + credentials)
 *
 * @param[out]  out  Filled in regardless of return value (zeroed if not provisioned)
 * @return  true if this device has completed registration and has real credentials
 */
bool cloud_center_client_get_provisioning(cloud_center_provisioning_t* out);

/**
 * @brief  Monotonic counter, bumped every time a registration response is saved
 *
 * Callers (main.c's sync_mqtt_broker()) compare this against the last-seen value to
 * detect "credentials changed, restart the MQTT bridge" — a plain string-compare on
 * the broker URI can't detect a credential rotation against the same host:port.
 */
uint32_t cloud_center_client_get_provisioning_version(void);

/**
 * @brief  Discard saved provisioning and force an immediate re-registration attempt
 *
 * Used when saved MQTT credentials are rejected by the broker (doc/design.md §3 step
 * 8's self-heal path) — the device_id-based upsert on the backend makes re-registering
 * safe to retry any time.
 */
void cloud_center_client_force_reregister(void);

#ifdef __cplusplus
}
#endif
