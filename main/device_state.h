#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_config.h"

#define DEVICE_COMMAND_MAX_ENDPOINTS (APP_MAX_ZIGBEE_DEVICES * 3)

typedef enum {
    DEVICE_COMMAND_UNKNOWN = 0,
    DEVICE_COMMAND_PENDING,
    DEVICE_COMMAND_SENT,
    DEVICE_COMMAND_CONFIRMED,
    DEVICE_COMMAND_FAILED,
    DEVICE_COMMAND_SUPERSEDED,
    DEVICE_COMMAND_UNCONFIRMED,
    DEVICE_COMMAND_PARTIAL,
} device_command_status_t;

typedef enum {
    DEVICE_ACTUAL_UNKNOWN = -1,
    DEVICE_ACTUAL_OFF = 0,
    DEVICE_ACTUAL_ON = 1,
} device_actual_state_t;

typedef struct {
    uint16_t short_addr;
    uint8_t channel;
    uint8_t status;       /* device_command_status_t */
    int8_t actual_state;  /* device_actual_state_t */
} device_command_endpoint_t;

typedef struct {
    uint32_t id;
    uint8_t target;
    uint16_t short_addr;
    int8_t channel;
    bool requested_on;
    bool terminal;
    device_command_status_t status;
    device_actual_state_t actual_state;
    int64_t created_ms;
    int64_t sent_ms;
    int64_t completed_ms;
    char source[24];
    char detail[96];
    uint8_t endpoint_count;
    device_command_endpoint_t endpoints[DEVICE_COMMAND_MAX_ENDPOINTS];
} device_command_result_t;

typedef struct {
    device_command_result_t *records;
    size_t capacity;
    uint32_t next_id;
} device_state_store_t;

void device_state_store_init(device_state_store_t *store, device_command_result_t *records,
                             size_t capacity);
uint32_t device_state_create(device_state_store_t *store, uint8_t target, uint16_t short_addr,
                             int8_t channel, bool requested_on, const char *source, int64_t now_ms);
bool device_state_update(device_state_store_t *store, uint32_t id, device_command_status_t status,
                         device_actual_state_t actual, bool terminal, const char *detail, int64_t now_ms);
void device_state_set_endpoints(device_state_store_t *store, uint32_t id,
                                const device_command_endpoint_t *endpoints, uint8_t count);
bool device_state_get(const device_state_store_t *store, uint32_t id, device_command_result_t *out);
const char *device_command_status_name(device_command_status_t status);
