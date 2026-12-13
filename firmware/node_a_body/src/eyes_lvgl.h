#pragma once

#include "robot_state.h"

void eyes_init();
void eyes_set_mood(EyeMood mood, uint32_t duration_ms = 0);
EyeMood eyes_get_mood();
void eyes_set_color(uint32_t rgb_hex);
void eyes_set_brightness(uint8_t pct);
void eyes_show_text(const char* text, uint32_t duration_ms = 0);
void eyes_update();
