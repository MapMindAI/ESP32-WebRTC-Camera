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
#define NVS_KEY_MQTT_HOST "mqtt_host"
#define NVS_KEY_MQTT_PORT "mqtt_port"
#define NVS_KEY_MQTT_USER "mqtt_user"
#define NVS_KEY_MQTT_PASS "mqtt_pass"
#define NVS_KEY_JANUS_URL "janus_url"
#define NVS_KEY_JANUS_ROOM "janus_room"
#define NVS_KEY_JANUS_PIN "janus_pin"

#define STATUS_HTTP_PORT 8081
#define TASK_POLL_MS 2000
#define REGISTER_RETRY_INTERVAL_MS (30 * 1000)
#define MAX_CONFIG_BODY_LEN 512

static httpd_handle_t s_status_server = NULL;
static SemaphoreHandle_t s_status_mutex = NULL;
static cloud_center_status_t s_status = {0};
static atomic_bool s_force_now = false;
static atomic_uint s_provisioning_version = 0;
static bool s_started = false;

static bool nvs_load_url(char* url, size_t url_len) {
  nvs_handle_t h;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
    return false;
  }
  size_t sz = url_len;
  esp_err_t ret = nvs_get_str(h, NVS_KEY_URL, url, &sz);
  nvs_close(h);
  return ret == ESP_OK && url[0];
}

static esp_err_t nvs_save_url(const char* url) {
  nvs_handle_t h;
  esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
  if (ret != ESP_OK) {
    return ret;
  }
  ret = nvs_set_str(h, NVS_KEY_URL, url);
  nvs_close(h);
  return ret;
}

bool cloud_center_client_get_provisioning(cloud_center_provisioning_t* out) {
  memset(out, 0, sizeof(*out));
  nvs_handle_t h;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
    return false;
  }
  size_t sz = sizeof(out->mqtt_host);
  esp_err_t e_host = nvs_get_str(h, NVS_KEY_MQTT_HOST, out->mqtt_host, &sz);
  uint32_t port = 0;
  esp_err_t e_port = nvs_get_u32(h, NVS_KEY_MQTT_PORT, &port);
  sz = sizeof(out->mqtt_username);
  esp_err_t e_user = nvs_get_str(h, NVS_KEY_MQTT_USER, out->mqtt_username, &sz);
  sz = sizeof(out->mqtt_password);
  esp_err_t e_pass = nvs_get_str(h, NVS_KEY_MQTT_PASS, out->mqtt_password, &sz);
  sz = sizeof(out->janus_http_url);
  nvs_get_str(h, NVS_KEY_JANUS_URL, out->janus_http_url, &sz);
  uint32_t room_id = 0;
  nvs_get_u32(h, NVS_KEY_JANUS_ROOM, &room_id);
  sz = sizeof(out->janus_room_pin);
  nvs_get_str(h, NVS_KEY_JANUS_PIN, out->janus_room_pin, &sz);
  nvs_close(h);

  out->mqtt_port = (uint16_t)port;
  out->janus_room_id = room_id;
  out->has_video = room_id != 0 && out->janus_http_url[0];
  out->provisioned = e_host == ESP_OK && e_port == ESP_OK && e_user == ESP_OK && e_pass == ESP_OK &&
                     out->mqtt_host[0] && out->mqtt_username[0];
  return out->provisioned;
}

static esp_err_t nvs_save_provisioning(const cloud_center_provisioning_t* prov) {
  nvs_handle_t h;
  esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
  if (ret != ESP_OK) {
    return ret;
  }
  do {
    ret = nvs_set_str(h, NVS_KEY_MQTT_HOST, prov->mqtt_host);
    if (ret != ESP_OK) break;
    ret = nvs_set_u32(h, NVS_KEY_MQTT_PORT, prov->mqtt_port);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_MQTT_USER, prov->mqtt_username);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_MQTT_PASS, prov->mqtt_password);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_JANUS_URL, prov->janus_http_url);
    if (ret != ESP_OK) break;
    ret = nvs_set_u32(h, NVS_KEY_JANUS_ROOM, prov->janus_room_id);
    if (ret != ESP_OK) break;
    ret = nvs_set_str(h, NVS_KEY_JANUS_PIN, prov->janus_room_pin);
  } while (0);
  nvs_close(h);
  if (ret == ESP_OK) {
    atomic_fetch_add(&s_provisioning_version, 1);
  }
  return ret;
}

static void nvs_clear_provisioning(void) {
  nvs_handle_t h;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
    return;
  }
  const char* keys[] = {NVS_KEY_MQTT_HOST, NVS_KEY_MQTT_PORT, NVS_KEY_MQTT_USER, NVS_KEY_MQTT_PASS,
                         NVS_KEY_JANUS_URL, NVS_KEY_JANUS_ROOM, NVS_KEY_JANUS_PIN};
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    esp_err_t e = nvs_erase_key(h, keys[i]);
    if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGW(TAG, "Failed to erase NVS key %s: %s", keys[i], esp_err_to_name(e));
    }
  }
  nvs_close(h);
}

uint32_t cloud_center_client_get_provisioning_version(void) {
  return atomic_load(&s_provisioning_version);
}

void cloud_center_client_force_reregister(void) {
  nvs_clear_provisioning();
  atomic_fetch_add(&s_provisioning_version, 1);
  atomic_store(&s_force_now, true);
}

void cloud_center_client_get_config(cloud_center_config_t* out) {
  char url[CLOUD_CENTER_URL_MAX_LEN] = {0};
  bool configured = nvs_load_url(url, sizeof(url));
  memset(out, 0, sizeof(*out));
  out->configured = configured;
  strncpy(out->cloud_center_url, url, sizeof(out->cloud_center_url) - 1);
}

void cloud_center_client_get_status(cloud_center_status_t* out) {
  xSemaphoreTake(s_status_mutex, portMAX_DELAY);
  *out = s_status;
  xSemaphoreGive(s_status_mutex);
}

esp_err_t cloud_center_client_set_config(const char* url) {
  if (!url || !url[0] || strlen(url) >= CLOUD_CENTER_URL_MAX_LEN) {
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t ret = nvs_save_url(url);
  if (ret == ESP_OK) {
    // A (re)submitted URL means the operator wants to register against it now,
    // whether or not this device was already provisioned against a different one.
    nvs_clear_provisioning();
    atomic_fetch_add(&s_provisioning_version, 1);
    atomic_store(&s_force_now, true);
  }
  return ret;
}

typedef struct {
  char* buf;
  size_t len;
  size_t cap;
} http_response_buf_t;

static esp_err_t http_response_event_handler(esp_http_client_event_t* evt) {
  if (evt->event_id != HTTP_EVENT_ON_DATA) {
    return ESP_OK;
  }
  http_response_buf_t* resp = (http_response_buf_t*)evt->user_data;
  if (!resp || !resp->buf || evt->data_len <= 0) {
    return ESP_OK;
  }
  size_t space = resp->cap > resp->len + 1 ? resp->cap - resp->len - 1 : 0;
  size_t copy_len = (size_t)evt->data_len > space ? space : (size_t)evt->data_len;
  if (copy_len > 0) {
    memcpy(resp->buf + resp->len, evt->data, copy_len);
    resp->len += copy_len;
    resp->buf[resp->len] = '\0';
  }
  return ESP_OK;
}

static bool do_register_once(const char* url, char* err_out, size_t err_len) {
  uint8_t mac[6] = {0};
  network_get_mac(mac);
  char device_id[32];
  snprintf(device_id, sizeof(device_id), "esp32-%02x%02x%02x", mac[3], mac[4], mac[5]);

  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "device_id", device_id);
  cJSON_AddStringToObject(root, "display_name", DEVICE_DISPLAY_NAME);
  cJSON_AddStringToObject(root, "device_type", CONFIG_DOORBELL_DEVICE_TYPE);
  cJSON* caps = cJSON_CreateArray();
  cJSON_AddItemToArray(caps, cJSON_CreateString("mqtt"));
  cJSON_AddItemToArray(caps, cJSON_CreateString("servo_pan_tilt"));
#if CONFIG_DOORBELL_SIGNALING_JANUS
  cJSON_AddItemToArray(caps, cJSON_CreateString("video"));
#endif
  cJSON_AddItemToObject(root, "capabilities", caps);

  char* json_str = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!json_str) {
    snprintf(err_out, err_len, "no memory");
    return false;
  }

  char register_url[CLOUD_CENTER_URL_MAX_LEN + 32];
  snprintf(register_url, sizeof(register_url), "%s/device/register", url);

  // esp_http_client_perform() reads (and would otherwise discard) the response body
  // internally, before returning — it must be captured via an event_handler during
  // the call, not read back afterward.
  char resp_buf[512];
  resp_buf[0] = '\0';
  http_response_buf_t resp_ctx = {.buf = resp_buf, .len = 0, .cap = sizeof(resp_buf)};

  esp_http_client_config_t http_cfg = {
      .url = register_url,
      .method = HTTP_METHOD_POST,
      .timeout_ms = 5000,
      .event_handler = http_response_event_handler,
      .user_data = &resp_ctx,
  };
  esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_post_field(client, json_str, strlen(json_str));
  esp_err_t err = esp_http_client_perform(client);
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

  if (ok && resp_ctx.len > 0) {
    cJSON* resp = cJSON_Parse(resp_buf);
    if (resp) {
      cloud_center_provisioning_t prov = {0};
      cJSON* host = cJSON_GetObjectItem(resp, "mqtt_host");
      cJSON* port = cJSON_GetObjectItem(resp, "mqtt_port");
      cJSON* user = cJSON_GetObjectItem(resp, "mqtt_username");
      cJSON* pass = cJSON_GetObjectItem(resp, "mqtt_password");
      cJSON* janus_url = cJSON_GetObjectItem(resp, "janus_http_url");
      cJSON* janus_room = cJSON_GetObjectItem(resp, "janus_room_id");
      cJSON* janus_pin = cJSON_GetObjectItem(resp, "janus_room_pin");
      if (cJSON_IsString(host)) strncpy(prov.mqtt_host, host->valuestring, sizeof(prov.mqtt_host) - 1);
      if (cJSON_IsNumber(port)) prov.mqtt_port = (uint16_t)port->valuedouble;
      if (cJSON_IsString(user)) strncpy(prov.mqtt_username, user->valuestring, sizeof(prov.mqtt_username) - 1);
      if (cJSON_IsString(pass)) strncpy(prov.mqtt_password, pass->valuestring, sizeof(prov.mqtt_password) - 1);
      if (cJSON_IsString(janus_url))
        strncpy(prov.janus_http_url, janus_url->valuestring, sizeof(prov.janus_http_url) - 1);
      if (cJSON_IsNumber(janus_room)) prov.janus_room_id = (uint32_t)janus_room->valuedouble;
      if (cJSON_IsString(janus_pin))
        strncpy(prov.janus_room_pin, janus_pin->valuestring, sizeof(prov.janus_room_pin) - 1);
      cJSON_Delete(resp);

      if (!prov.mqtt_host[0] || !prov.mqtt_username[0]) {
        ok = false;
        snprintf(err_out, err_len, "response missing mqtt_host/mqtt_username");
      } else {
        esp_err_t save_ret = nvs_save_provisioning(&prov);
        if (save_ret != ESP_OK) {
          ok = false;
          snprintf(err_out, err_len, "failed to save provisioning: %s", esp_err_to_name(save_ret));
        }
      }
    } else {
      ok = false;
      snprintf(err_out, err_len, "invalid JSON response");
    }
  } else if (ok) {
    ok = false;
    snprintf(err_out, err_len, "empty response body");
  }
  return ok;
}

static void cloud_center_task(void* arg) {
  int64_t next_attempt_ms = 0;
  while (1) {
    vTaskDelay(pdMS_TO_TICKS(TASK_POLL_MS));

    char url[CLOUD_CENTER_URL_MAX_LEN] = {0};
    if (!nvs_load_url(url, sizeof(url))) {
      continue;
    }
    cloud_center_provisioning_t prov;
    if (cloud_center_client_get_provisioning(&prov)) {
      // Already provisioned: nothing left for this task to do. The Cloud Center
      // tracks liveness from MQTT traffic, not repeated registration calls.
      continue;
    }

    bool force_now = atomic_exchange(&s_force_now, false);
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!force_now && now_ms < next_attempt_ms) {
      continue;
    }

    char err[CLOUD_CENTER_ERROR_MAX_LEN] = {0};
    bool ok = do_register_once(url, err, sizeof(err));
    ESP_LOGI(TAG, "Registration attempt against '%s': %s", url, ok ? "OK" : err);

    xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    s_status.last_ok = ok;
    strncpy(s_status.last_error, ok ? "" : err, sizeof(s_status.last_error) - 1);
    s_status.last_attempt_ms = now_ms;
    if (ok) {
      s_status.last_success_ms = now_ms;
    }
    xSemaphoreGive(s_status_mutex);

    next_attempt_ms = now_ms + REGISTER_RETRY_INTERVAL_MS;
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
  cloud_center_provisioning_t prov;
  bool provisioned = cloud_center_client_get_provisioning(&prov);

  cJSON* root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "configured", cfg.configured);
  cJSON_AddStringToObject(root, "cloud_center_url", cfg.cloud_center_url);
  cJSON_AddBoolToObject(root, "last_ok", status.last_ok);
  cJSON_AddStringToObject(root, "last_error", status.last_error);
  cJSON_AddNumberToObject(root, "last_attempt_ms", (double)status.last_attempt_ms);
  cJSON_AddNumberToObject(root, "last_success_ms", (double)status.last_success_ms);
  cJSON_AddBoolToObject(root, "provisioned", provisioned);
  cJSON_AddStringToObject(root, "mqtt_username", provisioned ? prov.mqtt_username : "");
  cJSON_AddNumberToObject(root, "janus_room_id", provisioned ? prov.janus_room_id : 0);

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
    const char* url_str = (url && cJSON_IsString(url)) ? url->valuestring : NULL;
    result = cloud_center_client_set_config(url_str);
    cJSON_Delete(root);
  }

  if (result != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid cloud_center_url");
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
  // 6144 wasn't enough: do_register_once()'s esp_http_client + cJSON call chain, immediately
  // followed by nvs_save_provisioning()'s flash writes, overflowed it (crashed inside
  // spi_flash_disable_interrupts_caches_and_other_cpu's stack sanity check). This path only
  // actually runs once NVS provisioning is cleared (first-ever registration, or after
  // cloud_center_client_force_reregister()) — previously untested in practice since this
  // device always booted with cached credentials already in NVS.
  xTaskCreate(cloud_center_task, "cloud_ctr", 10240, NULL, 5, NULL);
  s_started = true;
  ESP_LOGI(TAG, "Cloud Center status HTTP server started on port %d", STATUS_HTTP_PORT);
  return ESP_OK;
}
