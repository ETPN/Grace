#pragma once

#include <Arduino.h>

void grace_voice_init();
void grace_voice_loop();
void grace_voice_feed_pcm(const int16_t* samples, size_t count);
bool grace_voice_trigger_listen();
bool grace_voice_is_busy();
bool grace_voice_is_hybrid_ready();
bool grace_voice_speak(const String& text);
void grace_voice_set_config(bool hybrid_en, bool tts_en, bool vad_en);
String grace_voice_status_json();
