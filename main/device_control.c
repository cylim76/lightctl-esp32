#include "device_control.h"

#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "stage_config.h"
#include "zigbee_manager.h"
#if LIGHTGW_HAS_IR
#include "ir_control_policy.h"
#include "ir_manager.h"
#endif

#define CONTROL_QUEUE_DEPTH 12
#define CONTROL_MAX_REFS DEVICE_COMMAND_MAX_ENDPOINTS

typedef struct {
    uint32_t id;
    schedule_target_t target;
    uint16_t short_addr;
    int8_t channel;
    bool requested_on;
    uint8_t repeats;
    uint8_t ir_slot_mask;
    bool manual;
    bool toggle;
    int64_t created_ms;
} control_request_t;

typedef struct {
    uint16_t short_addr;
    uint8_t channel;
} light_ref_t;

typedef struct {
    uint32_t id;
    bool active;
    bool is_ir;
    bool manual;
    bool sent_reported;
    bool requested_on;
    int64_t sent_us;
    int64_t deadline_us;
    uint32_t ir_task_id;
    uint8_t ref_count;
    light_ref_t refs[CONTROL_MAX_REFS];
    zb_manual_ticket_t tickets[CONTROL_MAX_REFS];
    device_command_endpoint_t endpoints[CONTROL_MAX_REFS];
} active_command_t;

static const char *TAG = "device_control";
static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static device_command_result_t s_results[APP_CONTROL_COMMAND_CAPACITY];
static device_state_store_t s_store;
static active_command_t s_active[APP_CONTROL_COMMAND_CAPACITY];

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void state_update(uint32_t id, device_command_status_t status, device_actual_state_t actual,
                         bool terminal, const char *detail)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    device_state_update(&s_store, id, status, actual, terminal, detail, now_ms());
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "command=%lu status=%s terminal=%u detail=%s", (unsigned long)id,
             device_command_status_name(status), terminal, detail ? detail : "");
}

static void fail_request(uint32_t id, const char *detail)
{
    state_update(id, DEVICE_COMMAND_FAILED, DEVICE_ACTUAL_UNKNOWN, true, detail);
    active_command_t *active = &s_active[id % APP_CONTROL_COMMAND_CAPACITY];
    if (active->id == id) active->active = false;
}

static uint8_t target_light_mask(schedule_target_t target)
{
    if (target <= SCHEDULE_TARGET_LIGHT_RIGHT) return 1U << target;
    return target == SCHEDULE_TARGET_LIGHT_ALL ? 0x07 : 0;
}

static void refresh_manual(active_command_t *active)
{
    unsigned confirmed = 0, superseded = 0, unconfirmed = 0, failed = 0;
    bool sent = active->sent_reported;
    bool changed = false;
    device_actual_state_t actual = DEVICE_ACTUAL_UNKNOWN;
    for (unsigned i = 0; i < active->ref_count; ++i) {
        device_command_endpoint_t *endpoint = &active->endpoints[i];
        if (endpoint->status == DEVICE_COMMAND_PENDING || endpoint->status == DEVICE_COMMAND_SENT) {
            bool desired = false, was_sent = false;
            zb_manual_status_t status = zigbee_manager_manual_status(&active->tickets[i],
                                                                    &desired, &was_sent);
            device_command_status_t previous = endpoint->status;
            sent |= was_sent;
            switch (status) {
            case ZB_MANUAL_CONFIRMED:
                endpoint->status = DEVICE_COMMAND_CONFIRMED;
                endpoint->actual_state = desired ? DEVICE_ACTUAL_ON : DEVICE_ACTUAL_OFF;
                break;
            case ZB_MANUAL_SUPERSEDED: endpoint->status = DEVICE_COMMAND_SUPERSEDED; break;
            case ZB_MANUAL_UNCONFIRMED: endpoint->status = DEVICE_COMMAND_UNCONFIRMED; break;
            case ZB_MANUAL_SENT: endpoint->status = DEVICE_COMMAND_SENT; break;
            case ZB_MANUAL_QUEUED: break;
            }
            changed |= previous != endpoint->status;
        }
        switch (endpoint->status) {
        case DEVICE_COMMAND_CONFIRMED:
            if (!confirmed) actual = endpoint->actual_state;
            else if (actual != endpoint->actual_state) actual = DEVICE_ACTUAL_UNKNOWN;
            ++confirmed;
            break;
        case DEVICE_COMMAND_SUPERSEDED: ++superseded; break;
        case DEVICE_COMMAND_UNCONFIRMED: ++unconfirmed; break;
        case DEVICE_COMMAND_FAILED: ++failed; break;
        default: break;
        }
    }

    bool terminal = confirmed + superseded + unconfirmed + failed == active->ref_count;
    if (!terminal && !changed && sent == active->sent_reported) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    device_state_set_endpoints(&s_store, active->id, active->endpoints, active->ref_count);
    if (sent && !active->sent_reported) {
        active->sent_reported = true;
        device_state_update(&s_store, active->id, DEVICE_COMMAND_SENT, DEVICE_ACTUAL_UNKNOWN,
                            false, "Sent; waiting for matching Zigbee readback", now_ms());
    }
    if (terminal) {
        device_command_status_t status = DEVICE_COMMAND_PARTIAL;
        if (confirmed == active->ref_count) status = DEVICE_COMMAND_CONFIRMED;
        else if (superseded == active->ref_count) status = DEVICE_COMMAND_SUPERSEDED;
        else if (unconfirmed == active->ref_count) status = DEVICE_COMMAND_UNCONFIRMED;
        else if (failed == active->ref_count) status = DEVICE_COMMAND_FAILED;
        char detail[96];
        snprintf(detail, sizeof(detail), "Confirmed %u, superseded %u, unconfirmed %u, failed %u",
                 confirmed, superseded, unconfirmed, failed);
        device_state_update(&s_store, active->id, status,
                            status == DEVICE_COMMAND_CONFIRMED ? actual : DEVICE_ACTUAL_UNKNOWN,
                            true, detail, now_ms());
        active->active = false;
    }
    xSemaphoreGive(s_lock);
}

static void dispatch_manual(const control_request_t *request, active_command_t *active,
                            const zb_device_snapshot_t *devices, size_t count, uint8_t mask)
{
    active->manual = true;
    for (size_t i = 0; i < count; ++i) {
        if (!devices[i].supported || !devices[i].mapping_confirmed ||
            (request->short_addr != UINT16_MAX && devices[i].short_addr != request->short_addr)) continue;
        for (unsigned ch = 0; ch < 3; ++ch) {
            if (!(mask & (1U << ch)) || !devices[i].endpoints[ch]) continue;
            unsigned n = active->ref_count++;
            esp_err_t err = zigbee_manager_submit_manual(devices[i].short_addr, ch,
                request->toggle, request->requested_on, request->created_ms + ZB_MANUAL_TIMEOUT_MS,
                &active->tickets[n]);
            active->endpoints[n] = (device_command_endpoint_t){
                .short_addr = devices[i].short_addr,
                .channel = ch,
                .status = err == ESP_OK ? DEVICE_COMMAND_PENDING :
                          err == ESP_ERR_TIMEOUT ? DEVICE_COMMAND_UNCONFIRMED : DEVICE_COMMAND_FAILED,
                .actual_state = DEVICE_ACTUAL_UNKNOWN,
            };
        }
    }
    if (!active->ref_count) {
        fail_request(request->id, "no mapped Zigbee endpoint accepted the command");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    device_state_set_endpoints(&s_store, active->id, active->endpoints, active->ref_count);
    xSemaphoreGive(s_lock);
    refresh_manual(active);
}

static void dispatch_light(const control_request_t *request, active_command_t *active)
{
    uint8_t mask = request->channel >= 0 ? (1U << request->channel) : target_light_mask(request->target);
    zb_device_snapshot_t devices[APP_MAX_ZIGBEE_DEVICES];
    size_t count = zigbee_manager_snapshot(devices, APP_MAX_ZIGBEE_DEVICES);
    if (request->manual) {
        dispatch_manual(request, active, devices, count, mask);
        return;
    }
    /* Cache timestamps are millisecond based; compare on the same time boundary. */
    active->sent_us = now_ms() * 1000;
    active->deadline_us = esp_timer_get_time() + (int64_t)APP_CONTROL_CONFIRM_TIMEOUT_MS * 1000;
    for (size_t i = 0; i < count; ++i) {
        if (!devices[i].supported || !devices[i].mapping_confirmed ||
            (request->short_addr != UINT16_MAX && devices[i].short_addr != request->short_addr)) continue;
        for (unsigned channel = 0; channel < 3; ++channel) {
            if (!(mask & (1U << channel)) || active->ref_count >= CONTROL_MAX_REFS) continue;
            if (zigbee_manager_set_channel(devices[i].short_addr, channel, request->requested_on) == ESP_OK) {
                active->refs[active->ref_count++] = (light_ref_t){devices[i].short_addr, channel};
            }
        }
    }
    if (!active->ref_count) {
        fail_request(request->id, "no mapped Zigbee endpoint accepted the command");
        return;
    }
    state_update(request->id, DEVICE_COMMAND_SENT, DEVICE_ACTUAL_UNKNOWN, false,
                 "Zigbee command sent; awaiting fresh endpoint feedback");
}

static void dispatch_request(const control_request_t *request)
{
    active_command_t *active = &s_active[request->id % APP_CONTROL_COMMAND_CAPACITY];
    memset(active, 0, sizeof(*active));
    active->id = request->id;
    active->active = true;
    active->requested_on = request->requested_on;
    if (!request->ir_slot_mask && request->target <= SCHEDULE_TARGET_LIGHT_ALL) {
        dispatch_light(request, active);
        return;
    }
#if LIGHTGW_HAS_IR
    uint8_t mask = request->ir_slot_mask ? request->ir_slot_mask :
                                          ir_control_policy_off_mask(request->target);
    active->is_ir = true;
    active->deadline_us = esp_timer_get_time() + (int64_t)APP_IR_RESULT_TIMEOUT_MS * 1000;
    esp_err_t err = ir_manager_submit_send(mask, request->repeats, "device_control", &active->ir_task_id);
    if (err == ESP_OK) {
        state_update(request->id, DEVICE_COMMAND_PENDING, DEVICE_ACTUAL_UNKNOWN, false,
                     "IR queued; waiting for RMT completion");
    } else {
        char detail[96];
        snprintf(detail, sizeof(detail), "IR enqueue failed: %s", esp_err_to_name(err));
        fail_request(request->id, detail);
    }
#else
    fail_request(request->id, "IR target is not available in this Stage");
#endif
}

static void refresh_active(active_command_t *active)
{
    if (!active->active) return;
    if (active->manual) {
        refresh_manual(active);
        return;
    }
    int64_t now = esp_timer_get_time();
    if (active->is_ir) {
#if LIGHTGW_HAS_IR
        ir_task_result_t ir;
        esp_err_t err = ir_manager_get_task_result(active->ir_task_id, &ir);
        if (err == ESP_OK && ir.state == IR_TASK_SENT) {
            state_update(active->id, DEVICE_COMMAND_SENT, DEVICE_ACTUAL_UNKNOWN, true,
                         "RMT transmission completed; AC physical state remains UNKNOWN");
            active->active = false;
        } else if (err == ESP_OK && ir.state == IR_TASK_FAILED) {
            fail_request(active->id, ir.result);
        } else if (err == ESP_OK && ir.state == IR_TASK_TRANSMITTING) {
            state_update(active->id, DEVICE_COMMAND_PENDING, DEVICE_ACTUAL_UNKNOWN, false,
                         "RMT transmission in progress");
        } else if (now > active->deadline_us) {
            fail_request(active->id, "IR result timeout");
        }
#endif
        return;
    }
    bool all_confirmed = active->ref_count > 0;
    bool read_timeout = false;
    for (size_t i = 0; i < active->ref_count; ++i) {
        zb_channel_status_t channel = {0};
        if (zigbee_manager_get_channel_status(active->refs[i].short_addr, active->refs[i].channel, &channel) != ESP_OK ||
            !channel.valid || channel.updated_us < active->sent_us ||
            channel.state != (active->requested_on ? ZB_CHANNEL_ON : ZB_CHANNEL_OFF)) all_confirmed = false;
        if (channel.read_timed_out) read_timeout = true;
    }
    if (all_confirmed) {
        state_update(active->id, DEVICE_COMMAND_CONFIRMED,
                     active->requested_on ? DEVICE_ACTUAL_ON : DEVICE_ACTUAL_OFF, true,
                     "fresh feedback confirmed every targeted device endpoint");
        active->active = false;
    } else if (now > active->deadline_us) {
        fail_request(active->id, read_timeout ? "Zigbee readback timeout; stale cache rejected" :
                                               "fresh Zigbee confirmation not received before timeout");
    }
}

static void control_task(void *arg)
{
    (void)arg;
    for (;;) {
        control_request_t request;
        if (xQueueReceive(s_queue, &request, pdMS_TO_TICKS(50)) == pdTRUE) dispatch_request(&request);
        for (size_t i = 0; i < APP_CONTROL_COMMAND_CAPACITY; ++i) refresh_active(&s_active[i]);
    }
}

esp_err_t device_control_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    device_state_store_init(&s_store, s_results, APP_CONTROL_COMMAND_CAPACITY);
    memset(s_active, 0, sizeof(s_active));
    s_queue = xQueueCreate(CONTROL_QUEUE_DEPTH, sizeof(control_request_t));
    if (!s_queue) return ESP_ERR_NO_MEM;
    return xTaskCreate(control_task, "device_control", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t submit(control_request_t *request, const char *source, uint32_t *command_id)
{
    if (!request || !command_id || !s_queue || !s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    request->created_ms = now_ms();
    request->manual = request->toggle || (request->target <= SCHEDULE_TARGET_LIGHT_ALL && source &&
        (strncmp(source, "web", 3) == 0 || strcmp(source, "rf433_remote") == 0 ||
         strcmp(source, "local_api") == 0));
    request->id = device_state_create(&s_store, request->target, request->short_addr,
                                      request->channel, request->requested_on, source,
                                      request->created_ms);
    bool queued = request->id && xQueueSend(s_queue, request, 0) == pdTRUE;
    if (request->id && !queued) {
        device_state_update(&s_store, request->id, DEVICE_COMMAND_FAILED, DEVICE_ACTUAL_UNKNOWN,
                            true, "device control queue full", now_ms());
    }
    xSemaphoreGive(s_lock);
    if (!queued) return ESP_ERR_NO_MEM;
    *command_id = request->id;
    return ESP_OK;
}

esp_err_t device_control_submit_light(uint16_t short_addr, unsigned channel, bool on,
                                      const char *source, uint32_t *command_id)
{
    if (channel > 2) return ESP_ERR_INVALID_ARG;
    control_request_t request = {
        .target = (schedule_target_t)channel, .short_addr = short_addr,
        .channel = channel, .requested_on = on, .repeats = 1,
    };
    return submit(&request, source, command_id);
}

esp_err_t device_control_submit_target(schedule_target_t target, const char *source,
                                       uint32_t *command_id)
{
    return device_control_submit_target_repeated(target, 1, source, command_id);
}

esp_err_t device_control_submit_target_state(schedule_target_t target, bool on,
                                             const char *source, uint32_t *command_id)
{
    if (target >= APP_SCHEDULE_TARGET_COUNT) return ESP_ERR_INVALID_ARG;
    /* An IR air-conditioner target only has a learned, explicit OFF code. */
    if (on && target >= SCHEDULE_TARGET_AC_1) return ESP_ERR_NOT_SUPPORTED;
    control_request_t request = {
        .target = target, .short_addr = UINT16_MAX, .channel = -1,
        .requested_on = on, .repeats = 1,
    };
    return submit(&request, source, command_id);
}

esp_err_t device_control_submit_toggle(schedule_target_t target, const char *source,
                                       uint32_t *command_id)
{
    if ((unsigned)target > SCHEDULE_TARGET_LIGHT_ALL) return ESP_ERR_INVALID_ARG;
    control_request_t request = {
        .target = target, .short_addr = UINT16_MAX, .channel = -1, .toggle = true, .repeats = 1,
    };
    return submit(&request, source, command_id);
}

esp_err_t device_control_submit_target_repeated(schedule_target_t target, uint8_t repeats,
                                                const char *source, uint32_t *command_id)
{
    if (target >= APP_SCHEDULE_TARGET_COUNT || repeats < 1 || repeats > 2) return ESP_ERR_INVALID_ARG;
    control_request_t request = {
        .target = target, .short_addr = UINT16_MAX, .channel = -1, .requested_on = false,
        .repeats = repeats,
    };
    return submit(&request, source, command_id);
}

esp_err_t device_control_submit_ir_scene(uint8_t slot, const char *source, uint32_t *command_id)
{
#if LIGHTGW_HAS_IR
    if (!ir_control_policy_manual_scene_slot(slot)) return ESP_ERR_INVALID_ARG;
    control_request_t request = {
        .target = SCHEDULE_TARGET_AC_GROUP, .short_addr = UINT16_MAX, .channel = -1,
        .requested_on = true, .repeats = 1, .ir_slot_mask = 1U << slot,
    };
    return submit(&request, source, command_id);
#else
    (void)slot;
    (void)source;
    (void)command_id;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t device_control_get_result(uint32_t command_id, device_command_result_t *result)
{
    if (!result || !command_id || !s_lock) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool found = device_state_get(&s_store, command_id, result);
    xSemaphoreGive(s_lock);
    return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}
