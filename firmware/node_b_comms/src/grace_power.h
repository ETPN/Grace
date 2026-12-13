#pragma once

#include <Arduino.h>

void grace_power_init();
void grace_power_loop();

bool grace_power_set_profile(const String& profile);
void grace_power_set_auto_saver(bool enabled);
void grace_power_update_vbat(float vbat);

bool grace_power_set_reading_speed(const String& spd);
String grace_power_get_reading_speed();
void grace_power_set_desk_clock(bool enabled);
bool grace_power_get_desk_clock();
String grace_display_json();

String grace_power_get_profile();
String grace_power_get_effective_profile();
bool grace_power_get_auto_saver();
bool grace_power_is_auto_saver_active();
int grace_power_get_battery_pct();
float grace_power_get_vbat();
String grace_power_get_vbat_source();
float grace_power_get_wifi_tx_dbm();
bool grace_power_get_wifi_sleep();
String grace_power_json();
