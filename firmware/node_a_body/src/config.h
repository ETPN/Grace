#pragma once

#include <stdint.h>

// Hardware & Behavior Defaults for Node A
// Edit these as you move from Phase 1 (Face & Connectivity) to Phase 2 (Mobility & Navigation).

constexpr int DISPLAY_WIDTH  = 240;
constexpr int DISPLAY_HEIGHT = 240;
constexpr int DISPLAY_ROTATION = 0;

// Phase 1 vs Phase 2 feature toggles
#define MOBILITY_ENABLED           0  // 0 = Phase 1 (Face & Connectivity), 1 = Phase 2 (TB6612FNG + 1S Servos)
#define TINKERBLOCK_BUZZER_ENABLED 1  // TK37 passive buzzer chirps (active when MOBILITY_ENABLED == 0)
#define TINKERBLOCK_PURR_ENABLED   1  // TK30 vibration motor purr on pet (active when MOBILITY_ENABLED == 0)

// Cliff Sensor configuration
// Set CLIFF_SENSORS_ENABLED to 1 once TK57 (or 4x digital cliff IR) is wired.
#define CLIFF_SENSORS_ENABLED  0
#define CLIFF_MODE_DIGITAL     0
#define CLIFF_MODE_TK57_ANALOG 1
#define CLIFF_SENSOR_MODE      CLIFF_MODE_TK57_ANALOG
constexpr uint16_t TK57_ANALOG_THRESHOLD = 1800;
#define TK57_TRIGGER_ABOVE     1  // 1 = trigger when analogRead > threshold, 0 = trigger when < threshold

// Touch configuration: 1 = TK43 TTP223 digital active-HIGH, 0 = bare-wire capacitive touchRead()
#define TOUCH_MODE_TK43_DIGITAL 1

// IMU selection (1 = MPU6050 at 0x68, 0 = disabled/stub)
#define IMU_TYPE_MPU6050 1
constexpr uint8_t MPU6050_ADDR = 0x68;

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
// Option A (1S LiPo 3.7V nominal / 3.3V logic): LOW_BATTERY_V = 3.4f (set 6.8f for 2S)
// Voltage divider: 33k top / 10k bottom -> (33 + 10) / 10 = 4.3 (or 1.0f for TK09 / direct)
constexpr float VBAT_DIVIDER_RATIO       = 4.3f;
constexpr float LOW_BATTERY_V            = 3.4f;
constexpr uint32_t IDLE_SLEEPY_MS        = 120000;

// Servo Angle Limits
constexpr int HEAD_MIN_DEG = -20;
constexpr int HEAD_MAX_DEG = 45;
constexpr int LIFT_MIN_DEG = 0;
constexpr int LIFT_MAX_DEG = 90;
