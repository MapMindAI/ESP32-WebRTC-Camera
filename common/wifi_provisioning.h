/* Wifi SoftAP provisioning

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Start the wifi setup SoftAP and its HTTP setup page
 *
 * Brings up an open SoftAP (SSID "ESP32Setup-XXYYZZ", from the station MAC) plus an HTTP
 * server on the AP's default address (192.168.4.1) so the user can scan for networks, pick
 * one, and submit a password. On submit the credentials are saved to NVS via
 * network_save_wifi_credentials() and the device reboots to reconnect as a station.
 *
 * Idempotent: safe to call again while already running.
 *
 * @return
 *      - ESP_OK  On success
 *      - Others  Failed to start the AP or HTTP server
 */
esp_err_t wifi_provisioning_start(void);

#ifdef __cplusplus
}
#endif
