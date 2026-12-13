#pragma once

#include <Arduino.h>

void sys_perf_init();
void sys_perf_loop();
void sys_perf_reset_cpu_peak();
String sys_perf_json();
