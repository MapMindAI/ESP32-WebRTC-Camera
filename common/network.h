/* Network

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Max length of a wifi_sta_config_t ssid/password field, for callers validating
 *         user-supplied credentials (e.g. from the wifi_provisioning setup page) before
 *         handing them to network_save_wifi_credentials().
 */
#define NETWORK_WIFI_SSID_MAX_LEN 32
#define NETWORK_WIFI_PASSWORD_MAX_LEN 64

/**
 * @brief  Network connect callback
 */
typedef int (*network_connect_cb)(bool connected);

/**
 * @brief  Initialize network
 *
 * @param[in]  ssid      Wifi ssid
 * @param[in]  password  Wifi password
 * @param[in]  cb        Network connect callback
 *
 * @return
 *      - 0       On success
 *      - Others  Fail to initialized
 */
int network_init(const char* ssid, const char* password, network_connect_cb cb);

/**
 * @brief  Get current network mac
 *
 * @param[out]  mac  Network mac to store
 *
 * @return
 *      - 0       On success
 *      - Others  Fail to initialized
 */
int network_get_mac(uint8_t mac[6]);

/**
 * @brief  Check network connected or not
 *
 * @return
 *      - true   Network connected
 *      - false  Network disconnected
 */
bool network_is_connected(void);

/**
 * @brief  Connect wifi manually
 *
 * @param[in]  ssid      Wifi ssid
 * @param[in]  password  Wifi password
 *
 * @return
 *      - 0       On success
 *      - Others  Fail to connect
 */
int network_connect_wifi(const char* ssid, const char* password);

/**
 * @brief  Persist wifi credentials to NVS for use on the next boot
 *
 * @note  Does not affect the currently-running connection; callers that want the new
 *        credentials applied immediately should reboot (e.g. esp_restart()) afterwards.
 *
 * @param[in]  ssid      Wifi ssid, at most NETWORK_WIFI_SSID_MAX_LEN bytes
 * @param[in]  password  Wifi password, at most NETWORK_WIFI_PASSWORD_MAX_LEN bytes
 *
 * @return
 *      - 0       On success
 *      - Others  Invalid input or failure to write to NVS
 */
int network_save_wifi_credentials(const char* ssid, const char* password);

/**
 * @brief  Erase wifi credentials previously saved to NVS
 *
 * @note  Does not affect the currently-running connection or reboot the device; takes
 *        effect on the next boot, at which point network_init() finds no NVS credentials
 *        to load and connects with an empty ssid, which (after repeated failures) falls
 *        back to wifi_provisioning.
 *
 * @return
 *      - 0       On success
 *      - Others  Failed to erase
 */
int network_clear_wifi_credentials(void);

#ifdef __cplusplus
}
#endif
