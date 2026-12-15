#pragma once

#include <Arduino.h>

bool audio_i2s_init();
bool audio_i2s_is_ready();
size_t audio_read_mic_20ms(int16_t* out_320);
size_t audio_write_speaker(const uint8_t* pcm, size_t len);
size_t audio_write_speaker_all(const uint8_t* pcm, size_t len);
void audio_play_chime(bool ascending);
