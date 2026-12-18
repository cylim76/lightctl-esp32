#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t wifi_manager_start(void);
esp_err_t wifi_manager_enter_provisioning(void);
esp_err_t wifi_manager_test_credentials(const char *ssid, const char *password);
bool wifi_manager_is_provision_address(uint32_t address);
bool wifi_manager_is_sta_subnet(uint32_t local, uint32_t peer);
bool wifi_manager_is_connected(void);
bool wifi_manager_is_provisioning(void);
bool wifi_manager_time_is_synced(void);
void wifi_manager_get_ip(char *out, size_t out_len);
void wifi_manager_get_mac(char *out, size_t out_len);
int wifi_manager_get_rssi(void);
bool wifi_manager_mdns_active(void);
const char *wifi_manager_mdns_hostname(void);
const char *wifi_manager_provision_ssid(void);
