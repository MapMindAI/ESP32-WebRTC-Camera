/* General settings

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#pragma once

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Board name setting refer to `codec_board` README.md for more details
 */
#if CONFIG_IDF_TARGET_ESP32P4
#define TEST_BOARD_NAME "ESP32_P4_DEV_V14"
#else
#define TEST_BOARD_NAME "S3_Korvo_V2"
#endif

/**
 * @brief  Video resolution settings
 */
#if CONFIG_IDF_TARGET_ESP32P4
// #define VIDEO_WIDTH  1920
// #define VIDEO_HEIGHT 1080
#define VIDEO_FPS 25

#ifdef CONFIG_CAMERA_OV5647_MIPI_RAW8_800X1280_50FPS
#define VIDEO_WIDTH 800
#define VIDEO_HEIGHT 1280
#elif defined(CONFIG_CAMERA_OV5647_MIPI_RAW8_800X640_50FPS)
#define VIDEO_WIDTH 800
#define VIDEO_HEIGHT 640
#elif defined(CONFIG_CAMERA_OV5647_MIPI_RAW8_800X800_50FPS)
#define VIDEO_WIDTH 800
#define VIDEO_HEIGHT 800
#elif defined(CONFIG_CAMERA_OV5647_MIPI_RAW10_1920X1080_30FPS)
#define VIDEO_WIDTH 1920
#define VIDEO_HEIGHT 1080
#elif defined(CONFIG_CAMERA_OV5647_MIPI_RAW10_1280X960_BINNING_45FPS)
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#endif

#else
#define VIDEO_WIDTH 320
#define VIDEO_HEIGHT 240
#define VIDEO_FPS 10
#endif

/**
 * @brief  Whether enable data channel
 */
#define DATA_CHANNEL_ENABLED (true)
/* Disable data-channel stress traffic by default to keep video stable. */
#define DATA_CHANNEL_STRESS_TEST (false)

/* Lower default video bitrate to reduce burst loss/NACK storms on noisy Wi-Fi. */
#define WEBRTC_VIDEO_BITRATE_START (350000)
#define WEBRTC_VIDEO_BITRATE_STABLE (550000)
#define WEBRTC_AUDIO_BITRATE (20000)

/**
 * @brief  Device display name, reported to the Cloud Center at registration
 *         (see cloud_center_client.c) and used as the Janus room's publisher
 *         display name. Not tied to any particular signaling mode.
 */
#define DEVICE_DISPLAY_NAME CONFIG_DOORBELL_DISPLAY_NAME

/**
 * @brief  MQTT broker address, credentials, and topic prefix are no longer compile-time
 *         values: they're handed back by the Cloud Center's POST /device/register
 *         response and saved to NVS (see cloud_center_client.h's
 *         cloud_center_provisioning_t / cloud_center_client_get_provisioning()).
 *         Likewise, Janus room id/pin/signal URL come from that same response
 *         (cloud_center_provisioning_t.janus_*) instead of Kconfig.
 */

#if CONFIG_IDF_TARGET_ESP32P4
/**
 * @brief  GPIO for ring button
 *
 * @note  When use ESP32P4-Fuction-Ev-Board, GPIO35(boot button) is connected RMII_TXD1
 *        When enable `NETWORK_USE_ETHERNET` will cause socket error
 *        User must replace it to a unused GPIO instead (like GPIO27)
 */
#define DOOR_BELL_RING_BUTTON 35
#else
/**
 * @brief  GPIO for ring button
 *
 * @note  When use ESP32S3-KORVO-V3 Use ADC button as ring button
 */
#define DOOR_BELL_RING_BUTTON 5
#endif

#ifdef __cplusplus
}
#endif
