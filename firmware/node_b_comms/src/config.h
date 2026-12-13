#pragma once

#include <stdint.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.h.example"
#endif

constexpr uint32_t UART1_BAUD          = 1000000;
constexpr uint32_t MIC_SAMPLE_RATE     = 16000;
constexpr uint32_t AMP_SAMPLE_RATE     = 24000;
constexpr uint32_t MIC_CHUNK_SAMPLES   = 320; // 20 ms at 16 kHz = 640 bytes
constexpr uint32_t CAMERA_INTERVAL_MS  = 1000;
constexpr uint32_t NET_HEARTBEAT_MS    = 2000;

constexpr uint8_t WS_FRAME_PCM  = 0x01;
constexpr uint8_t WS_FRAME_JPEG = 0x02;
