/* Wifi SoftAP provisioning

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include "wifi_provisioning.h"
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "dns_server.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network.h"

#define TAG "WIFI_PROV"
#define MAX_CONNECT_BODY_LEN 512
#define REBOOT_DELAY_MS 1500

static httpd_handle_t s_server = NULL;
static bool s_ap_active = false;

static esp_err_t root_get_handler(httpd_req_t* req) {
  extern const uint8_t wifi_setup_page_html_start[] asm("_binary_wifi_setup_page_html_start");
  extern const uint8_t wifi_setup_page_html_end[] asm("_binary_wifi_setup_page_html_end");
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, (const char*)wifi_setup_page_html_start,
                          wifi_setup_page_html_end - wifi_setup_page_html_start);
}

// OS captive-portal probes hit well-known paths expecting a specific response; answering with
// anything else is what makes the OS pop the setup page automatically. Apple's Captive Network
// Assistant renders whatever 200 response it gets, so just serve the setup page directly.
// Android/Windows instead follow a redirect Location header to open a normal browser tab.
static esp_err_t captive_redirect_handler(httpd_req_t* req) {
  httpd_resp_set_status(req, "302 Found");
  httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
  httpd_resp_send(req, NULL, 0);
  return ESP_OK;
}

static int rssi_desc_cmp(const void* a, const void* b) {
  const wifi_ap_record_t* ra = (const wifi_ap_record_t*)a;
  const wifi_ap_record_t* rb = (const wifi_ap_record_t*)b;
  return rb->rssi - ra->rssi;
}

static esp_err_t scan_get_handler(httpd_req_t* req) {
  wifi_scan_config_t scan_cfg = {0};
  esp_err_t ret = esp_wifi_scan_start(&scan_cfg, true);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Scan failed ret %d", ret);
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Scan failed");
    return ESP_FAIL;
  }

  uint16_t ap_num = 0;
  esp_wifi_scan_get_ap_num(&ap_num);
  wifi_ap_record_t* records = ap_num ? calloc(ap_num, sizeof(wifi_ap_record_t)) : NULL;
  if (ap_num && !records) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    return ESP_FAIL;
  }
  if (records) {
    esp_wifi_scan_get_ap_records(&ap_num, records);
    qsort(records, ap_num, sizeof(wifi_ap_record_t), rssi_desc_cmp);
  }

  cJSON* list = cJSON_CreateArray();
  for (int i = 0; i < ap_num; i++) {
    // Records are sorted strongest-first, so the first occurrence of a repeated SSID
    // (broadcast by multiple APs/bands) is the one to keep.
    bool dup = false;
    for (int j = 0; j < i; j++) {
      if (strcmp((char*)records[i].ssid, (char*)records[j].ssid) == 0) {
        dup = true;
        break;
      }
    }
    if (dup || records[i].ssid[0] == '\0') {
      continue;
    }
    cJSON* entry = cJSON_CreateObject();
    cJSON_AddStringToObject(entry, "ssid", (char*)records[i].ssid);
    cJSON_AddNumberToObject(entry, "rssi", records[i].rssi);
    cJSON_AddBoolToObject(entry, "secure", records[i].authmode != WIFI_AUTH_OPEN);
    cJSON_AddItemToArray(list, entry);
  }
  free(records);

  char* json_str = cJSON_PrintUnformatted(list);
  cJSON_Delete(list);
  if (!json_str) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    return ESP_FAIL;
  }
  httpd_resp_set_type(req, "application/json");
  httpd_resp_sendstr(req, json_str);
  free(json_str);
  return ESP_OK;
}

static void reboot_task(void* arg) {
  vTaskDelay(pdMS_TO_TICKS(REBOOT_DELAY_MS));
  esp_restart();
}

static esp_err_t connect_post_handler(httpd_req_t* req) {
  if (req->content_len == 0 || req->content_len > MAX_CONNECT_BODY_LEN) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body length");
    return ESP_FAIL;
  }
  char* buf = malloc(req->content_len + 1);
  if (!buf) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    return ESP_FAIL;
  }
  int received = 0;
  while (received < req->content_len) {
    int ret = httpd_req_recv(req, buf + received, req->content_len - received);
    if (ret <= 0) {
      free(buf);
      httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to read body");
      return ESP_FAIL;
    }
    received += ret;
  }
  buf[received] = '\0';

  esp_err_t result = ESP_FAIL;
  cJSON* root = cJSON_Parse(buf);
  free(buf);
  if (root) {
    cJSON* ssid = cJSON_GetObjectItem(root, "ssid");
    cJSON* password = cJSON_GetObjectItem(root, "password");
    const char* ssid_str = (ssid && cJSON_IsString(ssid)) ? ssid->valuestring : NULL;
    const char* password_str = (password && cJSON_IsString(password)) ? password->valuestring : NULL;
    if (ssid_str && strlen(ssid_str) > 0 && strlen(ssid_str) < NETWORK_WIFI_SSID_MAX_LEN &&
        (!password_str || strlen(password_str) < NETWORK_WIFI_PASSWORD_MAX_LEN) &&
        network_save_wifi_credentials(ssid_str, password_str) == 0) {
      result = ESP_OK;
    }
    cJSON_Delete(root);
  }

  if (result != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid ssid/password");
    return ESP_FAIL;
  }
  httpd_resp_sendstr(req, "OK");
  xTaskCreate(reboot_task, "wifi_prov_reboot", 2048, NULL, 5, NULL);
  return ESP_OK;
}

static esp_err_t start_http_server(void) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.lru_purge_enable = true;
  config.max_uri_handlers = 16;
  config.uri_match_fn = httpd_uri_match_wildcard;
  esp_err_t ret = httpd_start(&s_server, &config);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to start http server ret %d", ret);
    return ret;
  }

  httpd_uri_t uris[] = {
      {.uri = "/", .method = HTTP_GET, .handler = root_get_handler},
      {.uri = "/scan", .method = HTTP_GET, .handler = scan_get_handler},
      {.uri = "/connect", .method = HTTP_POST, .handler = connect_post_handler},
      // Apple's Captive Network Assistant probe: render the setup page directly.
      {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = root_get_handler},
      {.uri = "/library/test/success.html", .method = HTTP_GET, .handler = root_get_handler},
      // Android connectivity checks: redirect so the OS opens a browser to the setup page.
      {.uri = "/generate_204", .method = HTTP_GET, .handler = captive_redirect_handler},
      {.uri = "/gen_204", .method = HTTP_GET, .handler = captive_redirect_handler},
      // Windows NCSI checks: same redirect treatment.
      {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = captive_redirect_handler},
      {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = captive_redirect_handler},
      // Catch-all: any other host/path resolved to us by dns_server lands on the setup page.
      {.uri = "/*", .method = HTTP_GET, .handler = captive_redirect_handler},
  };
  for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
    httpd_register_uri_handler(s_server, &uris[i]);
  }
  return ESP_OK;
}

esp_err_t wifi_provisioning_start(void) {
  if (s_ap_active) {
    return ESP_OK;
  }

  static bool ap_netif_created = false;
  if (!ap_netif_created) {
    esp_netif_create_default_wifi_ap();
    ap_netif_created = true;
  }

  esp_wifi_disconnect();
  esp_wifi_stop();
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

  uint8_t mac[6] = {0};
  network_get_mac(mac);
  wifi_config_t ap_config = {0};
  int len = snprintf((char*)ap_config.ap.ssid, sizeof(ap_config.ap.ssid), "ESP32Setup-%02X%02X%02X", mac[3], mac[4],
                      mac[5]);
  ap_config.ap.ssid_len = len;
  ap_config.ap.authmode = WIFI_AUTH_OPEN;
  ap_config.ap.max_connection = 4;
  ap_config.ap.channel = 1;
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
  ESP_ERROR_CHECK(esp_wifi_start());

  esp_err_t ret = start_http_server();
  if (ret != ESP_OK) {
    return ret;
  }

  esp_netif_ip_info_t ip_info;
  esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip_info);
  dns_server_start(ip_info.ip);

  s_ap_active = true;
  ESP_LOGI(TAG, "Provisioning AP \"%s\" up, open http://192.168.4.1 to set up wifi", ap_config.ap.ssid);
  return ESP_OK;
}
