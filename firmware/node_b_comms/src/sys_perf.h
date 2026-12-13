#pragma once

#include <Arduino.h>

void sys_perf_init();
void sys_perf_loop();
void sys_perf_reset_cpu_peak();
float sys_perf_get_temp_c();
String sys_perf_json();
