#pragma once

// Node A: Body & Reflexes (Wi-Fi OFF)
// Supports both AITRIP ESP-WROOM-32 (30-pin) and Lonely Binary ESP32-S3 N16R8.

#if defined(CONFIG_IDF_TARGET_ESP32S3)

// Forbidden GPIOs on ESP32-S3 N16R8: 0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48
constexpr bool is_allowed_gpio(int pin) {
    return pin >= 0 && pin <= 48 &&
           pin != 0 && pin != 3 && pin != 19 && pin != 20 &&
           !(pin >= 26 && pin <= 37) &&
           pin != 43 && pin != 44 && pin != 45 && pin != 46 && pin != 48;
}

// Display (GC9A01 1.28" Round IPS over SPI2/FSPI)
constexpr int PIN_TFT_CS   = 10;
constexpr int PIN_TFT_MOSI = 11;
constexpr int PIN_TFT_SCLK = 12;
constexpr int PIN_TFT_DC   = 13;
constexpr int PIN_TFT_RST  = 14;
constexpr int PIN_TFT_BLK  = 21;

// Motors (TB6612FNG)
constexpr int PIN_MOTOR_PWMA = 4;
constexpr int PIN_MOTOR_AIN1 = 5;
constexpr int PIN_MOTOR_AIN2 = 6;
constexpr int PIN_MOTOR_BIN1 = 15;
constexpr int PIN_MOTOR_BIN2 = 16;
constexpr int PIN_MOTOR_PWMB = 17;

// Servos (50 Hz LEDC PWM)
constexpr int PIN_SERVO_HEAD = 18;
constexpr int PIN_SERVO_LIFT = 38;

// I2C Bus (400 kHz: VL53L0X ToF + MPU6050 IMU)
constexpr int PIN_I2C_SDA = 8;
constexpr int PIN_I2C_SCL = 9;

// Cliff Sensors (4x IR, active-LOW)
constexpr int PIN_CLIFF_FL = 39;
constexpr int PIN_CLIFF_FR = 40;
constexpr int PIN_CLIFF_RL = 41;
constexpr int PIN_CLIFF_RR = 42;

// Touch & Battery ADC
constexpr int PIN_PET_TOUCH = 2;
constexpr int PIN_VBAT_ADC  = 1;

// Inter-ESP32 UART1 (1,000,000 baud, 8N1)
constexpr int PIN_UART1_TX = 47;
constexpr int PIN_UART1_RX = 7;

// Phase 1 TinkerBlock feedback (reuses motor pins cleanly when MOBILITY_ENABLED == 0)
constexpr int PIN_BUZZER    = 4; // TK37 passive buzzer
constexpr int PIN_VIBRATION = 5; // TK30 vibration motor

// 8x WS2812B RGB LED Emotion Backpack (active when SERVOS_ENABLED == 0)
constexpr int PIN_MOOD_LEDS = 38;

static_assert(is_allowed_gpio(PIN_TFT_BLK), "Forbidden GPIO: PIN_TFT_BLK");

#else // AITRIP ESP-WROOM-32 (30-pin Classic ESP32)

// Forbidden/unavailable GPIOs on 30-pin ESP-WROOM-32:
// 0, 1, 3 (boot/UART0), 6-11 (internal flash), 20, 24, 28-31, 37, 38 (not exposed)
constexpr bool is_allowed_gpio(int pin) {
    return pin >= 0 && pin <= 39 &&
           pin != 0 && pin != 1 && pin != 3 &&
           !(pin >= 6 && pin <= 11) &&
           pin != 20 && pin != 24 &&
           !(pin >= 28 && pin <= 31) &&
           pin != 37 && pin != 38;
}

// Display (GC9A01 1.28" Round IPS over VSPI; 7-pin Teyleten module ties BLK internally)
constexpr int PIN_TFT_CS   = 5;
constexpr int PIN_TFT_MOSI = 23;
constexpr int PIN_TFT_SCLK = 18;
constexpr int PIN_TFT_DC   = 2;
constexpr int PIN_TFT_RST  = 4;
constexpr int PIN_TFT_BLK  = -1;

// Motors (TB6612FNG)
constexpr int PIN_MOTOR_PWMA = 25;
constexpr int PIN_MOTOR_AIN1 = 26;
constexpr int PIN_MOTOR_AIN2 = 27;
constexpr int PIN_MOTOR_BIN1 = 14;
constexpr int PIN_MOTOR_BIN2 = 12;
constexpr int PIN_MOTOR_PWMB = 13;

// Servos (50 Hz LEDC PWM)
constexpr int PIN_SERVO_HEAD = 19;
constexpr int PIN_SERVO_LIFT = 15;

// I2C Bus (400 kHz: VL53L0X ToF + MPU6050 IMU)
constexpr int PIN_I2C_SDA = 21;
constexpr int PIN_I2C_SCL = 22;

// Cliff Sensors (4x IR, active-LOW on input-only GPIOs; requires external pull-up or push-pull IR module)
constexpr int PIN_CLIFF_FL = 34;
constexpr int PIN_CLIFF_FR = 35;
constexpr int PIN_CLIFF_RL = 36;
constexpr int PIN_CLIFF_RR = 39;

// Touch & Battery ADC
constexpr int PIN_PET_TOUCH = 33; // Touch8
constexpr int PIN_VBAT_ADC  = 32; // ADC1_CH4

// Inter-ESP32 UART1 (1,000,000 baud, crossed with Node B ESP32-S3 TX=47 / RX=21)
constexpr int PIN_UART1_RX = 16; // <- Node B TX (GPIO 47)
constexpr int PIN_UART1_TX = 17; // -> Node B RX (GPIO 21)

// Phase 1 TinkerBlock feedback (reuses motor pins cleanly when MOBILITY_ENABLED == 0)
constexpr int PIN_BUZZER    = 25; // TK37 passive buzzer
constexpr int PIN_VIBRATION = 26; // TK30 vibration motor

// 8x WS2812B RGB LED Emotion Backpack (active when SERVOS_ENABLED == 0)
constexpr int PIN_MOOD_LEDS = 19;

#endif

// Compile-time safety verification against forbidden GPIOs
static_assert(is_allowed_gpio(PIN_TFT_CS), "Forbidden GPIO: PIN_TFT_CS");
static_assert(is_allowed_gpio(PIN_TFT_MOSI), "Forbidden GPIO: PIN_TFT_MOSI");
static_assert(is_allowed_gpio(PIN_TFT_SCLK), "Forbidden GPIO: PIN_TFT_SCLK");
static_assert(is_allowed_gpio(PIN_TFT_DC), "Forbidden GPIO: PIN_TFT_DC");
static_assert(is_allowed_gpio(PIN_TFT_RST), "Forbidden GPIO: PIN_TFT_RST");
static_assert(is_allowed_gpio(PIN_MOTOR_PWMA), "Forbidden GPIO: PIN_MOTOR_PWMA");
static_assert(is_allowed_gpio(PIN_MOTOR_AIN1), "Forbidden GPIO: PIN_MOTOR_AIN1");
static_assert(is_allowed_gpio(PIN_MOTOR_AIN2), "Forbidden GPIO: PIN_MOTOR_AIN2");
static_assert(is_allowed_gpio(PIN_MOTOR_BIN1), "Forbidden GPIO: PIN_MOTOR_BIN1");
static_assert(is_allowed_gpio(PIN_MOTOR_BIN2), "Forbidden GPIO: PIN_MOTOR_BIN2");
static_assert(is_allowed_gpio(PIN_MOTOR_PWMB), "Forbidden GPIO: PIN_MOTOR_PWMB");
static_assert(is_allowed_gpio(PIN_SERVO_HEAD), "Forbidden GPIO: PIN_SERVO_HEAD");
static_assert(is_allowed_gpio(PIN_SERVO_LIFT), "Forbidden GPIO: PIN_SERVO_LIFT");
static_assert(is_allowed_gpio(PIN_I2C_SDA), "Forbidden GPIO: PIN_I2C_SDA");
static_assert(is_allowed_gpio(PIN_I2C_SCL), "Forbidden GPIO: PIN_I2C_SCL");
static_assert(is_allowed_gpio(PIN_CLIFF_FL), "Forbidden GPIO: PIN_CLIFF_FL");
static_assert(is_allowed_gpio(PIN_CLIFF_FR), "Forbidden GPIO: PIN_CLIFF_FR");
static_assert(is_allowed_gpio(PIN_CLIFF_RL), "Forbidden GPIO: PIN_CLIFF_RL");
static_assert(is_allowed_gpio(PIN_CLIFF_RR), "Forbidden GPIO: PIN_CLIFF_RR");
static_assert(is_allowed_gpio(PIN_PET_TOUCH), "Forbidden GPIO: PIN_PET_TOUCH");
static_assert(is_allowed_gpio(PIN_VBAT_ADC), "Forbidden GPIO: PIN_VBAT_ADC");
static_assert(is_allowed_gpio(PIN_UART1_TX), "Forbidden GPIO: PIN_UART1_TX");
static_assert(is_allowed_gpio(PIN_UART1_RX), "Forbidden GPIO: PIN_UART1_RX");
static_assert(is_allowed_gpio(PIN_BUZZER), "Forbidden GPIO: PIN_BUZZER");
static_assert(is_allowed_gpio(PIN_VIBRATION), "Forbidden GPIO: PIN_VIBRATION");
static_assert(is_allowed_gpio(PIN_MOOD_LEDS), "Forbidden GPIO: PIN_MOOD_LEDS");
