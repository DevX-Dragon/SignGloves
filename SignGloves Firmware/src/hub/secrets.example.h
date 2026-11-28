// Copy to secrets.h (git-ignored) if you want credentials baked into the firmware.
// You can ALSO just type them into the web UI (Settings) — that is stored in flash (NVS) and survives reflashing.
#pragma once
#define SECRET_WIFI_SSID "my-router"
#define SECRET_WIFI_PASS "my-password"
#define SECRET_HC_KEY    "sk-hc-v1-..."     // https://ai.hackclub.com  -> sign in -> create key
