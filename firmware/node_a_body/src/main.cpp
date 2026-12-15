#include <Arduino.h>
#include "config.h"
#include "robot_state.h"
#include "eyes_lvgl.h"
#include "mood_leds.h"
#include "motion_safety.h"
#include "uart_link.h"
#include "uart_ota.h"

RobotSharedState g_state;

namespace {

void task_eyes(void* param) {
    (void)param;
    for (;;) {
        eyes_update();
        mood_leds_update(eyes_get_mood());
        vTaskDelay(pdMS_TO_TICKS(16)); // ~60 FPS
    }
}

void task_pet_bt(void* param) {
    (void)param;
    uint32_t next_wander_ms = 4000;

    for (;;) {
        uint32_t now = millis();
        RobotMode mode = RobotMode::OFFLINE_PET;
        float vbat = 0.0f;
        uint16_t tof_mm = 9999;
        uint32_t last_interact = 0;

        if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            mode = g_state.mode;
            vbat = g_state.vbat;
            tof_mm = g_state.tof_mm;
            last_interact = g_state.last_interaction_ms;
            now = millis();
            xSemaphoreGive(g_state.mutex);
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        if (mode == RobotMode::OFFLINE_PET && !uart_ota_is_active()) {
            // Sleepy (critical low battery or idle > 2 min) or Hungry (<20% LiPo)
            float cell_v = (vbat > 5.0f) ? (vbat * 0.5f) : vbat;
            uint32_t idle_elapsed = now - last_interact;
            if ((vbat > 1.0f && vbat < LOW_BATTERY_V) ||
                (idle_elapsed > IDLE_SLEEPY_MS)) {
                eyes_set_mood(EyeMood::SLEEPY, 2000);
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
            if (vbat > 1.0f && cell_v < 3.55f) {
                eyes_set_mood(EyeMood::HUNGRY, 2500);
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }

            if (tof_mm < OBSTACLE_MM) {
                eyes_set_mood(EyeMood::CURIOUS, 1000);
#if MOBILITY_ENABLED
                motion_drive(-90, 90, 350);
#endif
                next_wander_ms = now + 3500;
            } else if (static_cast<int32_t>(now - next_wander_ms) >= 0) {
                next_wander_ms = now + 5000 + (esp_random() % 5000);
                uint32_t roll = esp_random() % 4;
                if (roll == 0) {
                    eyes_set_mood(EyeMood::CURIOUS, 1500);
#if MOBILITY_ENABLED
                    motion_set_head(15);
                    motion_drive(95, 95, 450);
#endif
                } else if (roll == 1) {
#if MOBILITY_ENABLED
                    motion_drive(-85, 85, 300);
#else
                    eyes_set_mood(EyeMood::HAPPY, 1200);
#endif
                } else {
#if MOBILITY_ENABLED
                    motion_set_head(0);
#endif
                    eyes_set_mood(EyeMood::NEUTRAL, 0);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

} // namespace

void setup() {
    // Wi-Fi MUST remain disabled on Node A; stop Bluetooth radio as well
    btStop();
    Serial.begin(115200);

    robot_state_init();
    eyes_init();
    mood_leds_init();
    motion_safety_init();
    uart_link_init();

    // Priority order: Safety (5) > UART (3) > Offline Pet BT (2) > LVGL Eyes (1)
    xTaskCreatePinnedToCore(task_safety, "task_safety", 4096, nullptr, 5, nullptr, 1);
    xTaskCreatePinnedToCore(task_uart,   "task_uart",   8192, nullptr, 3, nullptr, 0);
    xTaskCreatePinnedToCore(task_pet_bt, "task_pet_bt", 3072, nullptr, 2, nullptr, 0);
    xTaskCreatePinnedToCore(task_eyes,   "task_eyes",   8192, nullptr, 1, nullptr, 1);
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
