#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "rf433_decoder.h"
#include "rf433_gesture.h"

#define RF433_REMOTE_NAME_LENGTH 25U

typedef enum {
    RF433_ACTION_NONE = 0,
    RF433_ACTION_LIGHT_ALL_ON,
    RF433_ACTION_LIGHT_ALL_OFF,
    RF433_ACTION_LIGHT_LEFT_ON,
    RF433_ACTION_LIGHT_LEFT_OFF,
    RF433_ACTION_LIGHT_CENTER_ON,
    RF433_ACTION_LIGHT_CENTER_OFF,
    RF433_ACTION_LIGHT_RIGHT_ON,
    RF433_ACTION_LIGHT_RIGHT_OFF,
    RF433_ACTION_AC_OFF,
    RF433_ACTION_AC_COOL,
    RF433_ACTION_AC_HEAT,
    RF433_ACTION_COUNT,
} rf433_action_t;

typedef enum {
    RF433_TOGGLE_DISABLED = 0,
    RF433_TOGGLE_LEFT,
    RF433_TOGGLE_CENTER,
    RF433_TOGGLE_RIGHT,
    RF433_TOGGLE_ALL,
} rf433_toggle_target_t;

typedef struct {
    bool configured;
    char name[RF433_REMOTE_NAME_LENGTH];
    uint8_t toggle_target;
    rf433_action_t actions[4]; /* Indexed by rf433_gesture_t. */
    rf433_frame_t signature;
} rf433_remote_profile_t;

typedef struct {
    bool initialized;
    bool listening;
    bool learning_active;
    bool candidate_ready;
    uint8_t learning_repeats;
    uint8_t learning_repeats_required;
    uint32_t learning_remaining_seconds;
    uint32_t frames_received;
    uint32_t frames_decoded;
    uint32_t noise_frames_dropped;
    uint32_t queue_overruns;
    int64_t last_frame_uptime_ms;
    int8_t learning_remote_index;
    int8_t last_remote_index;
    rf433_gesture_t last_gesture;
    rf433_action_t last_action;
    uint8_t last_toggle_target;
    int64_t last_action_uptime_ms;
    uint32_t last_command_id;
    char last_error[96];
    rf433_frame_t last_frame;
    rf433_frame_t candidate;
} rf433_status_t;

esp_err_t rf433_manager_start(void);
esp_err_t rf433_manager_begin_learning(uint8_t remote_index, uint32_t timeout_seconds);
esp_err_t rf433_manager_cancel_learning(void);
esp_err_t rf433_manager_save_candidate(uint8_t remote_index, const char *name,
                                       rf433_action_t single_action,
                                       rf433_action_t double_action,
                                       rf433_action_t long_action, int toggle_target);
esp_err_t rf433_manager_update_profile(uint8_t remote_index, const char *name,
                                       rf433_action_t single_action,
                                       rf433_action_t double_action,
                                       rf433_action_t long_action, int toggle_target);
esp_err_t rf433_manager_delete_profile(uint8_t remote_index);
esp_err_t rf433_manager_get_profile(uint8_t remote_index, rf433_remote_profile_t *profile);
void rf433_manager_get_status(rf433_status_t *status);
const char *rf433_action_name(rf433_action_t action);
