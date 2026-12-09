#include "rf433_gesture.h"

#include <string.h>

static bool elapsed(uint32_t now, uint32_t then, uint32_t interval)
{
    return (uint32_t)(now - then) >= interval;
}

static bool deadline_reached(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

void rf433_gesture_init(rf433_gesture_state_t *state)
{
    if (state) memset(state, 0, sizeof(*state));
}

void rf433_gesture_set_single_press(rf433_gesture_state_t *state, uint8_t remote_index,
                                   bool enabled)
{
    if (!state || remote_index >= RF433_REMOTE_COUNT) return;
    rf433_gesture_remote_state_t *remote = &state->remotes[remote_index];
    if (remote->single_press != enabled) {
        memset(remote, 0, sizeof(*remote));
        remote->single_press = enabled;
    }
}

bool rf433_gesture_accept_frame(rf433_gesture_state_t *state, uint8_t remote_index,
                                uint32_t now_ms)
{
    if (!state || remote_index >= RF433_REMOTE_COUNT) return false;
    rf433_gesture_remote_state_t *remote = &state->remotes[remote_index];
    if (!remote->burst_active) {
        remote->burst_active = true;
        remote->burst_started_ms = now_ms;
        remote->repeat_frames = 1;
    } else if (remote->repeat_frames != UINT16_MAX) {
        ++remote->repeat_frames;
    }
    remote->last_frame_ms = now_ms;
    return true;
}

bool rf433_gesture_poll(rf433_gesture_state_t *state, uint32_t now_ms,
                        rf433_gesture_event_t *event)
{
    if (!state || !event) return false;
    memset(event, 0, sizeof(*event));
    for (uint8_t index = 0; index < RF433_REMOTE_COUNT; ++index) {
        rf433_gesture_remote_state_t *remote = &state->remotes[index];
        if (remote->burst_active &&
            elapsed(now_ms, remote->last_frame_ms, RF433_RELEASE_GAP_MS)) {
            uint32_t held_ms = remote->last_frame_ms - remote->burst_started_ms;
            uint16_t repeats = remote->repeat_frames;
            remote->burst_active = false;
            remote->repeat_frames = 0;
            if (held_ms >= RF433_LONG_PRESS_MS) {
                remote->pending_single = false;
                *event = (rf433_gesture_event_t){
                    .remote_index = index, .gesture = RF433_GESTURE_LONG,
                    .repeat_frames = repeats, .held_ms = held_ms,
                };
                return true;
            }
            if (remote->single_press) {
                *event = (rf433_gesture_event_t){
                    .remote_index = index, .gesture = RF433_GESTURE_SINGLE,
                    .repeat_frames = repeats, .held_ms = held_ms,
                };
                return true;
            }
            if (remote->pending_single) {
                remote->pending_single = false;
                *event = (rf433_gesture_event_t){
                    .remote_index = index, .gesture = RF433_GESTURE_DOUBLE,
                    .repeat_frames = repeats, .held_ms = held_ms,
                };
                return true;
            }
            remote->pending_single = true;
            remote->single_deadline_ms = now_ms + RF433_DOUBLE_CLICK_MS;
        }
        /* Do not emit the first click while the second burst is in progress. */
        if (remote->pending_single && !remote->burst_active &&
            deadline_reached(now_ms, remote->single_deadline_ms)) {
            remote->pending_single = false;
            *event = (rf433_gesture_event_t){
                .remote_index = index, .gesture = RF433_GESTURE_SINGLE,
            };
            return true;
        }
    }
    return false;
}

const char *rf433_gesture_name(rf433_gesture_t gesture)
{
    switch (gesture) {
    case RF433_GESTURE_SINGLE: return "SINGLE";
    case RF433_GESTURE_DOUBLE: return "DOUBLE";
    case RF433_GESTURE_LONG: return "LONG";
    default: return "NONE";
    }
}
