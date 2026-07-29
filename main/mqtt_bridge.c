#include "mqtt_bridge.h"
#include <inttypes.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"

static const char *TAG = "MQTT_BRIDGE";
static char s_broker_uri[128];
static char s_username[64];
static char s_password[64];
static char s_cmd_topic[80];
static char s_mem_topic[80];
static esp_mqtt_client_handle_t s_client;
static TaskHandle_t s_pub_task;
static bool s_connected;
static bool s_started;
static mqtt_bridge_cmd_handler_t s_cmd_handler;
static void *s_cmd_ctx;
static mqtt_bridge_auth_failure_handler_t s_auth_failure_handler;
static void *s_auth_failure_ctx;
static bool s_auth_failure_reported;

static int publish_raw(const char *topic, const char *payload)
{
  if (!s_connected || !s_client || !topic || !payload) {
    return -1;
  }
  return esp_mqtt_client_publish(s_client, topic, payload, 0, 0, 0);
}

static void mqtt_pub_task(void *arg)
{
  char payload[192];
  while (s_started) {
    if (s_connected && s_client) {
      int free_heap = esp_get_free_heap_size();
      int free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
      int64_t uptime_ms = esp_timer_get_time() / 1000;
      int n = snprintf(payload, sizeof(payload),
                       "{\"uptime_ms\":%" PRIi64 ",\"free_heap\":%d,\"free_psram\":%d}",
                       uptime_ms, free_heap, free_psram);
      esp_mqtt_client_publish(s_client, s_mem_topic, payload, n, 0, 0);
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
  vTaskDelete(NULL);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id,
                               void *event_data)
{
  esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
  if (event_id == MQTT_EVENT_CONNECTED) {
    s_connected = true;
    ESP_LOGI(TAG, "Connected to broker: %s", s_broker_uri);
    esp_mqtt_client_subscribe(s_client, s_cmd_topic, 0);
    esp_mqtt_client_publish(s_client, s_mem_topic, "{\"status\":\"online\"}", 0, 0, 0);
  } else if (event_id == MQTT_EVENT_DISCONNECTED) {
    s_connected = false;
    ESP_LOGW(TAG, "Disconnected from broker");
  } else if (event_id == MQTT_EVENT_SUBSCRIBED) {
    ESP_LOGI(TAG, "Subscribed topic: %s", s_cmd_topic);
  } else if (event_id == MQTT_EVENT_DATA) {
    if (event->topic_len == (int)strlen(s_cmd_topic) &&
        strncmp(event->topic, s_cmd_topic, event->topic_len) == 0) {
      int copy_len = event->data_len > 200 ? 200 : event->data_len;
      char cmd[201];
      memcpy(cmd, event->data, copy_len);
      cmd[copy_len] = '\0';
      ESP_LOGI(TAG, "MQTT command received: %s", cmd);
      if (s_cmd_handler) {
        s_cmd_handler(cmd, s_cmd_ctx);
      }
    }
  } else if (event_id == MQTT_EVENT_ERROR) {
    ESP_LOGE(TAG, "MQTT error event");
    if (event->error_handle &&
        event->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED &&
        (event->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
         event->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED)) {
      ESP_LOGW(TAG, "Broker rejected our credentials (connect_return_code=%d)",
               event->error_handle->connect_return_code);
      if (s_auth_failure_handler && !s_auth_failure_reported) {
        s_auth_failure_reported = true;
        s_auth_failure_handler(s_auth_failure_ctx);
      }
    }
  }
}

int mqtt_bridge_start(const char *broker_uri, const char *username, const char *password)
{
  if (s_started) {
    return 0;
  }
  if (!broker_uri || !broker_uri[0] || !username || !username[0]) {
    ESP_LOGE(TAG, "mqtt_bridge_start: missing broker_uri/username");
    return -1;
  }
  strncpy(s_broker_uri, broker_uri, sizeof(s_broker_uri) - 1);
  s_broker_uri[sizeof(s_broker_uri) - 1] = '\0';
  strncpy(s_username, username, sizeof(s_username) - 1);
  s_username[sizeof(s_username) - 1] = '\0';
  strncpy(s_password, password ? password : "", sizeof(s_password) - 1);
  s_password[sizeof(s_password) - 1] = '\0';
  snprintf(s_cmd_topic, sizeof(s_cmd_topic), "%s/command", s_username);
  snprintf(s_mem_topic, sizeof(s_mem_topic), "%s/memory", s_username);
  s_auth_failure_reported = false;

  const esp_mqtt_client_config_t mqtt_cfg = {
      .broker.address.uri = s_broker_uri,
      .credentials.username = s_username,
      .credentials.authentication.password = s_password,
  };
  s_client = esp_mqtt_client_init(&mqtt_cfg);
  if (s_client == NULL) {
    ESP_LOGE(TAG, "Failed to init MQTT client");
    return -1;
  }
  s_started = true;
  s_connected = false;
  esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
  esp_mqtt_client_start(s_client);
  xTaskCreate(mqtt_pub_task, "mqtt_pub_task", 4096, NULL, 5, &s_pub_task);
  ESP_LOGI(TAG, "MQTT bridge started (user=%s)", s_username);
  return 0;
}

void mqtt_bridge_stop(void)
{
  if (!s_started) {
    return;
  }
  s_started = false;
  s_connected = false;
  if (s_client) {
    esp_mqtt_client_stop(s_client);
    esp_mqtt_client_destroy(s_client);
    s_client = NULL;
  }
  s_pub_task = NULL;
  ESP_LOGI(TAG, "MQTT bridge stopped");
}

void mqtt_bridge_set_cmd_handler(mqtt_bridge_cmd_handler_t handler, void *ctx)
{
  s_cmd_handler = handler;
  s_cmd_ctx = ctx;
}

void mqtt_bridge_set_auth_failure_handler(mqtt_bridge_auth_failure_handler_t handler, void *ctx)
{
  s_auth_failure_handler = handler;
  s_auth_failure_ctx = ctx;
}

int mqtt_bridge_publish_json(const char *topic_suffix, const char *json)
{
  if (!topic_suffix || !json) {
    return -1;
  }
  char topic[128];
  snprintf(topic, sizeof(topic), "%s/%s", s_username, topic_suffix);
  return publish_raw(topic, json);
}

bool mqtt_bridge_is_connected(void)
{
  return s_connected;
}
