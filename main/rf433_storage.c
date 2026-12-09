#include "rf433_storage.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "nvs.h"
#include "storage_manager.h"

#define RF433_STORAGE_VERSION 2U
#define RF433_STORAGE_NAMESPACE "rf433_cfg"

typedef struct {
    uint16_t version;
    uint16_t size;
    rf433_remote_profile_t profile;
} rf433_profile_record_t;

/* Version 2 uses a byte of the padding before actions in version 1.
   Ignore the old padding on read, preserving the original signal and bindings. */
typedef struct {
    bool configured;
    char name[RF433_REMOTE_NAME_LENGTH];
    rf433_action_t actions[4];
    rf433_frame_t signature;
} rf433_profile_v1_t;

_Static_assert(sizeof(rf433_profile_v1_t) == sizeof(rf433_remote_profile_t),
               "RF433 profile record size must match version 1");
_Static_assert(offsetof(rf433_profile_v1_t, actions) == offsetof(rf433_remote_profile_t, actions) &&
               offsetof(rf433_profile_v1_t, signature) == offsetof(rf433_remote_profile_t, signature),
               "RF433 v1 binding and signal offsets must remain stable");

static void key_for(uint8_t index, char key[12])
{
    snprintf(key, 12, "remote_%u", index);
}

static bool valid_action(rf433_action_t action)
{
    return action >= RF433_ACTION_NONE && action <= RF433_ACTION_LIGHT_RIGHT_OFF;
}

static bool valid_profile(const rf433_remote_profile_t *profile)
{
    if (!profile || !profile->configured || profile->toggle_target > RF433_TOGGLE_ALL ||
        !memchr(profile->name, '\0', sizeof(profile->name)) || !profile->name[0] ||
        profile->signature.pulse_count < 16 ||
        profile->signature.pulse_count > RF433_MAX_PULSES) return false;
    for (unsigned gesture = RF433_GESTURE_SINGLE; gesture <= RF433_GESTURE_LONG; ++gesture) {
        if (!valid_action(profile->actions[gesture])) return false;
    }
    return true;
}

static esp_err_t open_rf433(nvs_open_mode_t mode, nvs_handle_t *nvs)
{
    esp_err_t err = storage_manager_init_optional_partition(APP_IR_STORAGE_PARTITION);
    if (err != ESP_OK) return err;
    return nvs_open_from_partition(APP_IR_STORAGE_PARTITION, RF433_STORAGE_NAMESPACE, mode, nvs);
}

esp_err_t rf433_storage_load(uint8_t index, rf433_remote_profile_t *profile)
{
    if (!profile || index >= RF433_REMOTE_COUNT) return ESP_ERR_INVALID_ARG;
    memset(profile, 0, sizeof(*profile));
    nvs_handle_t nvs;
    esp_err_t err = open_rf433(NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    char key[12];
    key_for(index, key);
    rf433_profile_record_t record = {0};
    size_t size = sizeof(record);
    err = nvs_get_blob(nvs, key, &record, &size);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    if (record.version == 1U) record.profile.toggle_target = RF433_TOGGLE_DISABLED;
    if (size != sizeof(record) || (record.version != 1U && record.version != RF433_STORAGE_VERSION) ||
        record.size != sizeof(record.profile) || !valid_profile(&record.profile)) {
        storage_manager_record_corruption(APP_IR_STORAGE_PARTITION, key);
        return ESP_ERR_INVALID_VERSION;
    }
    *profile = record.profile;
    return ESP_OK;
}

esp_err_t rf433_storage_save(uint8_t index, const rf433_remote_profile_t *profile)
{
    if (index >= RF433_REMOTE_COUNT || !valid_profile(profile)) return ESP_ERR_INVALID_ARG;
    rf433_remote_profile_t existing;
    if (rf433_storage_load(index, &existing) == ESP_OK &&
        memcmp(&existing, profile, sizeof(existing)) == 0) {
        storage_manager_record_write(APP_IR_STORAGE_PARTITION, "rf433_profile", ESP_OK, false);
        return ESP_OK;
    }
    nvs_handle_t nvs;
    esp_err_t err = open_rf433(NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        storage_manager_record_write(APP_IR_STORAGE_PARTITION, "rf433_profile_open", err, true);
        return err;
    }
    char key[12];
    key_for(index, key);
    rf433_profile_record_t record = {
        .version = RF433_STORAGE_VERSION,
        .size = sizeof(record.profile),
        .profile = *profile,
    };
    err = nvs_set_blob(nvs, key, &record, sizeof(record));
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    storage_manager_record_write(APP_IR_STORAGE_PARTITION, "rf433_profile", err, true);
    return err;
}

esp_err_t rf433_storage_delete(uint8_t index)
{
    if (index >= RF433_REMOTE_COUNT) return ESP_ERR_INVALID_ARG;
    nvs_handle_t nvs;
    esp_err_t err = open_rf433(NVS_READWRITE, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    char key[12];
    key_for(index, key);
    err = nvs_erase_key(nvs, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    storage_manager_record_write(APP_IR_STORAGE_PARTITION, "rf433_profile_delete", err, true);
    return err;
}
