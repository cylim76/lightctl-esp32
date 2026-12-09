#pragma once

#include <stdbool.h>
#include <stdint.h>

#define ZB_MANUAL_TIMEOUT_MS 6000

typedef enum {
    ZB_MANUAL_QUEUED,
    ZB_MANUAL_SENT,
    ZB_MANUAL_CONFIRMED,
    ZB_MANUAL_SUPERSEDED,
    ZB_MANUAL_UNCONFIRMED,
} zb_manual_status_t;

typedef enum {
    ZB_MANUAL_WAIT,
    ZB_MANUAL_SEND,
    ZB_MANUAL_READ,
} zb_manual_operation_t;

typedef struct {
    uint32_t generation;
    int64_t deadline_ms;
    int64_t due_ms;
    int64_t sent_ms;
    zb_manual_status_t status;
    zb_manual_operation_t next;
    bool target_known;
    bool target_on;
    bool invert_on_read;
    bool awaiting_read;
    uint8_t read_tsn;
    uint8_t transmissions;
} zb_manual_control_t;

void zb_manual_begin(zb_manual_control_t *control, uint32_t generation, int64_t now_ms,
                     int64_t deadline_ms, bool toggle, bool on, bool state_known, bool state_on);
bool zb_manual_pending(const zb_manual_control_t *control, int64_t now_ms);
zb_manual_operation_t zb_manual_due(zb_manual_control_t *control, int64_t now_ms);
void zb_manual_sent(zb_manual_control_t *control, int64_t now_ms);
void zb_manual_read_sent(zb_manual_control_t *control, uint8_t tsn, int64_t now_ms);
void zb_manual_feedback(zb_manual_control_t *control, uint8_t tsn, bool on, int64_t now_ms);
