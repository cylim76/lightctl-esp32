#include "rf433_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_config.h"
#include "device_control.h"
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ir_types.h"
#include "rf433_gesture.h"
#include "rf433_storage.h"
#include "settings.h"

#define RF433_SYMBOL_CAPACITY       (RF433_MAX_PULSES / 2)
#define RF433_LEARN_REPEATS_REQUIRED 3U
#define RF433_MIN_VALID_PULSES       16U
#define RF433_TASK_STACK             4096U

_Static_assert(APP_RF433_RX_MIN_PULSE_NS <= 3000,
               "ESP32-C6 RMT RX hardware glitch filter must remain below about 3.18 us");

static const char *TAG = "rf433";
static rmt_channel_handle_t s_rx_channel;
static QueueHandle_t s_rx_queue;
static SemaphoreHandle_t s_mutex;
static rmt_symbol_word_t *s_symbols;
static rf433_status_t s_status;
static rf433_remote_profile_t s_profiles[RF433_REMOTE_COUNT];
static rf433_gesture_state_t s_gesture_state;
static int64_t s_learning_deadline_us;
static int64_t s_ignore_gestures_until_us;
static volatile uint32_t s_queue_overruns;

const char *rf433_action_name(rf433_action_t action)
{
    switch (action) {
    case RF433_ACTION_LIGHT_ALL_ON: return "LIGHT_ALL_ON";
    case RF433_ACTION_LIGHT_ALL_OFF: return "LIGHT_ALL_OFF";
    case RF433_ACTION_LIGHT_LEFT_ON: return "LIGHT_LEFT_ON";
    case RF433_ACTION_LIGHT_LEFT_OFF: return "LIGHT_LEFT_OFF";
    case RF433_ACTION_LIGHT_CENTER_ON: return "LIGHT_CENTER_ON";
    case RF433_ACTION_LIGHT_CENTER_OFF: return "LIGHT_CENTER_OFF";
    case RF433_ACTION_LIGHT_RIGHT_ON: return "LIGHT_RIGHT_ON";
    case RF433_ACTION_LIGHT_RIGHT_OFF: return "LIGHT_RIGHT_OFF";
    case RF433_ACTION_AC_OFF: return "AC_OFF";
    case RF433_ACTION_AC_COOL: return "AC_COOL";
    case RF433_ACTION_AC_HEAT: return "AC_HEAT";
    default: return "NONE";
    }
}

static bool valid_action(rf433_action_t action)
{
    /* The current user-configurable RF policy is deliberately limited to
       explicit lighting ON/OFF actions. Keep the reserved AC enum values out
       of persisted profiles until an AC gesture workflow is specified. */
    return action >= RF433_ACTION_NONE && action <= RF433_ACTION_LIGHT_RIGHT_OFF;
}

static esp_err_t submit_action(rf433_action_t action, uint32_t *command_id)
{
    switch (action) {
    case RF433_ACTION_NONE:
        *command_id = 0;
        return ESP_OK;
    case RF433_ACTION_LIGHT_ALL_ON:
        return device_control_submit_target_state(SCHEDULE_TARGET_LIGHT_ALL, true,
                                                  "rf433_remote", command_id);
    case RF433_ACTION_LIGHT_ALL_OFF:
        return device_control_submit_target_state(SCHEDULE_TARGET_LIGHT_ALL, false,
                                                  "rf433_remote", command_id);
    case RF433_ACTION_LIGHT_LEFT_ON:
    case RF433_ACTION_LIGHT_LEFT_OFF:
        return device_control_submit_target_state(SCHEDULE_TARGET_LIGHT_LEFT,
                                                  action == RF433_ACTION_LIGHT_LEFT_ON,
                                                  "rf433_remote", command_id);
    case RF433_ACTION_LIGHT_CENTER_ON:
    case RF433_ACTION_LIGHT_CENTER_OFF:
        return device_control_submit_target_state(SCHEDULE_TARGET_LIGHT_CENTER,
                                                  action == RF433_ACTION_LIGHT_CENTER_ON,
                                                  "rf433_remote", command_id);
    case RF433_ACTION_LIGHT_RIGHT_ON:
    case RF433_ACTION_LIGHT_RIGHT_OFF:
        return device_control_submit_target_state(SCHEDULE_TARGET_LIGHT_RIGHT,
                                                  action == RF433_ACTION_LIGHT_RIGHT_ON,
                                                  "rf433_remote", command_id);
    case RF433_ACTION_AC_OFF:
        return device_control_submit_target(SCHEDULE_TARGET_AC_GROUP, "rf433_remote", command_id);
    case RF433_ACTION_AC_COOL:
        return device_control_submit_ir_scene(IR_SLOT_COOL_ON, "rf433_remote", command_id);
    case RF433_ACTION_AC_HEAT:
        return device_control_submit_ir_scene(IR_SLOT_HEAT_ON, "rf433_remote", command_id);
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

static void execute_gesture(const rf433_gesture_event_t *event)
{
    if (!event || event->remote_index >= RF433_REMOTE_COUNT ||
        event->gesture < RF433_GESTURE_SINGLE || event->gesture > RF433_GESTURE_LONG) return;
    rf433_action_t action;
    uint8_t toggle_target;
    char remote_name[RF433_REMOTE_NAME_LENGTH];
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    action = s_profiles[event->remote_index].actions[event->gesture];
    toggle_target = s_profiles[event->remote_index].toggle_target;
    strlcpy(remote_name, s_profiles[event->remote_index].name, sizeof(remote_name));
    xSemaphoreGive(s_mutex);

    uint32_t command_id = 0;
    if (toggle_target && event->gesture != RF433_GESTURE_SINGLE) return;
    if (toggle_target) action = RF433_ACTION_NONE;
    esp_err_t err = toggle_target ?
        device_control_submit_toggle((schedule_target_t)(toggle_target - 1), "rf433_remote", &command_id) :
        submit_action(action, &command_id);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_status.last_remote_index = event->remote_index;
    s_status.last_gesture = event->gesture;
    s_status.last_action = action;
    s_status.last_toggle_target = toggle_target;
    s_status.last_action_uptime_ms = esp_timer_get_time() / 1000;
    s_status.last_command_id = command_id;
    if (err != ESP_OK) {
        snprintf(s_status.last_error, sizeof(s_status.last_error),
                 "remote action submit failed: %s", esp_err_to_name(err));
    } else {
        s_status.last_error[0] = '\0';
    }
    xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "%s %s -> %s %s command=%lu held=%lums repeats=%u",
             remote_name[0] ? remote_name : "Remote",
             rf433_gesture_name(event->gesture), toggle_target ? "LIGHT_TOGGLE" : rf433_action_name(action),
             err == ESP_OK ? "queued" : esp_err_to_name(err),
             (unsigned long)command_id, (unsigned long)event->held_ms,
             event->repeat_frames);
}

static int match_remote_locked(const rf433_frame_t *frame)
{
    for (uint8_t index = 0; index < RF433_REMOTE_COUNT; ++index) {
        if (s_profiles[index].configured &&
            rf433_frames_similar(&s_profiles[index].signature, frame)) return index;
    }
    return -1;
}

static bool rx_done_callback(rmt_channel_handle_t channel,
                             const rmt_rx_done_event_data_t *event,
                             void *user_data)
{
    (void)channel;
    BaseType_t wake = pdFALSE;
    if (xQueueSendFromISR((QueueHandle_t)user_data, event, &wake) != pdTRUE) {
        /* Only the receive task mutates this ISR-safe counter outside the
           status mutex. A lost event is diagnostic-only and saturating. */
        if (s_queue_overruns != UINT32_MAX) ++s_queue_overruns;
    }
    return wake == pdTRUE;
}

static void set_error(const char *message)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        strlcpy(s_status.last_error, message ? message : "unknown", sizeof(s_status.last_error));
        xSemaphoreGive(s_mutex);
    }
}

static void append_pulse(rf433_frame_t *frame, uint8_t level, uint16_t duration)
{
    if (!duration || frame->pulse_count >= RF433_MAX_PULSES) return;
    if (frame->pulse_count && frame->pulses[frame->pulse_count - 1].level == level) {
        uint32_t combined = frame->pulses[frame->pulse_count - 1].duration_us + duration;
        frame->pulses[frame->pulse_count - 1].duration_us = combined > UINT16_MAX ? UINT16_MAX : combined;
    } else {
        frame->pulses[frame->pulse_count].level = level;
        frame->pulses[frame->pulse_count].duration_us = duration;
        ++frame->pulse_count;
    }
    frame->total_duration_us += duration;
}

static void convert_capture(rf433_frame_t *frame, const rmt_rx_done_event_data_t *event)
{
    memset(frame, 0, sizeof(*frame));
    for (size_t i = 0; i < event->num_symbols && frame->pulse_count < RF433_MAX_PULSES; ++i) {
        append_pulse(frame, event->received_symbols[i].level0,
                     event->received_symbols[i].duration0);
        append_pulse(frame, event->received_symbols[i].level1,
                     event->received_symbols[i].duration1);
    }
    rf433_decode_frame(frame);
}

static void process_frame(const rf433_frame_t *frame)
{
    int64_t now = esp_timer_get_time();
    bool log_frame = false;
    bool learning_completed = false;
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) return;
    if (s_status.frames_received != UINT32_MAX) ++s_status.frames_received;
    if (frame->pulse_count < RF433_MIN_VALID_PULSES) {
        if (s_status.noise_frames_dropped != UINT32_MAX) ++s_status.noise_frames_dropped;
        xSemaphoreGive(s_mutex);
        return;
    }
    s_status.last_frame = *frame;
    s_status.last_frame_uptime_ms = now / 1000;
    if (frame->protocol != RF433_PROTOCOL_RAW && s_status.frames_decoded != UINT32_MAX) {
        ++s_status.frames_decoded;
    }
    /* Raw RF noise can be frequent in the 433 MHz ISM band. Keep ordinary
       background captures in the RAM diagnostic counters, but only emit a
       serial line for a decoded frame or while the user is learning. */
    log_frame = frame->protocol != RF433_PROTOCOL_RAW || s_status.learning_active;

    if (s_status.learning_active) {
        if (now >= s_learning_deadline_us) {
            s_status.learning_active = false;
            strlcpy(s_status.last_error, "433 learning timed out without three matching frames",
                    sizeof(s_status.last_error));
        } else if (s_status.learning_repeats &&
                   s_status.candidate.protocol != RF433_PROTOCOL_RAW &&
                   frame->protocol == RF433_PROTOCOL_RAW) {
            /* Once a decoded candidate exists, ignore interleaved truncated
               captures instead of resetting an otherwise stable learn. */
        } else if (!s_status.learning_repeats ||
                   (s_status.candidate.protocol == RF433_PROTOCOL_RAW &&
                    frame->protocol != RF433_PROTOCOL_RAW) ||
                   !rf433_frames_similar(&s_status.candidate, frame)) {
            s_status.candidate = *frame;
            s_status.learning_repeats = 1;
            s_status.candidate_ready = false;
        } else if (s_status.learning_repeats < RF433_LEARN_REPEATS_REQUIRED) {
            ++s_status.learning_repeats;
            if (s_status.learning_repeats >= RF433_LEARN_REPEATS_REQUIRED) {
                s_status.candidate_ready = true;
                s_status.learning_active = false;
                s_status.last_error[0] = '\0';
                s_ignore_gestures_until_us = now + 1000000LL;
                learning_completed = true;
            }
        }
    } else if (now >= s_ignore_gestures_until_us) {
        int remote = match_remote_locked(frame);
        if (remote >= 0) {
            rf433_gesture_set_single_press(&s_gesture_state, (uint8_t)remote,
                                           s_profiles[remote].toggle_target != RF433_TOGGLE_DISABLED);
            rf433_gesture_accept_frame(&s_gesture_state, (uint8_t)remote,
                                       (uint32_t)(now / 1000));
        }
    }
    xSemaphoreGive(s_mutex);

    if (log_frame) {
        ESP_LOGI(TAG, "RX GPIO%d pulses=%u total=%luus protocol=%s bits=%u code=0x%llx",
                 APP_RF433_RX_GPIO, frame->pulse_count,
                 (unsigned long)frame->total_duration_us,
                 rf433_protocol_name(frame->protocol), frame->bit_count,
                 (unsigned long long)frame->decoded_value);
    }
    if (learning_completed) {
        ESP_LOGI(TAG, "Learning candidate ready for remote %u after %u matching frames",
                 (unsigned)(s_status.learning_remote_index + 1),
                 RF433_LEARN_REPEATS_REQUIRED);
    }
}

static void poll_gesture_events(void)
{
    for (unsigned pending = 0; pending < RF433_REMOTE_COUNT; ++pending) {
        rf433_gesture_event_t event;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        bool ready = rf433_gesture_poll(&s_gesture_state,
                                        (uint32_t)(esp_timer_get_time() / 1000), &event);
        xSemaphoreGive(s_mutex);
        if (!ready) break;
        execute_gesture(&event);
    }
}

static void receive_task(void *argument)
{
    (void)argument;
    const rmt_receive_config_t receive_config = {
        .signal_range_min_ns = APP_RF433_RX_MIN_PULSE_NS,
        .signal_range_max_ns = APP_RF433_RX_END_GAP_NS,
    };
    for (;;) {
        xQueueReset(s_rx_queue);
        esp_err_t err = rmt_receive(s_rx_channel, s_symbols,
                                    RF433_SYMBOL_CAPACITY * sizeof(*s_symbols),
                                    &receive_config);
        if (err != ESP_OK) {
            set_error(esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        rmt_rx_done_event_data_t event;
        bool received = false;
        while (!received) {
            received = xQueueReceive(s_rx_queue, &event, pdMS_TO_TICKS(25)) == pdTRUE;
            if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
                if (s_status.learning_active && esp_timer_get_time() >= s_learning_deadline_us) {
                    s_status.learning_active = false;
                    strlcpy(s_status.last_error, "433 learning timed out without three matching frames",
                            sizeof(s_status.last_error));
                }
                xSemaphoreGive(s_mutex);
            }
            poll_gesture_events();
        }
        if (received) {
            rf433_frame_t frame;
            convert_capture(&frame, &event);
            process_frame(&frame);
            poll_gesture_events();
        }
    }
}

esp_err_t rf433_manager_start(void)
{
    if (s_rx_channel) return ESP_ERR_INVALID_STATE;
    s_mutex = xSemaphoreCreateMutex();
    s_rx_queue = xQueueCreate(2, sizeof(rmt_rx_done_event_data_t));
    s_symbols = calloc(RF433_SYMBOL_CAPACITY, sizeof(*s_symbols));
    if (!s_mutex || !s_rx_queue || !s_symbols) {
        if (s_mutex) vSemaphoreDelete(s_mutex);
        if (s_rx_queue) vQueueDelete(s_rx_queue);
        free(s_symbols);
        s_mutex = NULL;
        s_rx_queue = NULL;
        s_symbols = NULL;
        return ESP_ERR_NO_MEM;
    }

    rmt_rx_channel_config_t config = {
        .gpio_num = APP_RF433_RX_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = APP_RF433_RESOLUTION_HZ,
        .mem_block_symbols = 48,
    };
    esp_err_t err = rmt_new_rx_channel(&config, &s_rx_channel);
    if (err != ESP_OK) goto fail;
    const rmt_rx_event_callbacks_t callbacks = {.on_recv_done = rx_done_callback};
    err = rmt_rx_register_event_callbacks(s_rx_channel, &callbacks, s_rx_queue);
    if (err != ESP_OK) goto fail;
    err = rmt_enable(s_rx_channel);
    if (err != ESP_OK) goto fail;
    err = gpio_set_pull_mode(APP_RF433_RX_GPIO, GPIO_FLOATING);
    if (err != ESP_OK) goto fail_enabled;

    memset(&s_status, 0, sizeof(s_status));
    memset(s_profiles, 0, sizeof(s_profiles));
    rf433_gesture_init(&s_gesture_state);
    s_status.initialized = true;
    s_status.listening = true;
    s_status.learning_repeats_required = RF433_LEARN_REPEATS_REQUIRED;
    s_status.learning_remote_index = -1;
    s_status.last_remote_index = -1;
    for (uint8_t index = 0; index < RF433_REMOTE_COUNT; ++index) {
        esp_err_t load_err = rf433_storage_load(index, &s_profiles[index]);
        if (load_err == ESP_OK) {
            ESP_LOGI(TAG, "Loaded remote %u '%s' code=0x%llx", index + 1,
                     s_profiles[index].name,
                     (unsigned long long)s_profiles[index].signature.decoded_value);
        } else if (load_err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "Remote %u configuration ignored: %s", index + 1,
                     esp_err_to_name(load_err));
        }
    }
    if (xTaskCreate(receive_task, "rf433_rx", RF433_TASK_STACK, NULL, 5, NULL) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail_enabled;
    }
    ESP_LOGI(TAG, "433MHz OOK receiver listening on GPIO%d at %luHz resolution",
             APP_RF433_RX_GPIO, (unsigned long)APP_RF433_RESOLUTION_HZ);
    return ESP_OK;

fail_enabled:
    rmt_disable(s_rx_channel);
fail:
    ESP_LOGE(TAG, "433MHz receiver initialization failed: %s", esp_err_to_name(err));
    if (s_rx_channel) rmt_del_channel(s_rx_channel);
    vSemaphoreDelete(s_mutex);
    vQueueDelete(s_rx_queue);
    free(s_symbols);
    s_rx_channel = NULL;
    s_mutex = NULL;
    s_rx_queue = NULL;
    s_symbols = NULL;
    memset(&s_status, 0, sizeof(s_status));
    s_status.learning_remote_index = -1;
    s_status.last_remote_index = -1;
    return err;
}

esp_err_t rf433_manager_begin_learning(uint8_t remote_index, uint32_t timeout_seconds)
{
    if (!s_status.initialized || !s_mutex) return ESP_ERR_INVALID_STATE;
    if (remote_index >= RF433_REMOTE_COUNT || timeout_seconds < 5 || timeout_seconds > 120) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    memset(&s_status.candidate, 0, sizeof(s_status.candidate));
    s_status.learning_active = true;
    s_status.candidate_ready = false;
    s_status.learning_repeats = 0;
    s_status.learning_remote_index = remote_index;
    s_status.last_error[0] = '\0';
    s_learning_deadline_us = esp_timer_get_time() + (int64_t)timeout_seconds * 1000000LL;
    s_ignore_gestures_until_us = s_learning_deadline_us;
    xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "433 learning armed for remote %u for %lu seconds; three matching frames required",
             remote_index + 1, (unsigned long)timeout_seconds);
    return ESP_OK;
}

esp_err_t rf433_manager_cancel_learning(void)
{
    if (!s_status.initialized || !s_mutex) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_status.learning_active = false;
    s_status.candidate_ready = false;
    s_status.learning_repeats = 0;
    s_status.learning_remote_index = -1;
    memset(&s_status.candidate, 0, sizeof(s_status.candidate));
    s_ignore_gestures_until_us = esp_timer_get_time() + 250000LL;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

static bool valid_profile_input(const char *name, rf433_action_t single_action,
                                rf433_action_t double_action, rf433_action_t long_action, int toggle_target)
{
    if (!name || !name[0] || strlen(name) >= RF433_REMOTE_NAME_LENGTH ||
        toggle_target < -1 || toggle_target > RF433_TOGGLE_ALL) return false;
    return valid_action(single_action) && valid_action(double_action) && valid_action(long_action);
}

static void assign_profile(rf433_remote_profile_t *profile, const char *name,
                           rf433_action_t single_action, rf433_action_t double_action,
                           rf433_action_t long_action, int toggle_target)
{
    profile->configured = true;
    if (toggle_target >= 0) profile->toggle_target = (uint8_t)toggle_target;
    strlcpy(profile->name, name, sizeof(profile->name));
    profile->actions[RF433_GESTURE_NONE] = RF433_ACTION_NONE;
    profile->actions[RF433_GESTURE_SINGLE] = single_action;
    profile->actions[RF433_GESTURE_DOUBLE] = double_action;
    profile->actions[RF433_GESTURE_LONG] = long_action;
}

esp_err_t rf433_manager_save_candidate(uint8_t remote_index, const char *name,
                                       rf433_action_t single_action,
                                       rf433_action_t double_action,
                                       rf433_action_t long_action, int toggle_target)
{
    if (!s_mutex || !s_status.initialized) return ESP_ERR_INVALID_STATE;
    if (remote_index >= RF433_REMOTE_COUNT ||
        !valid_profile_input(name, single_action, double_action, long_action, toggle_target)) {
        return ESP_ERR_INVALID_ARG;
    }
    rf433_remote_profile_t profile = {0};
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_status.candidate_ready || s_status.learning_remote_index != remote_index) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    profile.signature = s_status.candidate;
    xSemaphoreGive(s_mutex);
    assign_profile(&profile, name, single_action, double_action, long_action, toggle_target);
    esp_err_t err = rf433_storage_save(remote_index, &profile);
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_profiles[remote_index] = profile;
    rf433_gesture_set_single_press(&s_gesture_state, remote_index,
                                   profile.toggle_target != RF433_TOGGLE_DISABLED);
    s_status.candidate_ready = false;
    s_status.learning_remote_index = -1;
    s_status.learning_repeats = 0;
    memset(&s_status.candidate, 0, sizeof(s_status.candidate));
    s_status.last_error[0] = '\0';
    xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "Saved remote %u '%s' code=0x%llx", remote_index + 1, name,
             (unsigned long long)profile.signature.decoded_value);
    return ESP_OK;
}

esp_err_t rf433_manager_update_profile(uint8_t remote_index, const char *name,
                                       rf433_action_t single_action,
                                       rf433_action_t double_action,
                                       rf433_action_t long_action, int toggle_target)
{
    if (!s_mutex || !s_status.initialized) return ESP_ERR_INVALID_STATE;
    if (remote_index >= RF433_REMOTE_COUNT ||
        !valid_profile_input(name, single_action, double_action, long_action, toggle_target)) {
        return ESP_ERR_INVALID_ARG;
    }
    rf433_remote_profile_t profile;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    profile = s_profiles[remote_index];
    xSemaphoreGive(s_mutex);
    if (!profile.configured) return ESP_ERR_NOT_FOUND;
    assign_profile(&profile, name, single_action, double_action, long_action, toggle_target);
    esp_err_t err = rf433_storage_save(remote_index, &profile);
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_profiles[remote_index] = profile;
    rf433_gesture_set_single_press(&s_gesture_state, remote_index,
                                   profile.toggle_target != RF433_TOGGLE_DISABLED);
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t rf433_manager_delete_profile(uint8_t remote_index)
{
    if (!s_mutex || !s_status.initialized) return ESP_ERR_INVALID_STATE;
    if (remote_index >= RF433_REMOTE_COUNT) return ESP_ERR_INVALID_ARG;
    esp_err_t err = rf433_storage_delete(remote_index);
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    memset(&s_profiles[remote_index], 0, sizeof(s_profiles[remote_index]));
    memset(&s_gesture_state.remotes[remote_index], 0,
           sizeof(s_gesture_state.remotes[remote_index]));
    if (s_status.learning_remote_index == remote_index) {
        s_status.learning_active = false;
        s_status.candidate_ready = false;
        s_status.learning_repeats = 0;
        s_status.learning_remote_index = -1;
        memset(&s_status.candidate, 0, sizeof(s_status.candidate));
    }
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t rf433_manager_get_profile(uint8_t remote_index, rf433_remote_profile_t *profile)
{
    if (!profile || remote_index >= RF433_REMOTE_COUNT) return ESP_ERR_INVALID_ARG;
    if (!s_mutex || !s_status.initialized) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *profile = s_profiles[remote_index];
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

void rf433_manager_get_status(rf433_status_t *status)
{
    if (!status) return;
    memset(status, 0, sizeof(*status));
    if (!s_mutex) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *status = s_status;
    status->queue_overruns = s_queue_overruns;
    if (s_status.learning_active) {
        int64_t remaining = s_learning_deadline_us - esp_timer_get_time();
        status->learning_remaining_seconds = remaining > 0 ?
                                             (uint32_t)((remaining + 999999) / 1000000) : 0;
    }
    xSemaphoreGive(s_mutex);
}
