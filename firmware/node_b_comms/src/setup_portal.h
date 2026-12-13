#pragma once

#include <Arduino.h>

struct DeviceConfig {
    String wifi_ssid;
    String wifi_pass;
    String conn_mode;   // "relay" or "direct"
    String relay_host;
    uint16_t relay_port = 8765;
    String ai_provider; // "openai_compat", "gemini", "anthropic"
    String ai_api_key;
    String ai_base_url;
    String ai_model;
    String eye_color;   // "#00E5FF"
    String music_service; // "ytmusic", "spotify", "pandora", "auto"
    String music_browser; // "chrome", "edge", "firefox", "brave", ""
    String music_output;  // "robot" or "pc"
    String radio_station; // "lofi", "chill", "jazz", "none", or custom URL
};

void setup_portal_init();
void setup_portal_loop();
bool setup_portal_sta_connected();
bool setup_portal_ap_active();
const DeviceConfig& setup_portal_config();
void setup_portal_update_node_a_stat(const char* line);
