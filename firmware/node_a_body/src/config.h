#pragma once

#include <stdint.h>

// Hardware & Behavior Defaults for Node A
// Edit these after unboxing if your display or IMU differs.

constexpr int DISPLAY_WIDTH  = 240;
constexpr int DISPLAY_HEIGHT = 240;
constexpr int DISPLAY_ROTATION = 0;

// IMU selection (1 = MPU6050 at 0x68, 0 = disabled/stub)
#define IMU_TYPE_MPU6050 1
constexpr uint8_t MPU6050_ADDR = 0x68;

// Set to 0 during display-only bench testing before wiring IR cliff sensors
#define CLIFF_SENSORS_ENABLED 1

// Protocol & Safety Limits
constexpr uint32_t UART1_BAUD            = 1000000;
constexpr uint32_t MAX_DRIVE_MS          = 2000;
constexpr uint32_t HEARTBEAT_TIMEOUT_MS  = 5000;
constexpr uint32_t STAT_INTERVAL_MS      = 1000;

// Safety Thresholds
constexpr float TILT_PICKUP_DEG          = 45.0f;
constexpr float TILT_RECOVER_DEG         = 35.0f;
constexpr uint32_t SAFETY_RECOVER_MS     = 500;
constexpr uint16_t OBSTACLE_MM           = 80;

// Power & Offline Pet Thresholds
// Voltage divider: 33k top / 10k bottom -> (33 + 10) / 10 = 4.3
constexpr float VBAT_DIVIDER_RATIO       = 4.3f;
constexpr float LOW_BATTERY_V            = 6.8f;
constexpr uint32_t IDLE_SLEEPY_MS        = 120000;

// Servo Angle Limits
constexpr int HEAD_MIN_DEG = -20;
constexpr int HEAD_MAX_DEG = 45;
constexpr int LIFT_MIN_DEG = 0;
constexpr int LIFT_MAX_DEG = 90;
