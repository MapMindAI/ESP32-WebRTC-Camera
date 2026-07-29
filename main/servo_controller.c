#include "servo_controller.h"

#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SERVO_PWM_RESOLUTION LEDC_TIMER_14_BIT

static const char *TAG = "servo";
static const int s_servo_gpio[SERVO_CONTROLLER_COUNT] = {26, 27};
static const ledc_channel_t s_servo_channels[SERVO_CONTROLLER_COUNT] = {LEDC_CHANNEL_0, LEDC_CHANNEL_1};
static bool s_initialized;

static esp_err_t validate_servo(unsigned int servo)
{
    return servo < SERVO_CONTROLLER_COUNT ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static uint32_t pulse_width_to_duty(uint32_t pulse_width_us)
{
    const uint32_t max_duty = (1U << SERVO_PWM_RESOLUTION) - 1U;
    const uint32_t duty = (pulse_width_us * SERVO_SG90_PWM_FREQUENCY_HZ * (max_duty + 1U)) / 1000000U;
    return duty > max_duty ? max_duty : duty;
}

static esp_err_t set_pulse_width_us(unsigned int servo, uint32_t pulse_width_us)
{
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    ESP_RETURN_ON_ERROR(validate_servo(servo), TAG, "invalid servo");
    ESP_RETURN_ON_FALSE(pulse_width_us >= SERVO_SG90_MIN_PULSE_WIDTH_US &&
                            pulse_width_us <= SERVO_SG90_MAX_PULSE_WIDTH_US,
                        ESP_ERR_INVALID_ARG, TAG, "pulse width must be %u-%u us",
                        SERVO_SG90_MIN_PULSE_WIDTH_US, SERVO_SG90_MAX_PULSE_WIDTH_US);
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, s_servo_channels[servo],
                                      pulse_width_to_duty(pulse_width_us)),
                        TAG, "set duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, s_servo_channels[servo]);
}

esp_err_t servo_controller_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    const ledc_timer_config_t timer_config = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = SERVO_PWM_RESOLUTION,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = SERVO_SG90_PWM_FREQUENCY_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_config), TAG, "configure timer");

    for (unsigned int servo = 0; servo < SERVO_CONTROLLER_COUNT; ++servo) {
        const ledc_channel_config_t channel_config = {
            .gpio_num = s_servo_gpio[servo],
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = s_servo_channels[servo],
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = LEDC_TIMER_0,
            .duty = 0,
            .hpoint = 0,
        };
        ESP_RETURN_ON_ERROR(ledc_channel_config(&channel_config), TAG, "configure channel");
    }

    s_initialized = true;
    ESP_RETURN_ON_ERROR(servo_controller_set_speed(0, 0), TAG, "stop servo 0");
    ESP_RETURN_ON_ERROR(servo_controller_set_speed(1, 0), TAG, "stop servo 1");
    ESP_LOGI(TAG, "LEDC PWM ready: servo 0 GPIO%d, servo 1 GPIO%d", s_servo_gpio[0], s_servo_gpio[1]);
    return ESP_OK;
}

esp_err_t servo_controller_set_speed(unsigned int servo, int speed)
{
    ESP_RETURN_ON_FALSE(speed >= SERVO_SPEED_MIN && speed <= SERVO_SPEED_MAX, ESP_ERR_INVALID_ARG, TAG,
                        "speed must be %d to %d", SERVO_SPEED_MIN, SERVO_SPEED_MAX);
    if (speed == 0) {
        return set_pulse_width_us(servo, SERVO_SG90_CENTER_PULSE_WIDTH_US);
    }

    /* Map nonzero magnitudes onto the pulse range outside the deadband, so every nonzero speed actually
     * moves the servo and the full magnitude range still spans deadband edge to full speed. */
    const int32_t half_range_us = (int32_t)(SERVO_SG90_MAX_PULSE_WIDTH_US - SERVO_SG90_MIN_PULSE_WIDTH_US) / 2;
    const int32_t deadband_us = (SERVO_SPEED_DEADBAND * half_range_us) / SERVO_SPEED_MAX;
    const int32_t usable_range_us = half_range_us - deadband_us;
    const int32_t magnitude = speed < 0 ? -speed : speed;
    const int32_t offset_us = deadband_us + ((magnitude - 1) * usable_range_us) / (SERVO_SPEED_MAX - 1);
    const uint32_t pulse_width_us =
        (uint32_t)((int32_t)SERVO_SG90_CENTER_PULSE_WIDTH_US + (speed > 0 ? offset_us : -offset_us));
    return set_pulse_width_us(servo, pulse_width_us);
}

esp_err_t servo_controller_run_pulse(unsigned int servo, unsigned int direction)
{
    ESP_RETURN_ON_FALSE(direction == 0 || direction == 1, ESP_ERR_INVALID_ARG, TAG, "direction must be 0 or 1");
    const int speed = direction == 0 ? -SERVO_PULSE_SPEED : SERVO_PULSE_SPEED;
    ESP_RETURN_ON_ERROR(servo_controller_set_speed(servo, speed), TAG, "start pulse");
    vTaskDelay(pdMS_TO_TICKS(SERVO_PULSE_DURATION_MS));
    return servo_controller_set_speed(servo, 0);
}
