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
#define CLOUD_CENTER_SITE_ID_MAX_LEN 64
#define CLOUD_CENTER_TOKEN_MAX_LEN 128
#define CLOUD_CENTER_ERROR_MAX_LEN 64

typedef struct {
  bool configured;
  char cloud_center_url[CLOUD_CENTER_URL_MAX_LEN];
  char site_id[CLOUD_CENTER_SITE_ID_MAX_LEN];
} cloud_center_config_t;

typedef struct {
  bool last_ok;
  char last_error[CLOUD_CENTER_ERROR_MAX_LEN];
  int64_t last_attempt_ms;
  int64_t last_success_ms;
} cloud_center_status_t;

/**
 * @brief  Start the always-on Cloud Center status HTTP server and the background
 *         registration task
 *
 * Serves a small status/config page (device's own station IP, port 8081) where an
 * operator can view/set the Cloud Center URL, site ID, and per-site registration
 * token. If no config is saved yet, the background task idles — the device stays
 * fully standalone-capable with no Cloud Center configured. Once configured, the
 * task self-registers this device with the Cloud Center (POST /device/register),
 * retrying on failure and re-announcing periodically as a heartbeat.
 *
 * Idempotent: safe to call again while already running.
 *
 * @return
 *      - ESP_OK  On success
 *      - Others  Failed to start the HTTP server
 */
esp_err_t cloud_center_client_start(void);

/**
 * @brief  Save Cloud Center config to NVS and trigger an immediate registration attempt
 *
 * @param[in]  url                 Cloud Center base URL, e.g. "http://192.168.1.50:8090"
 * @param[in]  site_id             Site ID this device belongs to (must already exist
 *                                 in the Cloud Center's sites.json)
 * @param[in]  registration_token  Plaintext per-site registration token
 *
 * @return
 *      - ESP_OK                 On success
 *      - ESP_ERR_INVALID_ARG    Missing or oversized field
 *      - Others                 Failed to write to NVS
 */
esp_err_t cloud_center_client_set_config(const char* url, const char* site_id, const char* registration_token);

/**
 * @brief  Get the currently saved Cloud Center config (registration token excluded)
 */
void cloud_center_client_get_config(cloud_center_config_t* out);

/**
 * @brief  Get the last registration attempt's outcome
 */
void cloud_center_client_get_status(cloud_center_status_t* out);

/**
 * @brief  Derive this site's MQTT broker URI from the configured Cloud Center URL
 *
 * The MQTT broker (Mosquitto, part of the site's webrtc_public_gateway stack) is assumed
 * to be reachable at the same host as the Cloud Center, on the standard MQTT port 1883 —
 * there is no separate, independently-configured broker address (that Kconfig option was
 * removed; a mismatched host between the two was a recurring source of "yourhost"/DNS
 * failures).
 *
 * @param[out]  out      Buffer to receive "mqtt://<host>:1883", or "" if no Cloud Center
 *                        URL is configured yet
 * @param[in]   out_len  Size of out
 */
void cloud_center_client_get_mqtt_broker_uri(char* out, size_t out_len);

#ifdef __cplusplus
}
#endif
