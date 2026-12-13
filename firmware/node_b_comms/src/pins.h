#pragma once

// Node B: Comms, Audio & Vision (ESP32-S3 N16R8, Wi-Fi ON)
// Forbidden GPIOs: 0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48

constexpr bool is_allowed_gpio(int pin) {
    return pin >= 0 && pin <= 48 &&
           pin != 0 && pin != 3 && pin != 19 && pin != 20 &&
           !(pin >= 26 && pin <= 37) &&
           pin != 43 && pin != 44 && pin != 45 && pin != 46 && pin != 48;
}

// Camera (OV2640 DVP — Freenove ESP32-S3-CAM compatible)
constexpr int PIN_CAM_SIOD  = 4;
constexpr int PIN_CAM_SIOC  = 5;
constexpr int PIN_CAM_VSYNC = 6;
constexpr int PIN_CAM_HREF  = 7;
constexpr int PIN_CAM_XCLK  = 15;
constexpr int PIN_CAM_PCLK  = 13;
constexpr int PIN_CAM_D0    = 11; // Y2
constexpr int PIN_CAM_D1    = 9;  // Y3
constexpr int PIN_CAM_D2    = 8;  // Y4
constexpr int PIN_CAM_D3    = 10; // Y5
constexpr int PIN_CAM_D4    = 12; // Y6
constexpr int PIN_CAM_D5    = 18; // Y7
constexpr int PIN_CAM_D6    = 17; // Y8
constexpr int PIN_CAM_D7    = 16; // Y9
constexpr int PIN_CAM_PWDN  = -1; // Tied to GND in hardware
constexpr int PIN_CAM_RESET = -1; // Tied to 3.3V via 10k in hardware

// Mic (INMP441, I2S0: 16 kHz, 16-bit mono, L/R tied to GND)
constexpr int PIN_MIC_SCK = 39;
constexpr int PIN_MIC_WS  = 40;
constexpr int PIN_MIC_SD  = 41;

// Amp (NULLLAB NS4168 / MAX98357A, I2S1: 24 kHz, 16-bit mono; tie NS4168 CTRL to 3.3V)
constexpr int PIN_AMP_BCLK = 1;
constexpr int PIN_AMP_LRC  = 2;
constexpr int PIN_AMP_DIN  = 42;

// Inter-ESP32 UART1 (crossed with Node A, 1,000,000 baud, 8N1)
constexpr int PIN_UART1_TX = 47; // -> Node A RX (GPIO 7)
constexpr int PIN_UART1_RX = 21; // <- Node A TX (GPIO 47)

// Spare GPIOs
constexpr int PIN_FREE_1 = 14;
constexpr int PIN_FREE_2 = 38;

// Compile-time safety verification against forbidden ESP32-S3 N16R8 GPIOs
static_assert(is_allowed_gpio(PIN_CAM_SIOD), "Forbidden GPIO: PIN_CAM_SIOD");
static_assert(is_allowed_gpio(PIN_CAM_SIOC), "Forbidden GPIO: PIN_CAM_SIOC");
static_assert(is_allowed_gpio(PIN_CAM_VSYNC), "Forbidden GPIO: PIN_CAM_VSYNC");
static_assert(is_allowed_gpio(PIN_CAM_HREF), "Forbidden GPIO: PIN_CAM_HREF");
static_assert(is_allowed_gpio(PIN_CAM_XCLK), "Forbidden GPIO: PIN_CAM_XCLK");
static_assert(is_allowed_gpio(PIN_CAM_PCLK), "Forbidden GPIO: PIN_CAM_PCLK");
static_assert(is_allowed_gpio(PIN_CAM_D0), "Forbidden GPIO: PIN_CAM_D0");
static_assert(is_allowed_gpio(PIN_CAM_D1), "Forbidden GPIO: PIN_CAM_D1");
static_assert(is_allowed_gpio(PIN_CAM_D2), "Forbidden GPIO: PIN_CAM_D2");
static_assert(is_allowed_gpio(PIN_CAM_D3), "Forbidden GPIO: PIN_CAM_D3");
static_assert(is_allowed_gpio(PIN_CAM_D4), "Forbidden GPIO: PIN_CAM_D4");
static_assert(is_allowed_gpio(PIN_CAM_D5), "Forbidden GPIO: PIN_CAM_D5");
static_assert(is_allowed_gpio(PIN_CAM_D6), "Forbidden GPIO: PIN_CAM_D6");
static_assert(is_allowed_gpio(PIN_CAM_D7), "Forbidden GPIO: PIN_CAM_D7");
static_assert(is_allowed_gpio(PIN_MIC_SCK), "Forbidden GPIO: PIN_MIC_SCK");
static_assert(is_allowed_gpio(PIN_MIC_WS), "Forbidden GPIO: PIN_MIC_WS");
static_assert(is_allowed_gpio(PIN_MIC_SD), "Forbidden GPIO: PIN_MIC_SD");
static_assert(is_allowed_gpio(PIN_AMP_BCLK), "Forbidden GPIO: PIN_AMP_BCLK");
static_assert(is_allowed_gpio(PIN_AMP_LRC), "Forbidden GPIO: PIN_AMP_LRC");
static_assert(is_allowed_gpio(PIN_AMP_DIN), "Forbidden GPIO: PIN_AMP_DIN");
static_assert(is_allowed_gpio(PIN_UART1_TX), "Forbidden GPIO: PIN_UART1_TX");
static_assert(is_allowed_gpio(PIN_UART1_RX), "Forbidden GPIO: PIN_UART1_RX");
static_assert(is_allowed_gpio(PIN_FREE_1), "Forbidden GPIO: PIN_FREE_1");
static_assert(is_allowed_gpio(PIN_FREE_2), "Forbidden GPIO: PIN_FREE_2");
#ifdef VBAT_ADC_PIN
static_assert(is_allowed_gpio(VBAT_ADC_PIN), "Forbidden GPIO: VBAT_ADC_PIN");
#endif
