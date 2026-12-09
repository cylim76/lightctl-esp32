#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RF433_REMOTE_COUNT 6U
#define RF433_RELEASE_GAP_MS 180U
#define RF433_DOUBLE_CLICK_MS 450U
#define RF433_LONG_PRESS_MS 900U

typedef enum {
    RF433_GESTURE_NONE = 0,
    RF433_GESTURE_SINGLE,
    RF433_GESTURE_DOUBLE,
    RF433_GESTURE_LONG,
} rf433_gesture_t;

typedef struct {
    bool single_press;
    bool burst_active;
    bool pending_single;
    uint32_t burst_started_ms;
    uint32_t last_frame_ms;
    uint32_t single_deadline_ms;
    uint16_t repeat_frames;
} rf433_gesture_remote_state_t;

typedef struct {
    rf433_gesture_remote_state_t remotes[RF433_REMOTE_COUNT];
} rf433_gesture_state_t;

typedef struct {
    uint8_t remote_index;
    rf433_gesture_t gesture;
    uint16_t repeat_frames;
    uint32_t held_ms;
} rf433_gesture_event_t;

void rf433_gesture_init(rf433_gesture_state_t *state);
void rf433_gesture_set_single_press(rf433_gesture_state_t *state, uint8_t remote_index,
                                   bool enabled);
bool rf433_gesture_accept_frame(rf433_gesture_state_t *state, uint8_t remote_index,
                                uint32_t now_ms);
bool rf433_gesture_poll(rf433_gesture_state_t *state, uint32_t now_ms,
                        rf433_gesture_event_t *event);
const char *rf433_gesture_name(rf433_gesture_t gesture);
