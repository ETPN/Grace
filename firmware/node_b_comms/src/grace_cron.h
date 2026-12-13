#pragma once

#include <Arduino.h>

void grace_cron_init();
void grace_cron_loop();

bool grace_cron_set_tz(const String& tz);
String grace_cron_get_tz();
String grace_cron_time_string();
String grace_cron_short_time();
bool grace_cron_is_synced();

uint32_t grace_cron_add_timer(uint32_t delay_seconds, const String& message, const String& mood = "happy");
uint32_t grace_cron_add_daily(int hour, int minute, const String& message, const String& mood = "happy");
bool grace_cron_delete(uint32_t id);
void grace_cron_clear_daily();
String grace_cron_list_json();
