#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define RECEIVER_GPIO GPIO_NUM_19
#define IDLE_US 150000
#define MAX_INTERVALS 768

static portMUX_TYPE capture_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    int64_t start_us;
    int64_t last_us;
    uint32_t durations[MAX_INTERVALS];
    size_t count;
    bool last_high;
    bool overflow;
} capture;
static uint32_t output[MAX_INTERVALS];

static void record_edge(void *argument)
{
    (void)argument;
    int64_t now = esp_timer_get_time();
    bool high = gpio_get_level(RECEIVER_GPIO);

    portENTER_CRITICAL_ISR(&capture_lock);
    if (!capture.start_us) {
        if (!high) {
            capture.start_us = now;
            capture.last_us = now;
            capture.last_high = false;
        }
    } else if (high != capture.last_high) {
        int64_t duration = now - capture.last_us;
        if (!capture.last_high || duration < IDLE_US) {
            if (capture.count < MAX_INTERVALS && duration > 0 && duration <= UINT32_MAX) {
                capture.durations[capture.count++] = (uint32_t)duration;
            } else {
                capture.overflow = true;
            }
            capture.last_us = now;
            capture.last_high = high;
        }
    }
    portEXIT_CRITICAL_ISR(&capture_lock);
}

void app_main(void)
{
    gpio_config_t input = {
        .pin_bit_mask = 1ULL << RECEIVER_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&input));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(RECEIVER_GPIO, record_edge, NULL));

    int64_t heartbeat_us = 0;
    unsigned sequence = 0;
    while (true) {
        size_t count = 0;
        bool rejected = false;
        int64_t start = 0;
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&capture_lock);
        if (capture.start_us && now - capture.last_us >= IDLE_US) {
            start = capture.start_us;
            rejected = capture.overflow || !capture.last_high;
            if (!rejected && capture.count >= 3 && (capture.count % 2) &&
                capture.last_us - capture.start_us >= 1000) {
                count = capture.count;
                memcpy(output, capture.durations, count * sizeof(output[0]));
            }
            capture.start_us = 0;
            capture.count = 0;
            capture.overflow = false;
        }
        portEXIT_CRITICAL(&capture_lock);

        if (count) {
            printf("IR_CAPTURE_V1 %u %" PRId64 " ", ++sequence, start);
            for (size_t i = 0; i < count; i++) {
                printf("%s%" PRIu32, i == 0 ? "" : ",", output[i]);
            }
            puts("");
            fflush(stdout);
        } else if (rejected) {
            puts("IR_CAPTURE_DROPPED overflow_or_stuck_low");
            fflush(stdout);
        }
        if (now >= heartbeat_us) {
            printf("IR_CAPTURE_READY gpio=%d idle_level=%d\n",
                   RECEIVER_GPIO, gpio_get_level(RECEIVER_GPIO));
            fflush(stdout);
            heartbeat_us = now + 3000000;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
