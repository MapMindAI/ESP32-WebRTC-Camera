#pragma once

#include <stdint.h>

#include "esp_err.h"

#define SERVO_CONTROLLER_COUNT 2

/* Continuous-rotation SG90: 50 Hz control signal, 1.0 ms (full speed reverse) to 2.0 ms (full speed forward),
 * 1.5 ms stopped. */
#define SERVO_SG90_PWM_FREQUENCY_HZ 50U
#define SERVO_SG90_MIN_PULSE_WIDTH_US 1000U
#define SERVO_SG90_CENTER_PULSE_WIDTH_US 1500U
#define SERVO_SG90_MAX_PULSE_WIDTH_US 2000U

#define SERVO_SPEED_MIN (-100)
#define SERVO_SPEED_MAX 100

/*
 * This continuous-rotation SG90 has a mechanical deadband: pulse widths within roughly
 * SERVO_SG90_CENTER_PULSE_WIDTH_US +/- (SERVO_SPEED_DEADBAND scaled to us) don't move it at all, so any
 * nonzero speed magnitude at or below this is otherwise silently ignored. Tune by testing the smallest
 * speed magnitude that reliably starts the servo moving.
 */
#define SERVO_SPEED_DEADBAND 20

/* Speed and duration used by servo_controller_run_pulse(). */
#define SERVO_PULSE_SPEED 50
#define SERVO_PULSE_DURATION_MS 150U

/** Configure 50 Hz PWM outputs for SG90 servos on GPIO26 and GPIO27. */
esp_err_t servo_controller_init(void);

/** Set continuous-rotation speed. Valid range: SERVO_SPEED_MIN to SERVO_SPEED_MAX, 0 = stopped. */
esp_err_t servo_controller_set_speed(unsigned int servo, int speed);

/**
 * Run a servo at SERVO_PULSE_SPEED for SERVO_PULSE_DURATION_MS, then stop.
 * direction 0 runs in reverse, direction 1 runs forward. Blocks for the pulse duration.
 */
esp_err_t servo_controller_run_pulse(unsigned int servo, unsigned int direction);
