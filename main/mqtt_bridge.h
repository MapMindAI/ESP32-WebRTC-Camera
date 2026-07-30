#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*mqtt_bridge_cmd_handler_t)(const char *cmd, void *ctx);
typedef void (*mqtt_bridge_auth_failure_handler_t)(void *ctx);

/**
 * @brief  Start the MQTT bridge against the given broker
 *
 * @param[in]  broker_uri  Broker URI, e.g. "mqtt://192.168.1.50:1883"
 * @param[in]  username    MQTT username — also used as the topic prefix
 *                          ("<username>/command", "<username>/memory", "<username>/status")
 * @param[in]  password    MQTT password
 *
 * Callers derive all three from cloud_center_client_get_provisioning() (see
 * cloud_center_client.h) rather than a compile-time Kconfig value.
 *
 * @return
 *      - 0       On success
 *      - Others  Missing/invalid arguments or failed to init the MQTT client
 */
int mqtt_bridge_start(const char *broker_uri, const char *username, const char *password);
void mqtt_bridge_stop(void);
void mqtt_bridge_set_cmd_handler(mqtt_bridge_cmd_handler_t handler, void *ctx);

/**
 * @brief  Register a callback fired once (per mqtt_bridge_start() lifetime) if the
 *         broker rejects our username/password
 *
 * Used to trigger re-registration when saved credentials go stale (doc/design.md
 * §3 step 8) — see main.c's on_mqtt_auth_failure().
 */
void mqtt_bridge_set_auth_failure_handler(mqtt_bridge_auth_failure_handler_t handler, void *ctx);

int mqtt_bridge_publish_json(const char *topic_suffix, const char *json);
bool mqtt_bridge_is_connected(void);

#ifdef __cplusplus
}
#endif
