#pragma once

#include <Arduino.h>

void grace_ota_init();
void grace_ota_on_uart_line(const char* line);
bool grace_ota_check_now(String& err_out);
bool grace_ota_start_install(String& err_out);
String grace_ota_status_json();
bool grace_ota_is_busy();
bool grace_ota_try_begin_manual();
void grace_ota_end_manual();
