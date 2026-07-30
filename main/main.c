/* Door Bell Demo

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include <esp_event.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <nvs_flash.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include "common.h"
#include "esp_capture.h"
#include "esp_console.h"
#include "esp_cpu.h"
#include "esp_timer.h"
#include "esp_webrtc.h"
#include "media_lib_adapter.h"
#include "media_lib_netif.h"
#include "media_lib_os.h"
#include "settings.h"
#include "cloud_center_client.h"
#include "mqtt_bridge.h"
#include "servo_controller.h"
#include "webrtc_utils_time.h"

static const char* TAG = "Webrtc_Test";
static atomic_llong s_last_heartbeat_ms = 0;
static bool s_webrtc_state_last = false;
static int64_t s_last_status_pub_ms = 0;
#define WEBRTC_HEARTBEAT_TIMEOUT_MS (45000)
#define WEBRTC_STATUS_PUB_PERIOD_MS (5000)
#define WEBRTC_CONNECT_RECOVER_TIMEOUT_MS (20000)
#define WEBRTC_CONNECT_RECOVER_COOLDOWN_MS (15000)
static int64_t s_last_open_request_ms = 0;
static int64_t s_last_recover_ms = 0;

#define RUN_ASYNC(name, body)       \
  void run_async##name(void* arg) { \
    body;                           \
    media_lib_thread_destroy(NULL); \
  }                                 \
  media_lib_thread_create_from_scheduler(NULL, #name, run_async##name, NULL);

static int start_cli(int argc, char** argv) {
  start_webrtc(NULL);
  return 0;
}

static int stop_cli(int argc, char** argv) {
  RUN_ASYNC(leave, { stop_webrtc(); });
  return 0;
}

static int close_data_ch_cli(int argc, char** argv) {
  close_data_channel(argc > 1 ? atoi(argv[1]) : 0);
  return 0;
}

static int cmd_cli(int argc, char** argv) {
  send_cmd(argc > 1 ? argv[1] : "ring");
  return 0;
}

static int assert_cli(int argc, char** argv) {
  *(int*)0 = 0;
  return 0;
}

static int sys_cli(int argc, char** argv) {
  sys_state_show();
  return 0;
}

static int wifi_cli(int argc, char** argv) {
  if (argc < 1) {
    return -1;
  }
  char* ssid = argv[1];
  char* password = argc > 2 ? argv[2] : NULL;
  return network_connect_wifi(ssid, password);
}

static int wifi_clear_cli(int argc, char** argv) {
  int ret = network_clear_wifi_credentials();
  if (ret == 0) {
    ESP_LOGI(TAG, "Cleared saved wifi credentials, reboot to take effect");
  }
  return ret;
}

static int cloud_center_reregister_cli(int argc, char** argv) {
  cloud_center_client_force_reregister();
  ESP_LOGI(TAG, "Re-registering with the Cloud Center (fresh MQTT credentials and Janus room)");
  return 0;
}

static int capture_to_player_cli(int argc, char** argv) { return test_capture_to_player(); }

static int measure_cli(int argc, char** argv) {
  void measure_enable(bool enable);
  void show_measure(void);
  measure_enable(true);
  media_lib_thread_sleep(1500);
  measure_enable(false);
  return 0;
}

static int servo_cli(int argc, char** argv) {
  if (argc != 3) {
    ESP_LOGE(TAG, "Usage: servo <0|1> <0|1>");
    return ESP_ERR_INVALID_ARG;
  }
  char* end = NULL;
  long servo = strtol(argv[1], &end, 10);
  if (*end != '\0' || servo < 0) {
    ESP_LOGE(TAG, "Servo must be 0 or 1");
    return ESP_ERR_INVALID_ARG;
  }
  long direction = strtol(argv[2], &end, 10);
  if (*end != '\0' || (direction != 0 && direction != 1)) {
    ESP_LOGE(TAG, "Direction must be 0 or 1");
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t err = servo_controller_run_pulse((unsigned int)servo, (unsigned int)direction);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Servo %ld pulsed direction %ld", servo, direction);
  }
  return err;
}

static int servo_speed_cli(int argc, char** argv) {
  if (argc != 3) {
    ESP_LOGE(TAG, "Usage: servo_speed <0|1> <-100 to 100>");
    return ESP_ERR_INVALID_ARG;
  }
  char* end = NULL;
  long servo = strtol(argv[1], &end, 10);
  if (*end != '\0' || servo < 0) {
    ESP_LOGE(TAG, "Servo must be 0 or 1");
    return ESP_ERR_INVALID_ARG;
  }
  long speed = strtol(argv[2], &end, 10);
  if (*end != '\0' || speed < SERVO_SPEED_MIN || speed > SERVO_SPEED_MAX) {
    ESP_LOGE(TAG, "Speed must be %d to %d", SERVO_SPEED_MIN, SERVO_SPEED_MAX);
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t err = servo_controller_set_speed((unsigned int)servo, (int)speed);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Servo %ld speed set to %ld", servo, speed);
  }
  return err;
}

static int init_console() {
  esp_console_repl_t* repl = NULL;
  esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  repl_config.prompt = "esp>";
  repl_config.task_stack_size = 10 * 1024;
  repl_config.task_priority = 22;
  repl_config.max_cmdline_length = 1024;
  // install console REPL environment
#if CONFIG_ESP_CONSOLE_UART
  esp_console_dev_uart_config_t uart_config = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_console_new_repl_uart(&uart_config, &repl_config, &repl));
#elif CONFIG_ESP_CONSOLE_USB_CDC
  esp_console_dev_usb_cdc_config_t cdc_config = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&cdc_config, &repl_config, &repl));
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
  esp_console_dev_usb_serial_jtag_config_t usbjtag_config = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&usbjtag_config, &repl_config, &repl));
#endif

  esp_console_cmd_t cmds[] = {
      {
          .command = "start",
          .help = "Start signaling and webrtc.\r\n",
          .func = start_cli,
      },
      {
          .command = "stop",
          .help = "Stop signaling and webrtc.\n",
          .func = stop_cli,
      },
      {
          .command = "cmd",
          .help = "Send command (ring etc)\n",
          .func = cmd_cli,
      },
      {
          .command = "close",
          .help = "Close data channel\n",
          .func = close_data_ch_cli,
      },
      {
          .command = "i",
          .help = "Show system status\r\n",
          .func = sys_cli,
      },
      {
          .command = "assert",
          .help = "Assert system\r\n",
          .func = assert_cli,
      },
      {
          .command = "rec2play",
          .help = "Play capture content\n",
          .func = capture_to_player_cli,
      },
      {
          .command = "wifi",
          .help = "wifi ssid psw\r\n",
          .func = wifi_cli,
      },
      {
          .command = "wifi_clear",
          .help = "Erase saved wifi credentials from NVS (reboot to take effect)\r\n",
          .func = wifi_clear_cli,
      },
      {
          .command = "cloud_center_reregister",
          .help = "Discard cached Cloud Center provisioning and register again now (new MQTT credentials, "
                   "new Janus room)\r\n",
          .func = cloud_center_reregister_cli,
      },
      {
          .command = "m",
          .help = "measure system loading\r\n",
          .func = measure_cli,
      },
      {
          .command = "servo",
          .help = "Pulse a servo: servo <0|1> <0|1> (0=GPIO26, 1=GPIO27; direction 0=reverse, 1=forward; runs "
                   "SERVO_PULSE_DURATION_MS then stops)\n",
          .func = servo_cli,
      },
      {
          .command = "servo_speed",
          .help = "Set continuous-rotation speed: servo_speed <0|1> <-100 to 100> (0=stop)\n",
          .func = servo_speed_cli,
      },
  };
  for (int i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
  }
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
  return 0;
}

static void thread_scheduler(const char* thread_name, media_lib_thread_cfg_t* schedule_cfg) {
  if (strcmp(thread_name, "venc_0") == 0) {
    // For H264 may need huge stack if use hardware encoder can set it to small value
    schedule_cfg->priority = 10;
#if CONFIG_IDF_TARGET_ESP32S3
    schedule_cfg->stack_size = 20 * 1024;
#endif
  }
#ifdef WEBRTC_SUPPORT_OPUS
  else if (strcmp(thread_name, "aenc_0") == 0) {
    // For OPUS encoder it need huge stack, when use G711 can set it to small value
    schedule_cfg->stack_size = 40 * 1024;
    schedule_cfg->priority = 10;
    schedule_cfg->core_id = 1;
  }
#endif
  else if (strcmp(thread_name, "AUD_SRC") == 0) {
    schedule_cfg->priority = 15;
  } else if (strcmp(thread_name, "pc_task") == 0) {
    schedule_cfg->stack_size = 25 * 1024;
    schedule_cfg->priority = 18;
    schedule_cfg->core_id = 1;
  }
  if (strcmp(thread_name, "start") == 0) {
    schedule_cfg->stack_size = 6 * 1024;
  }
  // The default 4KB (MEDIA_LIB_DEFAULT_THREAD_STACK_SIZE) is already tight for
  // start_webrtc()'s call chain into esp_webrtc_open(); start_webrtc() now also
  // stack-allocates a cloud_center_provisioning_t (~350 bytes, see webrtc.c),
  // which was enough to overflow it in practice. Double the stack rather than
  // trimming the struct — this thread does nothing else stack-hungry.
  else if (strcmp(thread_name, "janus_retry") == 0) {
    schedule_cfg->stack_size = 8 * 1024;
  }
}

static void capture_scheduler(const char* name, esp_capture_thread_schedule_cfg_t* schedule_cfg) {
  media_lib_thread_cfg_t cfg = {
      .stack_size = schedule_cfg->stack_size,
      .priority = schedule_cfg->priority,
      .core_id = schedule_cfg->core_id,
  };
  schedule_cfg->stack_in_ext = true;
  thread_scheduler(name, &cfg);
  schedule_cfg->stack_size = cfg.stack_size;
  schedule_cfg->priority = cfg.priority;
  schedule_cfg->core_id = cfg.core_id;
}

static char* get_network_ip(void) {
  media_lib_ipv4_info_t ip_info;
  media_lib_netif_get_ipv4_info(MEDIA_LIB_NET_TYPE_STA, &ip_info);
  return media_lib_ipv4_ntoa(&ip_info.ip);
}

void sctp_show_details(bool enable);

static void mqtt_control_cmd_handler(const char *cmd, void *ctx) {
  if (!cmd) {
    return;
  }
  int64_t now_ms = esp_timer_get_time() / 1000;
  if (strcmp(cmd, "OPEN_WEBRTC") == 0) {
    atomic_store(&s_last_heartbeat_ms, now_ms);
    s_last_open_request_ms = now_ms;
    if (!webrtc_is_running()) {
      ESP_LOGI(TAG, "MQTT command: OPEN_WEBRTC");
      start_webrtc(NULL);
    }
  } else if (strcmp(cmd, "CLOSE_WEBRTC") == 0) {
    ESP_LOGI(TAG, "MQTT command: CLOSE_WEBRTC");
    s_last_open_request_ms = 0;
    stop_webrtc();
  } else if (strcmp(cmd, "HEARTBEAT") == 0) {
    atomic_store(&s_last_heartbeat_ms, now_ms);
    s_last_open_request_ms = now_ms;
    if (!webrtc_is_running()) {
      ESP_LOGI(TAG, "MQTT command: HEARTBEAT -> OPEN_WEBRTC");
      start_webrtc(NULL);
    }
  } else {
    // Forward user control commands (e.g. Up/Down/Left/Right/Stop) to WebRTC app logic.
    send_cmd((char *)cmd);
  }
}

static int get_wifi_rssi_dbm(void) {
  wifi_ap_record_t ap_info = {0};
  if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
    return ap_info.rssi;
  }
  return -127;
}

static void publish_webrtc_status(const char *state, const char *reason) {
  char payload[220];
  bool running = webrtc_is_running();
  bool connected = webrtc_is_connected();
  int wifi_rssi = get_wifi_rssi_dbm();
  if (reason && reason[0]) {
    snprintf(payload, sizeof(payload),
             "{\"webrtc\":\"%s\",\"running\":%s,\"connected\":%s,\"wifi_rssi\":%d,\"reason\":\"%s\"}",
             state, running ? "true" : "false", connected ? "true" : "false", wifi_rssi, reason);
  } else {
    snprintf(payload, sizeof(payload),
             "{\"webrtc\":\"%s\",\"running\":%s,\"connected\":%s,\"wifi_rssi\":%d}",
             state, running ? "true" : "false", connected ? "true" : "false", wifi_rssi);
  }
  mqtt_bridge_publish_json("status", payload);
}

static void mqtt_control_loop(void) {
  int64_t now_ms = esp_timer_get_time() / 1000;
  bool connected = webrtc_is_connected();
  bool running = webrtc_is_running();
  int64_t hb_ms = atomic_load(&s_last_heartbeat_ms);

  if (connected != s_webrtc_state_last) {
    s_webrtc_state_last = connected;
    if (connected) {
      publish_webrtc_status("ready", NULL);
    } else {
      publish_webrtc_status("stopped", NULL);
    }
  }
  if (mqtt_bridge_is_connected() && now_ms > s_last_status_pub_ms + WEBRTC_STATUS_PUB_PERIOD_MS) {
    s_last_status_pub_ms = now_ms;
    publish_webrtc_status(connected ? "ready" : (running ? "connecting" : "idle"), NULL);
  }

  if (running && !connected) {
    bool open_requested_recently = s_last_open_request_ms > 0 &&
                                   (now_ms - s_last_open_request_ms) <= WEBRTC_HEARTBEAT_TIMEOUT_MS;
    bool connect_stuck = s_last_open_request_ms > 0 &&
                         (now_ms - s_last_open_request_ms) > WEBRTC_CONNECT_RECOVER_TIMEOUT_MS;
    bool cooldown_ok = (now_ms - s_last_recover_ms) > WEBRTC_CONNECT_RECOVER_COOLDOWN_MS;
    if (open_requested_recently && connect_stuck && cooldown_ok) {
      ESP_LOGW(TAG, "WebRTC stuck in connecting state, auto-restarting for recovery");
      s_last_recover_ms = now_ms;
      stop_webrtc();
      publish_webrtc_status("connecting", "auto_recover_restart");
      start_webrtc(NULL);
      return;
    }
  }

  if (running && hb_ms > 0 && now_ms - hb_ms > WEBRTC_HEARTBEAT_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Heartbeat timeout, stopping WebRTC to save power");
    stop_webrtc();
    publish_webrtc_status("stopped", "heartbeat_timeout");
    atomic_store(&s_last_heartbeat_ms, 0);
    s_last_open_request_ms = 0;
  }
}

static uint32_t s_mqtt_provisioning_version_seen = 0;
// s_mqtt_provisioning_version_seen alone can't distinguish "never synced this boot"
// from "already synced version 0" — cloud_center_client_get_provisioning_version()
// is an in-memory counter that resets to 0 on every boot, same as this tracker's own
// initializer, so on a device that was already provisioned by a *previous* boot the
// very first comparison after a fresh boot would be 0 == 0 and silently never start
// the bridge at all. This flag forces the first post-boot (or post-disconnect) check
// to always proceed regardless of the version number.
static bool s_mqtt_synced_once = false;

// The broker address/credentials aren't known at connect time — they're handed back
// by Cloud Center registration and saved to NVS (cloud_center_client_get_provisioning()),
// which may not exist yet on a fresh device. Compares the provisioning *version* rather
// than the broker URI string, since a credential rotation (doc/design.md §3 step 8) can
// leave the host:port unchanged but still needs the bridge restarted with the new
// username/password. Called from the main loop so the bridge starts as soon as
// provisioning appears.
static void sync_mqtt_broker(void) {
  cloud_center_provisioning_t prov;
  if (!cloud_center_client_get_provisioning(&prov)) {
    return;
  }
  uint32_t version = cloud_center_client_get_provisioning_version();
  if (s_mqtt_synced_once && version == s_mqtt_provisioning_version_seen) {
    return;
  }
  s_mqtt_synced_once = true;
  s_mqtt_provisioning_version_seen = version;
  mqtt_bridge_stop();
  char uri[CLOUD_CENTER_MQTT_HOST_MAX_LEN + 16];
  snprintf(uri, sizeof(uri), "mqtt://%s:%u", prov.mqtt_host, (unsigned)prov.mqtt_port);
  mqtt_bridge_start(uri, prov.mqtt_username, prov.mqtt_password);
  ESP_LOGI(TAG, "MQTT broker set to %s (user=%s)", uri, prov.mqtt_username);
}

// Fired when the broker rejects our saved credentials (doc/design.md §3 step 8) —
// discard them and re-register, same as if the device had never provisioned at all.
static void on_mqtt_auth_failure(void *ctx) {
  ESP_LOGW(TAG, "MQTT credentials rejected; re-registering with the Cloud Center");
  cloud_center_client_force_reregister();
  mqtt_bridge_stop();
  s_mqtt_synced_once = false;
}

// Set once init_board()/media_sys_buildup() have finished (app_main(), below). Gates
// cloud_center_client_start() so its registration NVS writes (7 keys on success) can
// never land during the codec/camera bring-up window: this handler fires the instant
// Wi-Fi connects, which — since app_main() also only calls init_board() right after
// Wi-Fi connects — would otherwise race directly against it. A flash write briefly
// disables interrupts/cache on both cores, which can disrupt timing-sensitive I2C
// transactions; the pre-existing registration call never wrote to NVS, so this race
// window existed before too but never mattered until now.
static bool s_board_ready = false;

static int network_event_handler(bool connected) {
  if (connected) {
    mqtt_bridge_set_cmd_handler(mqtt_control_cmd_handler, NULL);
    mqtt_bridge_set_auth_failure_handler(on_mqtt_auth_failure, NULL);
    ESP_LOGI(TAG, "Network ready at %s", get_network_ip());
    if (s_board_ready) {
      cloud_center_client_start();
      ESP_LOGI(TAG, "Cloud Center status page at http://%s:8081/", get_network_ip());
    }
    // sctp_show_details(true);
  } else {
    mqtt_bridge_stop();
    s_mqtt_synced_once = false;
    stop_webrtc();
    atomic_store(&s_last_heartbeat_ms, 0);
    s_last_open_request_ms = 0;
    s_last_recover_ms = 0;
    s_last_status_pub_ms = 0;
  }
  return 0;
}

void app_main(void) {
  esp_log_level_set("*", ESP_LOG_INFO);
  // Suppress verbose per-packet resend logs from peer_default during packet loss.
  esp_log_level_set("PEER_DEF", ESP_LOG_WARN);
  init_console();
  // media_lib_thread_sleep() below needs the OS adapter registered first; this is just
  // callback registration, not hardware bring-up, so it's fine to do before wifi connects.
  media_lib_add_default_adapter();
  esp_capture_set_thread_scheduler(capture_scheduler);
  media_lib_thread_set_schedule_cb(thread_scheduler);

  // No compile-time credentials: rely on NVS (populated by the wifi_provisioning AP setup
  // page on first boot / after a connect failure); network_init() falls back to that when
  // ssid/password are NULL.
  network_init(NULL, NULL, network_event_handler);

  // Hold off on camera/media/servo bring-up until wifi is actually connected. While
  // disconnected, network.c's retry logic (and the wifi_provisioning AP fallback it starts
  // after repeated failures) runs entirely off the wifi event loop, so this just idles.
  ESP_LOGI(TAG, "Waiting for wifi connection before starting camera/media");
  while (!network_is_connected()) {
    media_lib_thread_sleep(200);
  }
  ESP_LOGI(TAG, "Wifi connected, starting camera/media");

  ESP_ERROR_CHECK(servo_controller_init());
  init_board();
  media_sys_buildup();

  // Only now is it safe to let the Cloud Center client run (see s_board_ready above).
  // Wi-Fi is already connected at this point (the busy-wait above only exits once it
  // is), so start it directly instead of waiting for network_event_handler to fire
  // again — it won't, since we're already connected.
  s_board_ready = true;
  cloud_center_client_start();
  ESP_LOGI(TAG, "Cloud Center status page at http://%s:8081/", get_network_ip());

  while (1) {
    // int64_t boottime_ms = esp_timer_get_time();
    // UpdateLed(boottime_ms);
    media_lib_thread_sleep(2000);
    query_webrtc();
    sync_mqtt_broker();
    mqtt_control_loop();
    // print_memory_info();
  }
}
