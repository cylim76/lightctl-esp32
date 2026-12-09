#include "zigbee_manual_control.h"

#define MANUAL_MAX_TRANSMISSIONS 3
#define MANUAL_READ_DELAY_MS 450
#define MANUAL_RETRY_INTERVAL_MS 1500

bool zb_manual_pending(const zb_manual_control_t *control, int64_t now_ms)
{
    return control->generation && now_ms < control->deadline_ms &&
           (control->status == ZB_MANUAL_QUEUED || control->status == ZB_MANUAL_SENT);
}

void zb_manual_begin(zb_manual_control_t *control, uint32_t generation, int64_t now_ms,
                     int64_t deadline_ms, bool toggle, bool on, bool state_known, bool state_on)
{
    bool previous_pending = zb_manual_pending(control, now_ms);
    bool invert_on_read = true;
    if (toggle && previous_pending) {
        state_known = control->target_known;
        state_on = control->target_on;
        invert_on_read = !control->invert_on_read;
    }
    *control = (zb_manual_control_t){
        .generation = generation,
        .deadline_ms = deadline_ms,
        .due_ms = now_ms,
        .status = ZB_MANUAL_QUEUED,
        .next = !toggle || state_known ? ZB_MANUAL_SEND : ZB_MANUAL_READ,
        .target_known = !toggle || state_known,
        .target_on = toggle ? !state_on : on,
        .invert_on_read = invert_on_read,
    };
}

zb_manual_operation_t zb_manual_due(zb_manual_control_t *control, int64_t now_ms)
{
    if (!zb_manual_pending(control, now_ms)) {
        if (control->generation && (control->status == ZB_MANUAL_QUEUED ||
                                    control->status == ZB_MANUAL_SENT)) {
            control->status = ZB_MANUAL_UNCONFIRMED;
            control->awaiting_read = false;
        }
        return ZB_MANUAL_WAIT;
    }
    return now_ms >= control->due_ms ? control->next : ZB_MANUAL_WAIT;
}

void zb_manual_sent(zb_manual_control_t *control, int64_t now_ms)
{
    control->status = ZB_MANUAL_SENT;
    control->sent_ms = now_ms;
    ++control->transmissions;
    control->awaiting_read = false;
    control->next = ZB_MANUAL_READ;
    control->due_ms = now_ms + MANUAL_READ_DELAY_MS;
}

void zb_manual_read_sent(zb_manual_control_t *control, uint8_t tsn, int64_t now_ms)
{
    control->read_tsn = tsn;
    control->awaiting_read = true;
    if (!control->target_known) {
        control->next = ZB_MANUAL_READ;
        control->due_ms = now_ms + MANUAL_RETRY_INTERVAL_MS;
    } else if (control->transmissions < MANUAL_MAX_TRANSMISSIONS) {
        control->next = ZB_MANUAL_SEND;
        control->due_ms = control->sent_ms + MANUAL_RETRY_INTERVAL_MS;
    } else {
        control->next = ZB_MANUAL_WAIT;
    }
}

void zb_manual_feedback(zb_manual_control_t *control, uint8_t tsn, bool on, int64_t now_ms)
{
    if (!zb_manual_pending(control, now_ms) || !control->awaiting_read ||
        control->read_tsn != tsn) return;
    control->awaiting_read = false;
    if (!control->target_known) {
        control->target_known = true;
        control->target_on = control->invert_on_read ? !on : on;
        control->next = ZB_MANUAL_SEND;
        control->due_ms = now_ms;
    } else if (on == control->target_on) {
        control->status = ZB_MANUAL_CONFIRMED;
        control->next = ZB_MANUAL_WAIT;
    }
}
