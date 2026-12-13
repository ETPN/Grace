#pragma once

#include <Arduino.h>

void direct_ai_init();
void direct_ai_loop();
String direct_ai_prompt(const char* prompt);
void direct_ai_handle_event(const char* evt_json);
