#pragma once

#include <stddef.h>
#include <stdint.h>

void local_eyes_init();
void local_eyes_update();
void local_eyes_set_mood(const char* mood_str, uint32_t duration_ms = 0);
void local_eyes_set_color_hex(const char* hex_str);
void local_eyes_show_text(const char* text, uint32_t duration_ms = 0);
void local_eyes_handle_json(const char* line, size_t len);
uint16_t local_eyes_get_fps();
