#pragma once

#include <Arduino.h>

void direct_ai_init();
void direct_ai_loop();
String direct_ai_prompt(const char* prompt);
String direct_ai_prompt_audio(const uint8_t* wav_bytes, size_t wav_len);
void direct_ai_handle_event(const char* evt_json);
