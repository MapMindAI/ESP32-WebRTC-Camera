/* Minimal catch-all DNS server, used by wifi_provisioning's captive portal

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#pragma once

#include "esp_err.h"
#include "esp_netif_ip_addr.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Start a DNS server that answers every A query with the given IPv4 address
 *
 * Used to make phones/laptops joining the wifi_provisioning SoftAP auto-detect a captive
 * portal and pop open the setup page, regardless of what hostname they try to resolve.
 * Runs in its own task for the lifetime of the process; there is no stop function since the
 * device reboots once wifi_provisioning finishes (see wifi_provisioning_start()).
 *
 * @param[in]  ip  IPv4 address to answer every query with (e.g. from
 *                 esp_netif_get_ip_info()'s ip_info.ip)
 *
 * @return
 *      - ESP_OK  On success
 *      - Others  Failed to create/bind the DNS socket
 */
esp_err_t dns_server_start(esp_ip4_addr_t ip);

#ifdef __cplusplus
}
#endif
