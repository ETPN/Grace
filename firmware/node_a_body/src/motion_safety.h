#pragma once

#include <Arduino.h>

void motion_safety_init();
bool motion_drive(int left, int right, uint32_t ms);
void motion_stop();
void motion_set_head(int deg);
void motion_set_lift(int deg);
void task_safety(void* param);
