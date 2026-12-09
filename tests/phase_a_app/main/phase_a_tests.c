#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_config.h"
#include "auth_password.h"
#include "device_state.h"
#include "ir_control_policy.h"
#include "ir_learning_policy.h"
#include "ir_types.h"
#include "local_api_token.h"
#include "rf433_decoder.h"
#include "rf433_gesture.h"
#include "backup_integrity.h"
#include "bh1750_protocol.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "rainmaker_control_policy.h"
#include "scheduler_persistence.h"
#include "sht31_protocol.h"
#include "zigbee_state_cache.h"
#include "zigbee_recovery.h"
#include "zigbee_control_retry.h"
#include "zigbee_manual_control.h"

static const uint8_t IEEE_A[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static const uint8_t IEEE_B[8] = {8, 7, 6, 5, 4, 3, 2, 1};
static unsigned s_passed;
/* The production cache is deliberately large; keep it in BSS, not app_main's stack. */
static zb_state_cache_t cache;

typedef struct {
    scheduler_execution_record_t records[APP_MAX_SCHEDULES];
    bool present[APP_MAX_SCHEDULES];
    esp_err_t next_write_error;
    unsigned reads;
    unsigned writes;
} mock_scheduler_nvs_t;

static mock_scheduler_nvs_t mock_nvs;
/* The production store has 56 cached records; keep test instances in BSS so
   fault tests cannot corrupt the relatively small ESP-IDF main-task stack. */
static scheduler_store_t store_a;
static scheduler_store_t store_b;

static esp_err_t mock_scheduler_read(void *ctx, unsigned index, void *data, size_t *size)
{
    mock_scheduler_nvs_t *mock = ctx;
    mock->reads++;
    if (index >= APP_MAX_SCHEDULES || !mock->present[index]) return ESP_ERR_NVS_NOT_FOUND;
    if (!size || *size < sizeof(mock->records[index])) return ESP_ERR_NVS_INVALID_LENGTH;
    memcpy(data, &mock->records[index], sizeof(mock->records[index]));
    *size = sizeof(mock->records[index]);
    return ESP_OK;
}

static esp_err_t mock_scheduler_write(void *ctx, unsigned index, const void *data, size_t size)
{
    mock_scheduler_nvs_t *mock = ctx;
    mock->writes++;
    if (mock->next_write_error != ESP_OK) {
        esp_err_t err = mock->next_write_error;
        mock->next_write_error = ESP_OK;
        return err;
    }
    if (index >= APP_MAX_SCHEDULES || size != sizeof(mock->records[index])) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(&mock->records[index], data, size);
    mock->present[index] = true;
    return ESP_OK;
}

static scheduler_store_backend_t mock_backend(void)
{
    scheduler_store_backend_t backend = {
        .ctx = &mock_nvs,
        .read = mock_scheduler_read,
        .write = mock_scheduler_write,
    };
    return backend;
}

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("PHASE_A_C_TEST FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        abort(); \
    } \
} while (0)

#define RUN(test) do { \
    printf("PHASE_A_C_TEST RUN %s\n", #test); \
    test(); \
    s_passed++; \
    printf("PHASE_A_C_TEST PASS %s\n", #test); \
} while (0)

static void test_multi_device_isolation(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    zb_state_cache_device_announced(&cache, IEEE_B, 0x2222, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 1));
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_B, 0x2222, 1));
    CHECK(zb_state_cache_update(&cache, 0x1111, 1, ZB_CACHE_OFF, 10));
    CHECK(zb_state_cache_update(&cache, 0x2222, 1, ZB_CACHE_ON, 20));
    zb_state_cache_entry_t a, b;
    CHECK(zb_state_cache_get(&cache, 0x1111, 1, 30, &a));
    CHECK(zb_state_cache_get(&cache, 0x2222, 1, 30, &b));
    CHECK(a.value == ZB_CACHE_OFF && b.value == ZB_CACHE_ON);
}

static void test_pbkdf2_sha256_vectors(void)
{
    static const uint8_t expected_one[32] = {
        0x12,0x0f,0xb6,0xcf,0xfc,0xf8,0xb3,0x2c,0x43,0xe7,0x22,0x52,0x56,0xc4,0xf8,0x37,
        0xa8,0x65,0x48,0xc9,0x2c,0xcc,0x35,0x48,0x08,0x05,0x98,0x7c,0xb7,0x0b,0xe1,0x7b,
    };
    static const uint8_t expected_two[32] = {
        0xae,0x4d,0x0c,0x95,0xaf,0x6b,0x46,0xd3,0x2d,0x0a,0xdf,0xf9,0x28,0xf0,0x6d,0xd0,
        0x2a,0x30,0x3f,0x8e,0xf3,0xc2,0x51,0xdf,0xd6,0xe2,0xd8,0x5a,0x95,0x47,0x4c,0x43,
    };
    uint8_t output[32];
    CHECK(auth_password_pbkdf2_sha256("password", (const uint8_t *)"salt", 4, 1, 0, output) == ESP_OK);
    CHECK(memcmp(output, expected_one, sizeof(output)) == 0);
    CHECK(auth_password_pbkdf2_sha256("password", (const uint8_t *)"salt", 4, 2, 0, output) == ESP_OK);
    CHECK(memcmp(output, expected_two, sizeof(output)) == 0);
}

static void test_expired_off_is_invalid(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 2));
    CHECK(zb_state_cache_update(&cache, 0x1111, 2, ZB_CACHE_OFF, 10));
    zb_state_cache_entry_t state;
    CHECK(zb_state_cache_get(&cache, 0x1111, 2, 1011, &state));
    CHECK(!state.valid && state.value == ZB_CACHE_UNKNOWN);
}

static void test_read_timeout_rejects_old_off(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 3));
    CHECK(zb_state_cache_update(&cache, 0x1111, 3, ZB_CACHE_OFF, 10));
    CHECK(zb_state_cache_begin_read(&cache, 0x1111, 3, 20));
    zb_state_cache_entry_t state;
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 20, &state));
    CHECK(!state.valid && state.read_pending);
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 121, &state));
    CHECK(!state.valid && !state.read_pending && state.read_timed_out);
}

static void test_read_timeout_preserves_diagnostic_last_known_only(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 3));
    CHECK(zb_state_cache_update(&cache, 0x1111, 3, ZB_CACHE_OFF, 10));
    CHECK(zb_state_cache_begin_read(&cache, 0x1111, 3, 20));
    zb_state_cache_entry_t state;
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 121, &state));
    CHECK(!state.valid && state.value == ZB_CACHE_UNKNOWN);
    CHECK(state.last_known_valid && state.last_known_value == ZB_CACHE_OFF);
    CHECK(state.last_known_updated_ms == 10 && state.consecutive_failures == 1);
    CHECK(zb_state_cache_update(&cache, 0x1111, 3, ZB_CACHE_ON, 130));
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 131, &state));
    CHECK(state.valid && state.last_known_value == ZB_CACHE_ON &&
          state.consecutive_failures == 0 && !state.read_timed_out);
}

static void test_display_hold_survives_poll_timeout_without_confirming_control(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 3));
    CHECK(zb_state_cache_update(&cache, 0x1111, 3, ZB_CACHE_ON, 10));
    CHECK(zb_state_cache_begin_read(&cache, 0x1111, 3, 20));

    zb_state_cache_entry_t authoritative;
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 121, &authoritative));
    CHECK(!authoritative.valid && authoritative.read_timed_out);

    zb_cache_value_t display = ZB_CACHE_UNKNOWN;
    int64_t display_age = -1;
    CHECK(zb_state_cache_get_display(&cache, 0x1111, 3, 121, 150, &display, &display_age));
    CHECK(display == ZB_CACHE_ON && display_age == 111);
    CHECK(!zb_state_cache_get_display(&cache, 0x1111, 3, 161, 150, &display, &display_age));
}

static void test_display_hold_isolated_and_cleared_by_repair(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    zb_state_cache_device_announced(&cache, IEEE_B, 0x2222, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 1));
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_B, 0x2222, 1));
    CHECK(zb_state_cache_update(&cache, 0x1111, 1, ZB_CACHE_OFF, 10));
    CHECK(zb_state_cache_update(&cache, 0x2222, 1, ZB_CACHE_ON, 20));
    zb_cache_value_t display = ZB_CACHE_UNKNOWN;
    CHECK(zb_state_cache_get_display(&cache, 0x1111, 1, 30, 150, &display, NULL));
    CHECK(display == ZB_CACHE_OFF);
    CHECK(zb_state_cache_get_display(&cache, 0x2222, 1, 30, 150, &display, NULL));
    CHECK(display == ZB_CACHE_ON);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x3333, 40);
    CHECK(!zb_state_cache_get_display(&cache, 0x3333, 1, 40, 150, &display, NULL));
    CHECK(zb_state_cache_get_display(&cache, 0x2222, 1, 40, 150, &display, NULL));
    CHECK(display == ZB_CACHE_ON);
}

static void test_repair_invalidates_generation(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 1));
    CHECK(zb_state_cache_update(&cache, 0x1111, 1, ZB_CACHE_OFF, 10));
    zb_state_cache_entry_t before, after;
    CHECK(zb_state_cache_get(&cache, 0x1111, 1, 20, &before));
    zb_state_cache_device_announced(&cache, IEEE_A, 0x3333, 30);
    CHECK(!zb_state_cache_update(&cache, 0x1111, 1, ZB_CACHE_OFF, 31));
    CHECK(zb_state_cache_get(&cache, 0x3333, 1, 30, &after));
    CHECK(!after.valid && after.pairing_generation > before.pairing_generation);
}

static void test_fresh_feedback_after_timeout_recovers(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 3));
    CHECK(zb_state_cache_begin_read(&cache, 0x1111, 3, 20));
    zb_state_cache_entry_t state;
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 120, &state));
    CHECK(state.read_timed_out && !state.valid);
    CHECK(zb_state_cache_update(&cache, 0x1111, 3, ZB_CACHE_OFF, 130));
    CHECK(zb_state_cache_get(&cache, 0x1111, 3, 131, &state));
    CHECK(state.valid && !state.read_timed_out && state.updated_ms == 130);
}

static void test_short_address_reuse_isolated(void)
{
    zb_state_cache_init(&cache, 1000, 100);
    zb_state_cache_device_announced(&cache, IEEE_A, 0x1111, 0);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_A, 0x1111, 1));
    CHECK(zb_state_cache_update(&cache, 0x1111, 1, ZB_CACHE_OFF, 10));
    zb_state_cache_device_announced(&cache, IEEE_B, 0x1111, 20);
    CHECK(zb_state_cache_register_endpoint(&cache, IEEE_B, 0x1111, 1));
    zb_state_cache_entry_t state;
    CHECK(zb_state_cache_get(&cache, 0x1111, 1, 20, &state));
    CHECK(!state.valid && memcmp(state.ieee, IEEE_B, 8) == 0);
}

static void test_zigbee_recovery_is_bounded_and_cancelled_by_feedback(void)
{
    zigbee_recovery_state_t recovery = {0};
    uint8_t attempt = 0xff;
    zigbee_recovery_begin(&recovery, 1000);
    CHECK(!zigbee_recovery_take_due(&recovery, 8999, 0, &attempt));
    CHECK(zigbee_recovery_take_due(&recovery, 9000, 0, &attempt) && attempt == 0);
    CHECK(!zigbee_recovery_take_due(&recovery, 20999, 0, &attempt));
    CHECK(zigbee_recovery_take_due(&recovery, 21000, 0, &attempt) && attempt == 1);
    zigbee_recovery_note_response(&recovery, 21001);
    CHECK(!recovery.active);
    CHECK(!zigbee_recovery_take_due(&recovery, 999999, 0, &attempt));

    zigbee_recovery_begin(&recovery, 2000);
    CHECK(zigbee_recovery_take_due(&recovery, 10000, 0, &attempt) && attempt == 0);
    CHECK(zigbee_recovery_take_due(&recovery, 22000, 0, &attempt) && attempt == 1);
    CHECK(zigbee_recovery_take_due(&recovery, 62000, 0, &attempt) && attempt == 2);
    CHECK(zigbee_recovery_take_due(&recovery, 182000, 0, &attempt) && attempt == 3);
    CHECK(!recovery.active);
    CHECK(!zigbee_recovery_take_due(&recovery, 500000, 0, &attempt));
}

static void test_zigbee_control_retry_window_is_bounded_and_increasing(void)
{
    static const uint32_t expected[ZIGBEE_CONTROL_RETRY_ATTEMPTS] = {
        0U, 6000U, 12000U, 24000U, 48000U,
    };
    for (uint8_t attempt = 0; attempt < ZIGBEE_CONTROL_RETRY_ATTEMPTS; ++attempt) {
        CHECK(zigbee_control_retry_offset_ms(attempt) == expected[attempt]);
        CHECK(zigbee_control_retry_has_next(attempt) ==
              (attempt + 1U < ZIGBEE_CONTROL_RETRY_ATTEMPTS));
        if (attempt > 0) {
            CHECK(zigbee_control_retry_offset_ms(attempt) >
                  zigbee_control_retry_offset_ms((uint8_t)(attempt - 1U)));
        }
    }
    CHECK(zigbee_control_retry_offset_ms(255) == 48000U);
    CHECK(!zigbee_control_retry_has_next(255));
}

static void test_command_lifecycle(void)
{
    device_command_result_t records[4];
    device_state_store_t store;
    device_state_store_init(&store, records, 4);
    uint32_t id = device_state_create(&store, 0, 0x1111, 0, false, "unit", 1);
    CHECK(id != 0);
    device_command_result_t result;
    CHECK(device_state_get(&store, id, &result) && result.status == DEVICE_COMMAND_PENDING);
    CHECK(device_state_update(&store, id, DEVICE_COMMAND_SENT, DEVICE_ACTUAL_UNKNOWN, false, "sent", 2));
    CHECK(device_state_update(&store, id, DEVICE_COMMAND_CONFIRMED, DEVICE_ACTUAL_OFF, true,
                              "fresh feedback", 3));
    CHECK(device_state_get(&store, id, &result));
    CHECK(result.terminal && result.status == DEVICE_COMMAND_CONFIRMED &&
          result.actual_state == DEVICE_ACTUAL_OFF);
}

static void test_command_ring_rejects_inflight_overwrite(void)
{
    device_command_result_t records[4];
    device_state_store_t store;
    device_state_store_init(&store, records, 4);
    uint32_t ids[4];
    for (unsigned i = 0; i < 4; ++i) {
        ids[i] = device_state_create(&store, 0, 0x1111, 0, false, "load", i);
        CHECK(ids[i] != 0);
    }
    CHECK(device_state_create(&store, 0, 0x1111, 0, false, "overflow", 5) == 0);
    CHECK(device_state_update(&store, ids[0], DEVICE_COMMAND_FAILED, DEVICE_ACTUAL_UNKNOWN,
                              true, "done", 6));
    CHECK(device_state_create(&store, 0, 0x1111, 0, false, "reused", 7) != 0);
}

static scheduler_execution_state_t execution_state(unsigned index)
{
    scheduler_execution_state_t state = {
        .signature = 0x1000U + index,
        .date_key = 20261103U,
        .due_epoch = (time_t)(1793680000 + index * 60),
        .next_action_epoch = (time_t)(1793680030 + index * 60),
        .command_id = 200U + index,
        .next_retry_index = (uint8_t)(index % 4),
        .attempt_count = (uint8_t)(index % 3),
        .finished = (uint8_t)(index & 1U),
    };
    return state;
}

static bool execution_states_equal(const scheduler_execution_state_t *a,
                                   const scheduler_execution_state_t *b)
{
    return a->signature == b->signature && a->date_key == b->date_key &&
           a->due_epoch == b->due_epoch && a->next_action_epoch == b->next_action_epoch &&
           a->command_id == b->command_id && a->next_retry_index == b->next_retry_index &&
           a->attempt_count == b->attempt_count && a->finished == b->finished;
}

static void test_scheduler_unchanged_write_is_skipped(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t state = execution_state(3);
    bool changed = false;
    CHECK(scheduler_store_save(&store_a, 3, &state, &changed) == ESP_OK && changed);
    CHECK(scheduler_store_save(&store_a, 3, &state, &changed) == ESP_OK && !changed);
    CHECK(mock_nvs.writes == 1 && store_a.writes == 1 && store_a.skipped == 1);
}

static void test_scheduler_nvs_full_keeps_last_committed_state(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t before = execution_state(1);
    scheduler_execution_state_t after = before;
    after.attempt_count++;
    CHECK(scheduler_store_save(&store_a, 1, &before, NULL) == ESP_OK);
    mock_nvs.next_write_error = ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    CHECK(scheduler_store_save(&store_a, 1, &after, NULL) == ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    scheduler_store_init(&store_b, &backend);
    scheduler_execution_state_t loaded = {0};
    CHECK(scheduler_store_load(&store_b, 1, &loaded) == ESP_OK);
    CHECK(execution_states_equal(&loaded, &before) && store_a.failures == 1);
}

static void test_scheduler_interrupted_write_recovery(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t before = execution_state(2);
    scheduler_execution_state_t after = before;
    after.finished = 1;
    CHECK(scheduler_store_save(&store_a, 2, &before, NULL) == ESP_OK);
    mock_nvs.next_write_error = ESP_FAIL;
    CHECK(scheduler_store_save(&store_a, 2, &after, NULL) == ESP_FAIL);
    scheduler_store_init(&store_b, &backend);
    scheduler_execution_state_t loaded = {0};
    CHECK(scheduler_store_load(&store_b, 2, &loaded) == ESP_OK);
    CHECK(execution_states_equal(&loaded, &before));
}

static void test_scheduler_backend_no_mem_keeps_last_committed_state(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t before = execution_state(5);
    scheduler_execution_state_t after = before;
    after.next_retry_index++;
    CHECK(scheduler_store_save(&store_a, 5, &before, NULL) == ESP_OK);
    mock_nvs.next_write_error = ESP_ERR_NO_MEM;
    CHECK(scheduler_store_save(&store_a, 5, &after, NULL) == ESP_ERR_NO_MEM);
    scheduler_store_init(&store_b, &backend);
    scheduler_execution_state_t loaded = {0};
    CHECK(scheduler_store_load(&store_b, 5, &loaded) == ESP_OK);
    CHECK(execution_states_equal(&loaded, &before) && store_a.failures == 1);
}

static void test_scheduler_corrupt_record_rejected(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t state = execution_state(4);
    CHECK(scheduler_store_save(&store_a, 4, &state, NULL) == ESP_OK);
    mock_nvs.records[4].checksum ^= 0x1U;
    scheduler_store_init(&store_b, &backend);
    CHECK(scheduler_store_load(&store_b, 4, &state) == ESP_ERR_INVALID_CRC);
}

static void test_scheduler_all_56_entries_restart(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    for (unsigned i = 0; i < APP_MAX_SCHEDULES; ++i) {
        scheduler_execution_state_t state = execution_state(i);
        CHECK(scheduler_store_save(&store_a, i, &state, NULL) == ESP_OK);
    }
    CHECK(mock_nvs.writes == APP_MAX_SCHEDULES);
    scheduler_store_init(&store_b, &backend);
    for (unsigned i = 0; i < APP_MAX_SCHEDULES; ++i) {
        scheduler_execution_state_t expected = execution_state(i);
        scheduler_execution_state_t loaded = {0};
        CHECK(scheduler_store_load(&store_b, i, &loaded) == ESP_OK);
        CHECK(execution_states_equal(&loaded, &expected));
    }
}

static void test_scheduler_high_frequency_identical_updates(void)
{
    memset(&mock_nvs, 0, sizeof(mock_nvs));
    scheduler_store_backend_t backend = mock_backend();
    scheduler_store_init(&store_a, &backend);
    scheduler_execution_state_t state = execution_state(0);
    for (unsigned i = 0; i < 1000; ++i) CHECK(scheduler_store_save(&store_a, 0, &state, NULL) == ESP_OK);
    CHECK(mock_nvs.writes == 1 && store_a.skipped == 999);
}

static void test_backup_sha256_and_tamper_detection(void)
{
    static const uint8_t data[] = {'a', 'b', 'c'};
    static const char expected[] = "ba7816bf8f01cfea414140de5dae2223"
                                   "b00361a396177a9cb410ff61f20015ad";
    char digest[BACKUP_SHA256_HEX_LENGTH + 1];
    CHECK(backup_integrity_sha256(data, sizeof(data), digest) == ESP_OK);
    CHECK(strcmp(digest, expected) == 0);
    CHECK(backup_integrity_sha256_matches(data, sizeof(data), expected));
    CHECK(!backup_integrity_sha256_matches((const uint8_t *)"abd", 3, expected));
    CHECK(!backup_integrity_sha256_matches(data, sizeof(data), "bad"));
}

static void test_local_api_token_validation_and_constant_time_verifier(void)
{
    uint8_t raw[LOCAL_API_TOKEN_BYTES];
    for (size_t i = 0; i < sizeof(raw); ++i) raw[i] = (uint8_t)i;
    char token[LOCAL_API_TOKEN_HEX_LENGTH + 1];
    local_api_token_encode(raw, token);
    CHECK(strcmp(token, "000102030405060708090a0b0c0d0e0f"
                        "101112131415161718191a1b1c1d1e1f") == 0);
    CHECK(local_api_token_valid(token));
    uint8_t digest[LOCAL_API_TOKEN_DIGEST_BYTES];
    CHECK(local_api_token_digest(token, digest) == ESP_OK);
    CHECK(local_api_token_matches(token, digest));
    token[7] = token[7] == '0' ? '1' : '0';
    CHECK(!local_api_token_matches(token, digest));
    token[0] = 'A';
    CHECK(!local_api_token_valid(token));
    CHECK(!local_api_token_valid("short"));
}

static void test_bh1750_decode_validation_and_filter(void)
{
    float lux = bh1750_protocol_decode_lux(0x01, 0x20);
    CHECK(lux > 239.99f && lux < 240.01f);
    CHECK(bh1750_protocol_lux_valid(lux));
    CHECK(!bh1750_protocol_lux_valid(-0.1f));
    CHECK(!bh1750_protocol_lux_valid(100001.0f));
    float noisy[3] = {240.0f, 9000.0f, 241.0f};
    float filtered = bh1750_protocol_median(noisy, 3);
    CHECK(filtered > 240.99f && filtered < 241.01f);
}

static void test_sht31_crc_and_decode(void)
{
    const uint8_t known[2] = {0xBE, 0xEF};
    CHECK(sht31_protocol_crc8(known, sizeof(known)) == 0x92);
    uint8_t frame[6] = {0x66, 0x66, 0, 0x80, 0x00, 0};
    frame[2] = sht31_protocol_crc8(frame, 2);
    frame[5] = sht31_protocol_crc8(frame + 3, 2);
    float temperature = 0.0f, humidity = 0.0f;
    CHECK(sht31_protocol_decode(frame, &temperature, &humidity));
    CHECK(temperature > 24.9f && temperature < 25.1f);
    CHECK(humidity > 49.9f && humidity < 50.1f);
    frame[5] ^= 1;
    CHECK(!sht31_protocol_decode(frame, &temperature, &humidity));
}

static void test_esp32c6_rmt_rx_filter_contract(void)
{
    /* ESP32-C6's 80 MHz RMT glitch-filter counter is limited to 255 ticks.
       The production threshold must remain below the observed 3187 ns limit. */
    CHECK(APP_IR_RX_MIN_PULSE_NS > 0);
    CHECK(APP_IR_RX_MIN_PULSE_NS <= 3000);
    CHECK(APP_IR_RX_END_GAP_NS > APP_IR_RX_MIN_PULSE_NS);
    CHECK(APP_RF433_RX_GPIO == 20);
    CHECK(APP_RF433_RX_MIN_PULSE_NS > 0 && APP_RF433_RX_MIN_PULSE_NS <= 3000);
    CHECK(APP_RF433_RX_END_GAP_NS > APP_RF433_RX_MIN_PULSE_NS);
}

static void add_rf433_pair(rf433_frame_t *frame, bool bit, uint16_t short_us, uint16_t long_us)
{
    frame->pulses[frame->pulse_count++] = (rf433_pulse_t){
        .duration_us = bit ? long_us : short_us, .level = 1,
    };
    frame->pulses[frame->pulse_count++] = (rf433_pulse_t){
        .duration_us = bit ? short_us : long_us, .level = 0,
    };
}

static void test_rf433_ev1527_like_decode_and_repeat_match(void)
{
    rf433_frame_t first = {0};
    const uint32_t expected = 0xA5A5A5U;
    for (int bit = 23; bit >= 0; --bit) add_rf433_pair(&first, (expected >> bit) & 1U, 350, 1050);
    CHECK(rf433_decode_frame(&first));
    CHECK(first.protocol == RF433_PROTOCOL_EV1527_LIKE);
    CHECK(first.bit_count == 24 && first.decoded_value == expected);
    CHECK(first.base_pulse_us == 350);

    rf433_frame_t jittered = {0};
    for (int bit = 23; bit >= 0; --bit) add_rf433_pair(&jittered, (expected >> bit) & 1U, 370, 1010);
    CHECK(rf433_decode_frame(&jittered));
    CHECK(rf433_frames_similar(&first, &jittered));
    jittered.decoded_value ^= 1U;
    CHECK(!rf433_frames_similar(&first, &jittered));
}

static void test_rf433_pt2262_like_tristate_decode(void)
{
    rf433_frame_t frame = {0};
    const char trits[] = "01F01F01F01F";
    for (size_t i = 0; i < sizeof(trits) - 1; ++i) {
        if (trits[i] == '0') {
            add_rf433_pair(&frame, false, 320, 960);
            add_rf433_pair(&frame, false, 320, 960);
        } else if (trits[i] == '1') {
            add_rf433_pair(&frame, true, 320, 960);
            add_rf433_pair(&frame, true, 320, 960);
        } else {
            add_rf433_pair(&frame, false, 320, 960);
            add_rf433_pair(&frame, true, 320, 960);
        }
    }
    CHECK(rf433_decode_frame(&frame));
    CHECK(frame.protocol == RF433_PROTOCOL_PT2262_LIKE);
    CHECK(frame.bit_count == 24 && strcmp(frame.tri_state, trits) == 0);
}

static void test_rf433_raw_repeat_tolerates_capture_phase(void)
{
    rf433_frame_t reference = {0};
    rf433_frame_t shifted = {0};
    for (size_t i = 0; i < 20; ++i) {
        reference.pulses[i] = (rf433_pulse_t){
            .duration_us = (uint16_t)(i & 1U ? 920 : 310),
            .level = (uint8_t)(i & 1U),
        };
    }
    reference.pulse_count = 20;
    for (size_t i = 0; i < 18; ++i) {
        shifted.pulses[i] = reference.pulses[i + 2];
        shifted.pulses[i].duration_us += (uint16_t)(i % 3U) * 12U;
    }
    shifted.pulse_count = 18;
    CHECK(rf433_frames_similar(&reference, &shifted));
    shifted.pulses[8].level ^= 1U;
    CHECK(!rf433_frames_similar(&reference, &shifted));
}

static void test_rf433_single_click_waits_for_double_window(void)
{
    rf433_gesture_state_t state;
    rf433_gesture_event_t event;
    rf433_gesture_init(&state);
    CHECK(rf433_gesture_accept_frame(&state, 0, 0));
    CHECK(rf433_gesture_accept_frame(&state, 0, 30));
    CHECK(rf433_gesture_accept_frame(&state, 0, 60));
    CHECK(!rf433_gesture_poll(&state, 239, &event));
    CHECK(!rf433_gesture_poll(&state, 240, &event));
    CHECK(!rf433_gesture_poll(&state, 689, &event));
    CHECK(rf433_gesture_poll(&state, 690, &event));
    CHECK(event.remote_index == 0 && event.gesture == RF433_GESTURE_SINGLE);
}

static void test_rf433_double_click_suppresses_first_click(void)
{
    rf433_gesture_state_t state;
    rf433_gesture_event_t event;
    rf433_gesture_init(&state);
    CHECK(rf433_gesture_accept_frame(&state, 2, 0));
    CHECK(rf433_gesture_accept_frame(&state, 2, 30));
    CHECK(!rf433_gesture_poll(&state, 210, &event));
    CHECK(rf433_gesture_accept_frame(&state, 2, 500));
    CHECK(rf433_gesture_accept_frame(&state, 2, 530));
    CHECK(!rf433_gesture_poll(&state, 670, &event));
    CHECK(rf433_gesture_poll(&state, 710, &event));
    CHECK(event.remote_index == 2 && event.gesture == RF433_GESTURE_DOUBLE);
}

static void test_rf433_single_press_mode_emits_two_independent_presses(void)
{
    rf433_gesture_state_t state;
    rf433_gesture_event_t event;
    rf433_gesture_init(&state);
    rf433_gesture_set_single_press(&state, 2, true);
    CHECK(rf433_gesture_accept_frame(&state, 2, 0));
    CHECK(rf433_gesture_accept_frame(&state, 2, 30));
    CHECK(!rf433_gesture_poll(&state, 209, &event));
    CHECK(rf433_gesture_poll(&state, 210, &event));
    CHECK(event.remote_index == 2 && event.gesture == RF433_GESTURE_SINGLE);
    CHECK(rf433_gesture_accept_frame(&state, 2, 280));
    CHECK(rf433_gesture_accept_frame(&state, 2, 310));
    CHECK(rf433_gesture_poll(&state, 490, &event));
    CHECK(event.remote_index == 2 && event.gesture == RF433_GESTURE_SINGLE);
    CHECK(!rf433_gesture_poll(&state, 1000, &event));
}

static void test_manual_replacement_keeps_other_endpoints_and_bounds_retries(void)
{
    zb_manual_control_t left = {0}, right = {0};
    zb_manual_begin(&left, 1, 0, 6000, false, true, false, false);
    zb_manual_begin(&right, 1, 0, 6000, false, true, false, false);
    CHECK(zb_manual_due(&left, 0) == ZB_MANUAL_SEND && left.target_on);
    zb_manual_sent(&left, 0);
    CHECK(zb_manual_due(&left, 450) == ZB_MANUAL_READ);
    zb_manual_read_sent(&left, 41, 450);
    zb_manual_begin(&left, 2, 500, 6500, true, false, true, false);
    CHECK(zb_manual_due(&left, 500) == ZB_MANUAL_SEND && !left.target_on);
    CHECK(zb_manual_due(&right, 500) == ZB_MANUAL_SEND && right.target_on);
    zb_manual_sent(&left, 500);
    zb_manual_read_sent(&left, 42, 950);
    zb_manual_feedback(&left, 41, false, 960);
    CHECK(left.status == ZB_MANUAL_SENT);
    zb_manual_feedback(&left, 42, true, 970);
    CHECK(left.status == ZB_MANUAL_SENT);
    CHECK(zb_manual_due(&left, 2000) == ZB_MANUAL_SEND);
    zb_manual_sent(&left, 2000);
    zb_manual_read_sent(&left, 43, 2450);
    CHECK(zb_manual_due(&left, 3500) == ZB_MANUAL_SEND);
    zb_manual_sent(&left, 3500);
    zb_manual_read_sent(&left, 44, 3950);
    CHECK(zb_manual_due(&left, 5000) == ZB_MANUAL_WAIT);
    CHECK(zb_manual_due(&left, 6500) == ZB_MANUAL_WAIT);
    CHECK(left.status == ZB_MANUAL_UNCONFIRMED);
    zb_manual_feedback(&left, 44, false, 6501);
    CHECK(left.status == ZB_MANUAL_UNCONFIRMED);
}

static void test_manual_unknown_double_press_waits_for_matching_read(void)
{
    zb_manual_control_t control = {0};
    zb_manual_begin(&control, 1, 0, 6000, true, false, false, false);
    CHECK(zb_manual_due(&control, 0) == ZB_MANUAL_READ);
    zb_manual_read_sent(&control, 20, 0);
    zb_manual_begin(&control, 2, 300, 6300, true, false, false, false);
    CHECK(zb_manual_due(&control, 300) == ZB_MANUAL_READ);
    zb_manual_read_sent(&control, 21, 300);
    zb_manual_feedback(&control, 20, false, 301);
    CHECK(!control.target_known);
    zb_manual_feedback(&control, 21, true, 302);
    CHECK(control.target_known && control.target_on);
    CHECK(zb_manual_due(&control, 302) == ZB_MANUAL_SEND);
    zb_manual_sent(&control, 302);
    zb_manual_read_sent(&control, 22, 752);
    zb_manual_feedback(&control, 22, true, 755);
    CHECK(control.status == ZB_MANUAL_CONFIRMED);
}

static void test_rf433_long_press_is_one_bounded_event(void)
{
    rf433_gesture_state_t state;
    rf433_gesture_event_t event;
    rf433_gesture_init(&state);
    for (uint32_t now = 0; now <= 1050; now += 150) {
        CHECK(rf433_gesture_accept_frame(&state, 5, now));
        CHECK(!rf433_gesture_poll(&state, now, &event));
    }
    CHECK(rf433_gesture_poll(&state, 1230, &event));
    CHECK(event.remote_index == 5 && event.gesture == RF433_GESTURE_LONG);
    CHECK(event.held_ms == 1050 && event.repeat_frames == 8);
    CHECK(!rf433_gesture_poll(&state, 5000, &event));
}

static void test_ir_manual_scene_and_scheduler_safety_policy(void)
{
    CHECK(IR_ACTIVE_OFF_CODE_SLOT_COUNT == 1);
    CHECK(IR_SLOT_AC1_OFF == 0);
    CHECK(IR_SLOT_COOL_ON != IR_SLOT_AC1_OFF && IR_SLOT_HEAT_ON != IR_SLOT_AC1_OFF);
    CHECK(ir_control_policy_off_mask(SCHEDULE_TARGET_AC_1) == (1U << IR_SLOT_AC1_OFF));
    CHECK(ir_control_policy_off_mask(SCHEDULE_TARGET_AC_2) == (1U << IR_SLOT_AC1_OFF));
    CHECK(ir_control_policy_off_mask(SCHEDULE_TARGET_AC_GROUP) == (1U << IR_SLOT_AC1_OFF));
    CHECK(ir_control_policy_off_mask(SCHEDULE_TARGET_LIGHT_ALL) == 0);
    CHECK(!ir_control_policy_manual_scene_slot(IR_SLOT_AC1_OFF));
    CHECK(ir_control_policy_manual_scene_slot(IR_SLOT_COOL_ON));
    CHECK(ir_control_policy_manual_scene_slot(IR_SLOT_HEAT_ON));
}

static void test_ir_learning_ignores_interleaved_partial_frames(void)
{
    /* ir_code_t contains the full raw capture buffer. Three automatic objects
       overflow the test task stack under QEMU and corrupt newlib's lock state. */
    static ir_code_t raw = {.protocol = IR_PROTOCOL_RAW, .duration_count = 81};
    static ir_code_t lg = {.protocol = IR_PROTOCOL_LG_LIKE_28, .duration_count = 59};
    static ir_code_t lg_repeat = {.protocol = IR_PROTOCOL_LG_LIKE_28, .duration_count = 59};
    CHECK(ir_learning_policy_classify(&raw, &lg, false) ==
          IR_LEARNING_SAMPLE_REPLACE_REFERENCE);
    CHECK(ir_learning_policy_classify(&lg, &raw, false) == IR_LEARNING_SAMPLE_IGNORE);
    CHECK(ir_learning_policy_classify(&lg, &lg_repeat, true) == IR_LEARNING_SAMPLE_MATCH);
}

static void test_rainmaker_control_policy(void)
{
    bool on = true;
    CHECK(rainmaker_control_policy_prepare(false, true, true, false, &on) ==
          RAINMAKER_POLICY_IGNORE_INIT);
    CHECK(rainmaker_control_policy_prepare(true, false, false, false, &on) ==
          RAINMAKER_POLICY_IGNORE_RELEASE);
    CHECK(rainmaker_control_policy_prepare(false, true, false, true, &on) ==
          RAINMAKER_POLICY_REJECT_BUSY);
    CHECK(rainmaker_control_policy_prepare(false, true, false, false, &on) ==
          RAINMAKER_POLICY_SUBMIT && on);
    CHECK(rainmaker_control_policy_prepare(false, false, false, false, &on) ==
          RAINMAKER_POLICY_SUBMIT && !on);
    on = true;
    CHECK(rainmaker_control_policy_prepare(true, true, false, false, &on) ==
          RAINMAKER_POLICY_SUBMIT && !on);
}

void app_main(void)
{
    RUN(test_pbkdf2_sha256_vectors);
    RUN(test_multi_device_isolation);
    RUN(test_expired_off_is_invalid);
    RUN(test_read_timeout_rejects_old_off);
    RUN(test_read_timeout_preserves_diagnostic_last_known_only);
    RUN(test_display_hold_survives_poll_timeout_without_confirming_control);
    RUN(test_display_hold_isolated_and_cleared_by_repair);
    RUN(test_repair_invalidates_generation);
    RUN(test_fresh_feedback_after_timeout_recovers);
    RUN(test_short_address_reuse_isolated);
    RUN(test_zigbee_recovery_is_bounded_and_cancelled_by_feedback);
    RUN(test_zigbee_control_retry_window_is_bounded_and_increasing);
    RUN(test_command_lifecycle);
    RUN(test_command_ring_rejects_inflight_overwrite);
    RUN(test_scheduler_unchanged_write_is_skipped);
    RUN(test_scheduler_nvs_full_keeps_last_committed_state);
    RUN(test_scheduler_interrupted_write_recovery);
    RUN(test_scheduler_backend_no_mem_keeps_last_committed_state);
    RUN(test_scheduler_corrupt_record_rejected);
    RUN(test_scheduler_all_56_entries_restart);
    RUN(test_scheduler_high_frequency_identical_updates);
    RUN(test_backup_sha256_and_tamper_detection);
    RUN(test_local_api_token_validation_and_constant_time_verifier);
    RUN(test_bh1750_decode_validation_and_filter);
    RUN(test_sht31_crc_and_decode);
    RUN(test_esp32c6_rmt_rx_filter_contract);
    RUN(test_rf433_ev1527_like_decode_and_repeat_match);
    RUN(test_rf433_pt2262_like_tristate_decode);
    RUN(test_rf433_raw_repeat_tolerates_capture_phase);
    RUN(test_rf433_single_click_waits_for_double_window);
    RUN(test_rf433_double_click_suppresses_first_click);
    RUN(test_rf433_long_press_is_one_bounded_event);
    RUN(test_rf433_single_press_mode_emits_two_independent_presses);
    RUN(test_manual_replacement_keeps_other_endpoints_and_bounds_retries);
    RUN(test_manual_unknown_double_press_waits_for_matching_read);
    RUN(test_ir_manual_scene_and_scheduler_safety_policy);
    RUN(test_ir_learning_ignores_interleaved_partial_frames);
    RUN(test_rainmaker_control_policy);
    printf("PHASE_A_C_TEST SUMMARY PASS: %u tests\n", s_passed);
    for (;;) vTaskDelay(portMAX_DELAY);
}
