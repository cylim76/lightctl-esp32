#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>
#include "app_config.h"
#include "driver/gpio.h"
#include "diagnostics.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "settings.h"
#include "storage_manager.h"
#include "time_manager.h"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_TRIAL_IP_BIT BIT1

static const char *TAG = "wifi";
static EventGroupHandle_t s_events;
static char s_ip[16] = "0.0.0.0";
static char s_ap_ssid[33];
static char s_ap_password[17];
static atomic_bool s_provisioning;
static atomic_bool s_trial_active;
static SemaphoreHandle_t s_mode_lock;
static bool s_mdns_started;
static atomic_uint s_retry;
static esp_timer_handle_t s_retry_timer;
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;

static esp_err_t start_mdns_once(void)
{
    if (s_mdns_started) return ESP_OK;
    const char *hostname = settings_get()->device_name;
    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        diagnostics_set_error(TAG, "mDNS init failed: %s", esp_err_to_name(err));
        return err;
    }
    err = mdns_hostname_set(hostname);
    if (err == ESP_OK) err = mdns_instance_name_set(hostname);
    if (err == ESP_OK) err = mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    if (err != ESP_OK) {
        mdns_free();
        diagnostics_set_error(TAG, "mDNS start failed: %s", esp_err_to_name(err));
        return err;
    }
    s_mdns_started = true;
    ESP_LOGI(TAG, "mDNS started: http://%s.local", hostname);
    return ESP_OK;
}

static void schedule_sta_retry(void)
{
    if (s_provisioning || wifi_manager_is_connected() || esp_timer_is_active(s_retry_timer)) return;
    unsigned attempt = atomic_fetch_add(&s_retry, 1);
    unsigned backoff_ms = 1000U << (attempt < 5 ? attempt : 5);
    esp_err_t err = esp_timer_start_once(s_retry_timer, (uint64_t)backoff_ms * 1000);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi retry %u in %u ms", attempt + 1, backoff_ms);
    } else if (!esp_timer_is_active(s_retry_timer)) {
        ESP_LOGW(TAG, "Could not start Wi-Fi retry timer: %s", esp_err_to_name(err));
    }
}

static void connect_sta(void)
{
    if (s_provisioning || wifi_manager_is_connected()) return;
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi connect returned %s", esp_err_to_name(err));
        schedule_sta_retry();
    }
}

static void retry_timer_cb(void *arg)
{
    (void)arg;
    connect_sta();
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        connect_sta();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = data;
        xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT);
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        if (s_provisioning) return;
        if (s_mdns_started) ESP_LOGI(TAG, "mDNS remains registered and will follow the STA reconnect/IP change");
        diagnostics_set_error(TAG, "disconnected reason=%u", event ? event->reason : 0);
        diagnostics_record_memory_event("wifi_disconnected");
        schedule_sta_retry();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        if (event->esp_netif != s_sta_netif) return;
        if (s_provisioning) {
            wifi_ap_record_t ap;
            if (s_trial_active && event->ip_info.ip.addr != 0 &&
                esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                xEventGroupSetBits(s_events, WIFI_TRIAL_IP_BIT);
            }
            return;
        }
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
        esp_timer_stop(s_retry_timer);
        s_retry = 0;
        ESP_LOGI(TAG, "Wi-Fi connected, IP: %s (DHCP)", s_ip);
        start_mdns_once();
        diagnostics_record_memory_event("wifi_got_ip");
    }
}

static esp_err_t start_provision_ap(void)
{
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP), TAG, "read MAC");
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), APP_PROVISION_AP_PREFIX "%02X%02X%02X", mac[3], mac[4], mac[5]);
    /* The provisioning AP is temporary and closes after Wi-Fi is configured.
       Keep this deployment password in one build-time constant. */
    strlcpy(s_ap_password, APP_PROVISION_AP_PASSWORD, sizeof(s_ap_password));
    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    strlcpy((char *)ap.ap.password, s_ap_password, sizeof(ap.ap.password));
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "set AP mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap), TAG, "set AP config");
    s_provisioning = true;
    ESP_LOGW(TAG, "Provisioning AP '%s' started; password: %s", s_ap_ssid, s_ap_password);
    return ESP_OK;
}

static wifi_config_t sta_config(const char *ssid, const char *password)
{
    wifi_config_t sta = {0};
    memcpy(sta.sta.ssid, ssid, strlen(ssid));
    memcpy(sta.sta.password, password, strlen(password));
    sta.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    sta.sta.pmf_cfg.capable = true;
    return sta;
}

static esp_err_t start_sta(const app_settings_t *cfg)
{
    wifi_config_t sta = sta_config(cfg->wifi_ssid, cfg->wifi_password);
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set STA mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &sta), TAG, "set STA config");
    ESP_RETURN_ON_ERROR(esp_netif_set_hostname(s_sta_netif, cfg->device_name), TAG, "set DHCP hostname");
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_MIN_MODEM), TAG, "set modem sleep");
    s_provisioning = false;
    return ESP_OK;
}

esp_err_t wifi_manager_enter_provisioning(void)
{
    xSemaphoreTake(s_mode_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (!s_provisioning) {
        s_provisioning = true;
        esp_timer_stop(s_retry_timer);
        xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT);
        err = esp_wifi_stop();
        if (err == ESP_OK) err = start_provision_ap();
        if (err == ESP_OK) err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not open provisioning AP: %s", esp_err_to_name(err));
            if (start_sta(settings_get()) == ESP_OK) esp_wifi_start();
        }
    }
    xSemaphoreGive(s_mode_lock);
    return err;
}

esp_err_t wifi_manager_test_credentials(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || !password ||
        strlen(password) < 8 || strlen(password) > 64) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_mode_lock, portMAX_DELAY);
    if (!s_provisioning) {
        xSemaphoreGive(s_mode_lock);
        return ESP_ERR_INVALID_STATE;
    }

    wifi_config_t candidate = sta_config(ssid, password);
    xEventGroupClearBits(s_events, WIFI_TRIAL_IP_BIT);
    esp_err_t err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &candidate);
    if (err == ESP_OK) {
        s_trial_active = true;
        err = esp_wifi_connect();
    }
    if (err == ESP_OK) {
        EventBits_t bits = xEventGroupWaitBits(s_events, WIFI_TRIAL_IP_BIT, pdTRUE, pdFALSE,
                                              pdMS_TO_TICKS(APP_PROVISION_TRIAL_MS));
        wifi_ap_record_t ap;
        if (!(bits & WIFI_TRIAL_IP_BIT) || esp_wifi_sta_get_ap_info(&ap) != ESP_OK ||
            strncmp((const char *)ap.ssid, ssid, sizeof(candidate.sta.ssid)) != 0) {
            err = ESP_ERR_TIMEOUT;
        }
    }
    s_trial_active = false;
    esp_err_t ap_err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (ap_err != ESP_OK) {
        ESP_LOGW(TAG, "Restarting Wi-Fi to restore provisioning AP: %s", esp_err_to_name(ap_err));
        ap_err = esp_wifi_stop();
        if (ap_err == ESP_OK) ap_err = start_provision_ap();
        if (ap_err == ESP_OK) ap_err = esp_wifi_start();
    }
    xSemaphoreGive(s_mode_lock);
    return ap_err == ESP_OK ? err : ap_err;
}

static void provision_button_task(void *arg)
{
    (void)arg;
    bool armed = false;
    int64_t pressed_at = 0;
    for (;;) {
        if (gpio_get_level(APP_PROVISION_BUTTON_GPIO) != 0) {
            armed = true;
            pressed_at = 0;
        } else if (armed) {
            int64_t now = esp_timer_get_time();
            if (pressed_at == 0) pressed_at = now;
            if (now - pressed_at >= APP_PROVISION_BUTTON_HOLD_MS * 1000LL) {
                armed = false;
                wifi_manager_enter_provisioning();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

bool wifi_manager_is_provision_address(uint32_t address)
{
    esp_netif_ip_info_t info;
    return s_provisioning && s_ap_netif && address != 0 &&
           esp_netif_get_ip_info(s_ap_netif, &info) == ESP_OK && info.ip.addr == address;
}

bool wifi_manager_is_sta_subnet(uint32_t local, uint32_t peer)
{
    esp_netif_ip_info_t info;
    return !s_provisioning && s_sta_netif && local && peer &&
           esp_netif_get_ip_info(s_sta_netif, &info) == ESP_OK &&
           local == info.ip.addr && info.netmask.addr &&
           (peer & info.netmask.addr) == (local & info.netmask.addr);
}

esp_err_t wifi_manager_start(void)
{
    s_events = xEventGroupCreate();
    s_mode_lock = xSemaphoreCreateMutex();
    if (!s_events || !s_mode_lock) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_sta_netif || !s_ap_netif) return ESP_ERR_NO_MEM;

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    /* Recovery AP must remain reachable even if the default NVS partition cannot mount. */
    init.nvs_enable = storage_manager_primary_ready();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "Wi-Fi init");
    /* Application settings are the only persistent copy; never store a trial in the driver. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi RAM storage");
    const esp_timer_create_args_t retry_args = {.callback = retry_timer_cb, .name = "wifi_retry"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&retry_args, &s_retry_timer), TAG, "retry timer");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL), TAG, "Wi-Fi handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL), TAG, "IP handler");

    const app_settings_t *cfg = settings_get();
    ESP_RETURN_ON_ERROR(cfg->wifi_configured ? start_sta(cfg) : start_provision_ap(), TAG, "Wi-Fi configuration");
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) return err;
    diagnostics_record_memory_event("wifi_started");

    const gpio_config_t button = {
        .pin_bit_mask = 1ULL << APP_PROVISION_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&button) != ESP_OK ||
        xTaskCreate(provision_button_task, "wifi_button", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Wi-Fi provisioning button unavailable");
    }
    return ESP_OK;
}

bool wifi_manager_is_connected(void)
{
    return !s_provisioning && s_events && (xEventGroupGetBits(s_events) & WIFI_CONNECTED_BIT);
}

bool wifi_manager_is_provisioning(void) { return s_provisioning; }

bool wifi_manager_time_is_synced(void)
{
    return time_manager_is_valid();
}

void wifi_manager_get_ip(char *out, size_t out_len)
{
    if (out && out_len) strlcpy(out, s_provisioning ? "0.0.0.0" : s_ip, out_len);
}

const char *wifi_manager_provision_ssid(void) { return s_ap_ssid; }

void wifi_manager_get_mac(char *out, size_t out_len)
{
    if (!out || out_len == 0) return;
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(out, out_len, "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        strlcpy(out, "unknown", out_len);
    }
}

bool wifi_manager_mdns_active(void)
{
    return s_mdns_started && wifi_manager_is_connected();
}

const char *wifi_manager_mdns_hostname(void)
{
    return settings_get()->device_name;
}

int wifi_manager_get_rssi(void)
{
    if (!wifi_manager_is_connected()) return 0;
    wifi_ap_record_t ap = {0};
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}
