#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/queue.h>

enum class EyeMood : uint8_t {
    NEUTRAL = 0,
    HAPPY,
    EXCITED,
    LOVE,
    CURIOUS,
    CONFUSED,
    LISTENING,
    SPEAKING,
    SLEEPY,
    SAD,
    FRUSTRATED,
    HUNGRY,
    STARTLED,
    ANGRY
};

enum class RobotMode : uint8_t {
    SAFETY_OVERRIDE = 0,
    ONLINE_AGENT,
    OFFLINE_PET
};

enum class EventType : uint8_t {
    CLIFF = 0,
    PICKED_UP,
    PETTED,
    OBSTACLE
};

struct RobotEvent {
    EventType type;
    uint8_t mask;
    bool flag;
    uint32_t ms;
    uint16_t mm;
};

struct RobotSharedState {
    SemaphoreHandle_t mutex = nullptr;
    QueueHandle_t event_queue = nullptr;

    RobotMode mode = RobotMode::OFFLINE_PET;
    bool net_online = false;
    uint32_t last_net_hb_ms = 0;

    bool safety_override = false;
    uint8_t cliff_mask = 0;
    bool picked_up = false;

    int head_deg = 0;
    int lift_deg = 0;
    float vbat = 0.0f;
    uint16_t tof_mm = 9999;

    uint32_t last_interaction_ms = 0;
};

extern RobotSharedState g_state;

inline void robot_state_init() {
    g_state.mutex = xSemaphoreCreateMutex();
    g_state.event_queue = xQueueCreate(16, sizeof(RobotEvent));
    g_state.last_interaction_ms = millis();
}

inline void robot_enqueue_event(const RobotEvent& evt) {
    if (g_state.event_queue != nullptr) {
        xQueueSend(g_state.event_queue, &evt, 0);
    }
}

inline const char* robot_mode_str(RobotMode mode) {
    switch (mode) {
        case RobotMode::SAFETY_OVERRIDE: return "SAFETY";
        case RobotMode::ONLINE_AGENT:    return "ONLINE";
        case RobotMode::OFFLINE_PET:     return "OFFLINE";
        default:                         return "OFFLINE";
    }
}

inline EyeMood parse_eye_mood(const char* name) {
    if (!name) return EyeMood::NEUTRAL;
    if (strcmp(name, "happy") == 0)      return EyeMood::HAPPY;
    if (strcmp(name, "excited") == 0)    return EyeMood::EXCITED;
    if (strcmp(name, "love") == 0)       return EyeMood::LOVE;
    if (strcmp(name, "curious") == 0)    return EyeMood::CURIOUS;
    if (strcmp(name, "confused") == 0)   return EyeMood::CONFUSED;
    if (strcmp(name, "listening") == 0)  return EyeMood::LISTENING;
    if (strcmp(name, "speaking") == 0)   return EyeMood::SPEAKING;
    if (strcmp(name, "sleepy") == 0)     return EyeMood::SLEEPY;
    if (strcmp(name, "sad") == 0)        return EyeMood::SAD;
    if (strcmp(name, "frustrated") == 0) return EyeMood::FRUSTRATED;
    if (strcmp(name, "hungry") == 0)     return EyeMood::HUNGRY;
    if (strcmp(name, "startled") == 0)   return EyeMood::STARTLED;
    if (strcmp(name, "angry") == 0)      return EyeMood::ANGRY;
    return EyeMood::NEUTRAL;
}
