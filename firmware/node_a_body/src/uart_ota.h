#pragma once

#include <stdint.h>

bool uart_ota_is_active();
void uart_ota_handle_begin(uint32_t size, const char* sha256_hex);
void uart_ota_handle_chunk(int32_t idx, const char* b64_data);
void uart_ota_handle_end();
void uart_ota_handle_abort();
void uart_ota_tick();
