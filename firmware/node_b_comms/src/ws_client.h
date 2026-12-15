#pragma once

#include <Arduino.h>

void ws_client_init_mutex();
void ws_client_init(const char* host, uint16_t port, const char* path);
void ws_client_loop();
bool ws_client_is_connected();
bool ws_send_pcm_frame(const int16_t* samples, size_t sample_count);
bool ws_send_jpeg_frame(const uint8_t* jpeg, size_t len);
bool ws_send_text_line(const char* line);
void ws_send_net_status(bool online);
