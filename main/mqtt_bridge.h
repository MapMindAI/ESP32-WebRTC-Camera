#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*mqtt_bridge_cmd_handler_t)(const char *cmd, void *ctx);

/**
 * @brief  Start the MQTT bridge against the given broker
 *
 * @param[in]  broker_uri  Broker URI, e.g. "mqtt://192.168.10.39:1883". Callers derive this
 *                          at runtime (see cloud_center_client_get_mqtt_broker_uri()) rather
 *                          than a compile-time Kconfig value.
 *
 * @return
 *      - 0       On success
 *      - Others  Missing/invalid broker_uri or failed to init the MQTT client
 */
int mqtt_bridge_start(const char *broker_uri);
void mqtt_bridge_stop(void);
void mqtt_bridge_set_cmd_handler(mqtt_bridge_cmd_handler_t handler, void *ctx);
int mqtt_bridge_publish_json(const char *topic_suffix, const char *json);
bool mqtt_bridge_is_connected(void);

#ifdef __cplusplus
}
#endif
