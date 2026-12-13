#pragma once

#include <Arduino.h>
#include "robot_state.h"

void motion_safety_init();
bool motion_drive(int left, int right, uint32_t ms);
void motion_stop();
void motion_set_head(int deg);
void motion_set_lift(int deg);
void feedback_chirp(EyeMood mood);
void feedback_purr(uint32_t ms);
uint16_t sensor_read_tk57_raw();
void task_safety(void* param);
