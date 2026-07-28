#include "servo_controller.h"

#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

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
    ESP_RETURN_ON_ERROR(servo_controller_set_angle(0, 90), TAG, "center servo 0");
    ESP_RETURN_ON_ERROR(servo_controller_set_angle(1, 90), TAG, "center servo 1");
    ESP_LOGI(TAG, "LEDC PWM ready: servo 0 GPIO%d, servo 1 GPIO%d", s_servo_gpio[0], s_servo_gpio[1]);
    return ESP_OK;
}

esp_err_t servo_controller_set_pulse_width_us(unsigned int servo, uint32_t pulse_width_us)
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

esp_err_t servo_controller_set_angle(unsigned int servo, unsigned int angle)
{
    ESP_RETURN_ON_FALSE(angle <= SERVO_SG90_MAX_ANGLE_DEGREES, ESP_ERR_INVALID_ARG, TAG, "angle must be 0-180");
    const uint32_t pulse_width_us = SERVO_SG90_MIN_PULSE_WIDTH_US +
                                    (angle * (SERVO_SG90_MAX_PULSE_WIDTH_US - SERVO_SG90_MIN_PULSE_WIDTH_US)) /
                                        SERVO_SG90_MAX_ANGLE_DEGREES;
    return servo_controller_set_pulse_width_us(servo, pulse_width_us);
}

esp_err_t servo_controller_disable(unsigned int servo)
{
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    ESP_RETURN_ON_ERROR(validate_servo(servo), TAG, "invalid servo");
    return ledc_stop(LEDC_LOW_SPEED_MODE, s_servo_channels[servo], 0);
}
