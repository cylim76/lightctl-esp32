#pragma once

#define APP_GATEWAY_ENDPOINT          1
#define APP_MAX_ZIGBEE_DEVICES        8
#define APP_MAX_ZIGBEE_ENDPOINTS      16
#define APP_ZIGBEE_CHANNEL            15
#define APP_ZIGBEE_CHANNEL_MASK       (1UL << APP_ZIGBEE_CHANNEL)
#define APP_PAIRING_SECONDS_DEFAULT   180
#define APP_COORDINATOR_MAX_CHILDREN  16
#define APP_ZIGBEE_STATE_MAX_AGE_MS   360000
#define APP_ZIGBEE_READ_TIMEOUT_MS    8000
#define APP_ZIGBEE_STATE_POLL_MS      60000
/* Web-only display hold: keep the last confirmed value across two polling
 * intervals plus jitter. This must never be used to confirm a control. */
#define APP_ZIGBEE_DISPLAY_HOLD_MS    150000
#define APP_ZIGBEE_RECOVERY_DELAY_MS  8000
#define APP_ZIGBEE_READ_STAGGER_MS    350
#define APP_ZIGBEE_CONTROL_READ_DELAY_MS 700
#define APP_ZIGBEE_OFFLINE_AFTER_MS   180000
#define APP_ZIGBEE_TX_POWER_DBM       20
#define APP_CONTROL_CONFIRM_TIMEOUT_MS 65000
#define APP_IR_RESULT_TIMEOUT_MS       30000
#define APP_CONTROL_COMMAND_CAPACITY  32

#define APP_PROVISION_AP_PREFIX       "LightGW-"
#define APP_PROVISION_AP_PASSWORD     "admin123"
/* ESP32-C6-DevKitC-1 BOOT button: GPIO9, active low, sampled after boot. */
#define APP_PROVISION_BUTTON_GPIO     GPIO_NUM_9
#define APP_PROVISION_BUTTON_HOLD_MS  3000
#define APP_PROVISION_TRIAL_MS        15000
#define APP_AUTH_ITERATIONS           8192
#define APP_AUTH_LEGACY_ITERATIONS    120000
#define APP_AUTH_SALT_LEN             16
#define APP_AUTH_HASH_LEN             32

#define APP_NVS_NAMESPACE             "gateway"
#define APP_RUNTIME_STORAGE_PARTITION "runtime_nvs"
#define APP_ZIGBEE_STORAGE_PARTITION  "zigbee_nvs"
#define APP_ZIGBEE_LEGACY_PARTITION   "zb_storage"
#define APP_TIMEZONE_DEFAULT          "CST-8"

/* DS3231 is optional on every Stage. RTC stores UTC; application uses CST-8. */
#define APP_RTC_I2C_ADDRESS            0x68
#define APP_TIME_MIN_VALID_EPOCH       1793462400LL /* 2026-11-01 00:00:00 CST */
#define APP_TIME_MAX_VALID_EPOCH       4102444799LL /* 2099-12-31 23:59:59 UTC */
#define APP_NTP_DAILY_HOUR_LOCAL       2
#define APP_NTP_RETRY_COUNT            3
#define APP_NTP_WAIT_SECONDS           15

/* Stage 5 RMT pins: header pins without USB/UART/RGB/strapping conflicts. */
#define APP_IR_TX_GPIO                 18
#define APP_IR_RX_GPIO                 19
#define APP_IR_TX_ACTIVE_LEVEL         1
#define APP_IR_RX_MARK_LEVEL           0
#define APP_IR_RESOLUTION_HZ           1000000
#define APP_IR_DEFAULT_CARRIER_HZ      38000
#define APP_IR_DEFAULT_DUTY_PERCENT    33
/* ESP32-C6 RMT RX glitch filtering uses the 80 MHz source clock and accepts
 * at most 255 filter ticks (about 3.187 us). Keep this below 3 us; normal
 * demodulated IR marks/spaces are hundreds of microseconds long. */
#define APP_IR_RX_MIN_PULSE_NS         2000
#define APP_IR_RX_END_GAP_NS           25000000
#define APP_IR_MAX_DURATIONS           1024
#define APP_IR_MAX_FRAME_US            300000
#define APP_IR_STORAGE_PARTITION       "ir_data"
#define APP_SENSOR_STORAGE_PARTITION   "sensor_nvs"
#define APP_CLOUD_STORAGE_PARTITION    "cloud_nvs"
#define APP_IR_TASK_HISTORY             16
#define APP_BACKUP_UPLOAD_MIN_INTERVAL_MS 10000

/* RXB5 433 MHz OOK receiver. GPIO20 is exposed between GPIO19 and GPIO21 on
 * ESP32-C6-DevKitC-1 and does not overlap I2C, IR, USB, UART or strapping pins. */
#define APP_RF433_RX_GPIO                20
#define APP_RF433_RESOLUTION_HZ          1000000
#define APP_RF433_RX_MIN_PULSE_NS        2000
#define APP_RF433_RX_END_GAP_NS          8000000
#define APP_RF433_LEARN_TIMEOUT_SECONDS  30

#define AQARA_MODEL_ID                "lumi.switch.l3acn3"
#define LIGHTGW_ROUTER_MODEL_ID       "ESP32-C6-Zigbee-Router"
#define LIGHTGW_ROUTER_LEGACY_MODEL_ID "LightGW-ZR-C6"
#define AQARA_CLUSTER_LUMI            0xFCC0
#define AQARA_ATTR_MODE               0x0009
#define AQARA_MANUFACTURER_CODE       0x115F
