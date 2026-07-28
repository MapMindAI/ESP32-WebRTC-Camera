#pragma once

#include <stdint.h>

#include "esp_err.h"

#define SERVO_CONTROLLER_COUNT 2

/* TowerPro SG90 nominal control signal: 50 Hz, 1.0 ms (0 deg) to 2.0 ms (180 deg). */
#define SERVO_SG90_PWM_FREQUENCY_HZ 50U
#define SERVO_SG90_MIN_PULSE_WIDTH_US 1000U
#define SERVO_SG90_CENTER_PULSE_WIDTH_US 1500U
#define SERVO_SG90_MAX_PULSE_WIDTH_US 2000U
#define SERVO_SG90_MAX_ANGLE_DEGREES 180U

/** Configure 50 Hz PWM outputs for SG90 servos on GPIO26 and GPIO27. */
esp_err_t servo_controller_init(void);

/** Set an SG90 position in degrees. Valid range: 0 to SERVO_SG90_MAX_ANGLE_DEGREES. */
esp_err_t servo_controller_set_angle(unsigned int servo, unsigned int angle);

/** Set an SG90 pulse width directly. Valid range: 1000 to 2000 microseconds. */
esp_err_t servo_controller_set_pulse_width_us(unsigned int servo, uint32_t pulse_width_us);

/** Stop driving a servo by holding its PWM output low. */
esp_err_t servo_controller_disable(unsigned int servo);
