from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PAGE = (ROOT / "main/web/index.html").read_text(encoding="utf-8")
SERVER = (ROOT / "main/web_server.c").read_text(encoding="utf-8")
RAINMAKER = (ROOT / "extensions/rainmaker/rainmaker_extension.c").read_text(encoding="utf-8")

# Periodic dashboard traffic must be serialized.  The ESP32-C6 FULL image has
# limited free internal RAM and overlapping cJSON responses can otherwise make
# httpd fail while an RF433 status request is being sent.
assert "pollRequestBusy" in PAGE
assert "statusRefreshBusy" in PAGE
assert "extensionsRefreshBusy" in PAGE
assert "resourcesRefreshBusy" in PAGE
assert "document.hidden" in PAGE
assert "finally{pollRequestBusy=false" in PAGE

# The full API remains available for diagnostics/compatibility, while normal
# polling explicitly asks for bounded responses without schedule/history/raw
# waveform payloads on every refresh.
assert "'/api/status?compact=1'" in PAGE
assert "'/api/extensions?compact=1'" in PAGE
assert "?compact=1" in PAGE
assert SERVER.count('httpd_query_key_value(query, "compact"') >= 3
assert "compact ? NULL : cJSON_AddArrayToObject(root, \"schedules\")" in SERVER
assert "api('/api/status')" not in PAGE and "'/api/status?compact=1&logs=1'" in PAGE
assert "activeTab==='schedules'&&currentStage>=4&&!scheduleLoaded" in PAGE
assert "Array.isArray(schedules)" in PAGE and "if(!scheduleLoaded)return;" in PAGE
schedule = SERVER.split("static esp_err_t schedule_get", 1)[1].split("static esp_err_t schedule_post", 1)[0]
assert "authorized(req)" in schedule and "settings_copy(&cfg)" in schedule
assert '"/api/schedule", .method = HTTP_GET, .handler = schedule_get' in SERVER
assert "httpd_resp_send_chunk(req, record, length)" in schedule and "cJSON" not in schedule
assert '"web_status_no_memory"' in SERVER
assert "compact ? NULL : cJSON_AddArrayToObject(bh, \"history\")" in SERVER
assert "compact ? NULL : cJSON_AddArrayToObject(sht, \"history\")" in SERVER
assert 'add_rf433_frame_json(root, "last_frame", &status.last_frame, !compact)' in SERVER

# Failed/offline RainMaker must not allocate and serialize an environment JSON
# report every 30 seconds when MQTT has not been initialized.
assert "bool online = s_status.online" in RAINMAKER
assert "if (online && s_control.environment_available" in RAINMAKER

print("WEB_POLLING_CONTRACT PASS")
