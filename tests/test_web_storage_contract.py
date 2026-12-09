#!/usr/bin/env python3
"""Source-level API/UI contract checks that need no target hardware."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
server = (ROOT / "main/web_server.c").read_text(encoding="utf-8")
page = (ROOT / "main/web/index.html").read_text(encoding="utf-8")

wifi = (ROOT / "main/wifi_manager.c").read_text(encoding="utf-8")
provision = server.split("static esp_err_t provision_post(", 1)[1].split("\n}", 1)[0]
reconfigure = server.split("static esp_err_t wifi_reconfigure_post(", 1)[1].split("\n}", 1)[0]
trial = wifi.split("esp_err_t wifi_manager_test_credentials(", 1)[1].split("\n}", 1)[0]

checks = {
    "new Wi-Fi is verified before persisting any settings":
        0 < provision.index("wifi_manager_test_credentials(")
        < provision.index("if (err != ESP_OK)")
        < provision.index("settings_save_device_name(")
        < provision.index("settings_save_wifi("),
    "existing administrator survives provisioning":
        "bool first_setup = !settings_get()->auth_configured;" in provision
        and "if (first_setup) {" in provision and "settings_save_admin(" in provision,
    "reconfiguration does not erase credentials or reboot":
        "enter_wifi_provisioning_task" in reconfigure
        and "settings_clear_wifi" not in reconfigure and "restart_task" not in reconfigure,
    "trial waits for IP and restores AP mode":
        "WIFI_STORAGE_RAM" in wifi and "IP_EVENT_STA_GOT_IP" in wifi
        and "WIFI_TRIAL_IP_BIT" in trial and "esp_wifi_set_mode(WIFI_MODE_AP)" in trial,
    "unauthenticated setup is restricted to the AP address":
        "!settings_get()->auth_configured && is_provisioning_request(req)" in server,
    "BOOT long press shares the reconfiguration entry point":
        "APP_PROVISION_BUTTON_HOLD_MS" in wifi and "wifi_manager_enter_provisioning();" in wifi,

    "authenticated factory-reset handler": "factory_reset_post" in server and "if (!authorized(req))" in server,
    "exact destructive confirmation": 'strcmp(confirm->valuestring, "ERASE_ALL_USER_DATA")' in server,
    "NVS statistics endpoint": '"storage"' in server and '"free_entries"' in server,
    "write error counters": '"write_failures"' in server and '"corruption_events"' in server,
    "UI confirmation prompt": "ERASE_ALL_USER_DATA" in page,
    "UI NVS capacity fields": "NVS" in page and "free_entries" in page,
}

failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(f"WEB_STORAGE_CONTRACT {'PASS' if ok else 'FAIL'}: {name}")
if failed:
    raise SystemExit(1)
