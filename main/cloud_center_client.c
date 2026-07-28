/* Cloud Center device self-registration + on-device status page

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include "cloud_center_client.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "network.h"
#include "nvs.h"
#include "settings.h"

#define TAG "CLOUD_CTR"

#define NVS_NAMESPACE "cloud_ctr"
#define NVS_KEY_URL "url"
#define NVS_KEY_SITE "site"
#define NVS_KEY_TOKEN "token"

#define STATUS_HTTP_PORT 8081
#define TASK_POLL_MS 2000
#define REGISTER_RETRY_INTERVAL_MS (30 * 1000)
#define REGISTER_HEARTBEAT_INTERVAL_MS (5 * 60 * 1000)
#define MAX_CONFIG_BODY_LEN 512

static httpd_handle_t s_status_server = NULL;
static SemaphoreHandle_t s_status_mutex = NULL;
static cloud_center_status_t s_status = {0};
static atomic_bool s_force_now = false;
static bool s_started = false;

static bool nvs_load_config(char* url, size_t url_len, char* site_id, size_t site_len, char* token,
                             size_t token_len) {
  nvs_handle_t h;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
    return false;
  }
  size_t sz = url_len;
  esp_err_t e1 = nvs_get_str(h, NVS_KEY_URL, url, &sz);
  sz = site_len;
  esp_err_t e2 = nvs_get_str(h, NVS_KEY_SITE, site_id, &sz);
  sz = token_len;
  esp_err_t e3 = nvs_get_str(h, NVS_KEY_TOKEN, token, &sz);
  nvs_close(h);
  return e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK && url[0] && site_id[0] && token[0];
}

static esp_err_t nvs_save_config(const char* url, const char* site_id, const char* token) {
  nvs_handle_t h;
  esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
  if (ret != ESP_OK) {
    return ret;
  }
  do {
    ret = nvs_set_str(h, NVS_KEY_URL, url);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_SITE, site_id);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_TOKEN, token);
  } while (0);
  nvs_close(h);
  return ret;
}

void cloud_center_client_get_config(cloud_center_config_t* out) {
  char url[CLOUD_CENTER_URL_MAX_LEN] = {0};
  char site_id[CLOUD_CENTER_SITE_ID_MAX_LEN] = {0};
  char token[CLOUD_CENTER_TOKEN_MAX_LEN] = {0};
  bool configured = nvs_load_config(url, sizeof(url), site_id, sizeof(site_id), token, sizeof(token));
  memset(out, 0, sizeof(*out));
  out->configured = configured;
  strncpy(out->cloud_center_url, url, sizeof(out->cloud_center_url) - 1);
  strncpy(out->site_id, site_id, sizeof(out->site_id) - 1);
}

void cloud_center_client_get_mqtt_broker_uri(char* out, size_t out_len) {
  out[0] = '\0';
  cloud_center_config_t cfg;
  cloud_center_client_get_config(&cfg);
  if (!cfg.configured || !cfg.cloud_center_url[0]) {
    return;
  }
  // Strip "<scheme>://" and anything from the first ':' or '/' onward to get just the host.
  const char* p = cfg.cloud_center_url;
  const char* scheme_sep = strstr(p, "://");
  if (scheme_sep) {
    p = scheme_sep + 3;
  }
  char host[CLOUD_CENTER_URL_MAX_LEN];
  size_t i = 0;
  while (p[i] && p[i] != ':' && p[i] != '/' && i < sizeof(host) - 1) {
    host[i] = p[i];
    i++;
  }
  host[i] = '\0';
  if (!host[0]) {
    return;
  }
  snprintf(out, out_len, "mqtt://%s:1883", host);
}

void cloud_center_client_get_status(cloud_center_status_t* out) {
  xSemaphoreTake(s_status_mutex, portMAX_DELAY);
  *out = s_status;
  xSemaphoreGive(s_status_mutex);
}

esp_err_t cloud_center_client_set_config(const char* url, const char* site_id, const char* registration_token) {
  if (!url || !url[0] || strlen(url) >= CLOUD_CENTER_URL_MAX_LEN || !site_id || !site_id[0] ||
      strlen(site_id) >= CLOUD_CENTER_SITE_ID_MAX_LEN || !registration_token || !registration_token[0] ||
      strlen(registration_token) >= CLOUD_CENTER_TOKEN_MAX_LEN) {
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t ret = nvs_save_config(url, site_id, registration_token);
  if (ret == ESP_OK) {
    atomic_store(&s_force_now, true);
  }
  return ret;
}

#if CONFIG_DOORBELL_SIGNALING_JANUS
static bool do_register_once(const char* url, const char* site_id, const char* token, char* err_out,
                              size_t err_len) {
  uint8_t mac[6] = {0};
  network_get_mac(mac);
  char device_id[32];
  snprintf(device_id, sizeof(device_id), "esp32-%02x%02x%02x", mac[3], mac[4], mac[5]);

  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "site_id", site_id);
  cJSON_AddStringToObject(root, "registration_token", token);
  cJSON_AddStringToObject(root, "device_id", device_id);
  cJSON_AddStringToObject(root, "display_name", WEBRTC_JANUS_DISPLAY);
  cJSON_AddStringToObject(root, "device_type", CONFIG_DOORBELL_DEVICE_TYPE);
  cJSON_AddNumberToObject(root, "room_id", WEBRTC_JANUS_ROOM_ID);
  cJSON_AddStringToObject(root, "room_pin", WEBRTC_JANUS_ROOM_PIN);
  cJSON_AddStringToObject(root, "mqtt_topic_prefix", MQTT_USERNAME);
  cJSON* caps = cJSON_CreateArray();
  cJSON_AddItemToArray(caps, cJSON_CreateString("video"));
  cJSON_AddItemToArray(caps, cJSON_CreateString("mqtt"));
  cJSON_AddItemToArray(caps, cJSON_CreateString("robot_drive"));
  cJSON_AddItemToArray(caps, cJSON_CreateString("servo_pan_tilt"));
  cJSON_AddItemToObject(root, "capabilities", caps);

  char* json_str = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!json_str) {
    snprintf(err_out, err_len, "no memory");
    return false;
  }

  char register_url[CLOUD_CENTER_URL_MAX_LEN + 32];
  snprintf(register_url, sizeof(register_url), "%s/device/register", url);

  esp_http_client_config_t http_cfg = {
      .url = register_url,
      .method = HTTP_METHOD_POST,
      .timeout_ms = 5000,
  };
  esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_post_field(client, json_str, strlen(json_str));
  esp_err_t err = esp_http_client_perform(client);
  // A plain 401 (no WWW-Authenticate header — our server just returns JSON) makes
  // esp_http_client_perform() itself return ESP_ERR_NOT_SUPPORTED, since it tries to
  // auto-detect an auth scheme to retry with and gives up. The response status code is
  // still captured by then, so prefer it over the generic esp_err whenever available —
  // "http status 401" is far more useful than "ESP_ERR_NOT_SUPPORTED" for diagnosing a
  // bad site_id/registration_token.
  int status = esp_http_client_get_status_code(client);
  bool ok = false;
  if (status > 0) {
    ok = (status == 200 || status == 201);
    if (!ok) {
      snprintf(err_out, err_len, "http status %d", status);
    }
  } else {
    snprintf(err_out, err_len, "%s", esp_err_to_name(err));
  }
  esp_http_client_cleanup(client);
  free(json_str);
  return ok;
}
#else
static bool do_register_once(const char* url, const char* site_id, const char* token, char* err_out,
                              size_t err_len) {
  snprintf(err_out, err_len, "self-registration requires Janus signaling mode");
  return false;
}
#endif

static void cloud_center_task(void* arg) {
  int64_t next_attempt_ms = 0;
  while (1) {
    vTaskDelay(pdMS_TO_TICKS(TASK_POLL_MS));

    char url[CLOUD_CENTER_URL_MAX_LEN] = {0};
    char site_id[CLOUD_CENTER_SITE_ID_MAX_LEN] = {0};
    char token[CLOUD_CENTER_TOKEN_MAX_LEN] = {0};
    if (!nvs_load_config(url, sizeof(url), site_id, sizeof(site_id), token, sizeof(token))) {
      continue;
    }

    bool force_now = atomic_exchange(&s_force_now, false);
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!force_now && now_ms < next_attempt_ms) {
      continue;
    }

    char err[CLOUD_CENTER_ERROR_MAX_LEN] = {0};
    bool ok = do_register_once(url, site_id, token, err, sizeof(err));
    ESP_LOGI(TAG, "Registration attempt for site '%s': %s", site_id, ok ? "OK" : err);

    xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    s_status.last_ok = ok;
    strncpy(s_status.last_error, ok ? "" : err, sizeof(s_status.last_error) - 1);
    s_status.last_attempt_ms = now_ms;
    if (ok) {
      s_status.last_success_ms = now_ms;
    }
    xSemaphoreGive(s_status_mutex);

    next_attempt_ms = now_ms + (ok ? REGISTER_HEARTBEAT_INTERVAL_MS : REGISTER_RETRY_INTERVAL_MS);
  }
}

static esp_err_t status_root_get_handler(httpd_req_t* req) {
  extern const uint8_t cloud_center_status_page_html_start[] asm("_binary_cloud_center_status_page_html_start");
  extern const uint8_t cloud_center_status_page_html_end[] asm("_binary_cloud_center_status_page_html_end");
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, (const char*)cloud_center_status_page_html_start,
                          cloud_center_status_page_html_end - cloud_center_status_page_html_start);
}

static esp_err_t status_api_get_handler(httpd_req_t* req) {
  cloud_center_config_t cfg;
  cloud_center_client_get_config(&cfg);
  cloud_center_status_t status;
  cloud_center_client_get_status(&status);

  cJSON* root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "configured", cfg.configured);
  cJSON_AddStringToObject(root, "cloud_center_url", cfg.cloud_center_url);
  cJSON_AddStringToObject(root, "site_id", cfg.site_id);
  cJSON_AddBoolToObject(root, "last_ok", status.last_ok);
  cJSON_AddStringToObject(root, "last_error", status.last_error);
  cJSON_AddNumberToObject(root, "last_attempt_ms", (double)status.last_attempt_ms);
  cJSON_AddNumberToObject(root, "last_success_ms", (double)status.last_success_ms);

  char* json_str = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!json_str) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    return ESP_FAIL;
  }
  httpd_resp_set_type(req, "application/json");
  httpd_resp_sendstr(req, json_str);
  free(json_str);
  return ESP_OK;
}

static esp_err_t status_api_config_post_handler(httpd_req_t* req) {
  if (req->content_len == 0 || req->content_len > MAX_CONFIG_BODY_LEN) {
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

  esp_err_t result = ESP_ERR_INVALID_ARG;
  cJSON* root = cJSON_Parse(buf);
  free(buf);
  if (root) {
    cJSON* url = cJSON_GetObjectItem(root, "cloud_center_url");
    cJSON* site_id = cJSON_GetObjectItem(root, "site_id");
    cJSON* token = cJSON_GetObjectItem(root, "registration_token");
    const char* url_str = (url && cJSON_IsString(url)) ? url->valuestring : NULL;
    const char* site_str = (site_id && cJSON_IsString(site_id)) ? site_id->valuestring : NULL;
    const char* token_str = (token && cJSON_IsString(token)) ? token->valuestring : NULL;
    result = cloud_center_client_set_config(url_str, site_str, token_str);
    cJSON_Delete(root);
  }

  if (result != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid cloud_center_url/site_id/registration_token");
    return ESP_FAIL;
  }
  httpd_resp_sendstr(req, "OK");
  return ESP_OK;
}

static esp_err_t start_status_http_server(void) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = STATUS_HTTP_PORT;
  config.lru_purge_enable = true;
  esp_err_t ret = httpd_start(&s_status_server, &config);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to start status http server ret %d", ret);
    return ret;
  }

  httpd_uri_t uris[] = {
      {.uri = "/", .method = HTTP_GET, .handler = status_root_get_handler},
      {.uri = "/api/status", .method = HTTP_GET, .handler = status_api_get_handler},
      {.uri = "/api/config", .method = HTTP_POST, .handler = status_api_config_post_handler},
  };
  for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
    httpd_register_uri_handler(s_status_server, &uris[i]);
  }
  return ESP_OK;
}

esp_err_t cloud_center_client_start(void) {
  if (s_started) {
    return ESP_OK;
  }
  s_status_mutex = xSemaphoreCreateMutex();
  esp_err_t ret = start_status_http_server();
  if (ret != ESP_OK) {
    return ret;
  }
  xTaskCreate(cloud_center_task, "cloud_ctr", 6144, NULL, 5, NULL);
  s_started = true;
  ESP_LOGI(TAG, "Cloud Center status HTTP server started on port %d", STATUS_HTTP_PORT);
  return ESP_OK;
}
