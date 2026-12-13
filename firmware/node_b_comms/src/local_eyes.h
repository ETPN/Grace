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
void local_eyes_set_backlight_pct(uint8_t pct);
uint8_t local_eyes_get_backlight_pct();
bool local_eyes_is_idle_sleepy();
void local_eyes_set_frame_delay_ms(uint32_t ms);
uint32_t local_eyes_get_frame_delay_ms();
uint32_t local_eyes_get_spi_mhz();
void local_eyes_set_reading_speed(const char* mode);
const char* local_eyes_get_reading_speed();
void local_eyes_set_desk_clock(bool enabled);
bool local_eyes_get_desk_clock();
