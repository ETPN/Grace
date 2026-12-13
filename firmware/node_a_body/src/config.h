#pragma once

#include <stdint.h>

// Hardware & Behavior Defaults for Node A
// Edit these as you move from Phase 1 (Face & Connectivity) to Phase 2 (Mobility & Navigation).

constexpr int DISPLAY_WIDTH  = 240;
constexpr int DISPLAY_HEIGHT = 240;
constexpr int DISPLAY_ROTATION = 0;
constexpr uint32_t DEFAULT_EYE_COLOR_HEX = 0x00E5FF; // Cyan (0x00FF66 Green, 0xFFB300 Amber, 0xC060FF Purple)

// Phase 1 vs Phase 2 feature toggles
#define MOBILITY_ENABLED           0  // 0 = Phase 1 (Face & Connectivity), 1 = Phase 2 (TB6612FNG + TT motors)
#define SERVOS_ENABLED             0  // 0 = No servos (keeps GPIO 19/38 free for 8x WS2812B mood strip)
#define MOOD_LEDS_ENABLED          1  // 8x WS2812B RGB LED stick emotion backpack
constexpr uint8_t MOOD_LED_COUNT      = 8;
constexpr uint8_t MOOD_LED_BRIGHTNESS = 45;

#define TINKERBLOCK_BUZZER_ENABLED 1  // TK37 passive buzzer chirps (active when MOBILITY_ENABLED == 0)
#define TINKERBLOCK_PURR_ENABLED   1  // TK30 vibration motor purr on pet (active when MOBILITY_ENABLED == 0)

// Cliff Sensor configuration
// Set CLIFF_SENSORS_ENABLED to 1 once LM393 IR modules (or TK57) are wired.
#define CLIFF_SENSORS_ENABLED     0
#define CLIFF_MODE_DIGITAL        0
#define CLIFF_MODE_TK57_ANALOG    1
#define CLIFF_SENSOR_MODE         CLIFF_MODE_DIGITAL
#define CLIFF_DIGITAL_ACTIVE_HIGH 1  // 1 = LM393 IR module (HIGH over cliff, LOW on desk), 0 = active-LOW
constexpr uint16_t TK57_ANALOG_THRESHOLD = 1800;
#define TK57_TRIGGER_ABOVE        1

// Touch configuration: 1 = TK43 TTP223 digital active-HIGH, 0 = bare-wire capacitive touchRead()
#define TOUCH_MODE_TK43_DIGITAL 1

// IMU selection (1 = MPU6050 GY-521 at 0x68, 0 = disabled/stub)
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
// Option A (1S 3.7V 3000mAh LiPo + Teyleten 5V 2A UPS): LOW_BATTERY_V = 3.4f (10k/10k divider -> 2.0f)
constexpr float VBAT_DIVIDER_RATIO       = 2.0f;
constexpr float LOW_BATTERY_V            = 3.4f;
constexpr uint32_t IDLE_SLEEPY_MS        = 120000;

// Servo Angle Limits (when SERVOS_ENABLED == 1)
constexpr int HEAD_MIN_DEG = -20;
constexpr int HEAD_MAX_DEG = 45;
constexpr int LIFT_MIN_DEG = 0;
constexpr int LIFT_MAX_DEG = 90;
