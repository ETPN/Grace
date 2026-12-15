#include "motion_safety.h"
#include "uart_ota.h"
#include "pins.h"
#include "config.h"
#include "robot_state.h"
#include "eyes_lvgl.h"

#include <Wire.h>
#include <VL53L0X.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_struct.h>
#include <math.h>

#if defined(CONFIG_IDF_TARGET_ESP32S3) && CLIFF_SENSORS_ENABLED && (CLIFF_SENSOR_MODE == CLIFF_MODE_TK57_ANALOG)
#error "PIN_CLIFF_FL (GPIO 39) on ESP32-S3 does not support ADC; disable CLIFF_MODE_TK57_ANALOG or move to ADC1"
#endif

namespace {

// LEDC channel assignments
constexpr uint8_t CH_PWMA = 0;
constexpr uint8_t CH_PWMB = 1;
constexpr uint32_t MOTOR_PWM_HZ = 20000;
constexpr uint8_t MOTOR_PWM_BITS = 8;

constexpr uint8_t CH_SERVO_HEAD = 2;
constexpr uint8_t CH_SERVO_LIFT = 3;
constexpr uint32_t SERVO_PWM_HZ = 50;
constexpr uint8_t SERVO_PWM_BITS = 14;

constexpr uint8_t CH_VIBE   = 5;
constexpr uint8_t CH_BUZZER = 6;

SemaphoreHandle_t drive_mutex = nullptr;
portMUX_TYPE cliff_isr_mux = portMUX_INITIALIZER_UNLOCKED;

inline void lock_drive() {
    if (drive_mutex) xSemaphoreTake(drive_mutex, portMAX_DELAY);
}

inline void unlock_drive() {
    if (drive_mutex) xSemaphoreGive(drive_mutex);
}
volatile bool g_safety_override_fast = false;
int cur_left_cmd = 0;
int cur_right_cmd = 0;
uint32_t drive_stop_at_ms = 0;
uint32_t purr_stop_at_ms = 0;

uint8_t chirp_step = 0;
uint32_t chirp_f2 = 0;
uint32_t chirp_next_ms = 0;

volatile uint8_t cliff_isr_latch = 0;

VL53L0X tof_sensor;
bool tof_ready = false;
bool imu_ready = false;
float last_tilt_deg = 0.0f;

uint32_t touch_baseline = 0;
bool touch_active = false;
uint32_t touch_start_ms = 0;

void IRAM_ATTR on_cliff_isr() {
#if CLIFF_SENSORS_ENABLED && (CLIFF_SENSOR_MODE == CLIFF_MODE_DIGITAL)
    const int trig = CLIFF_DIGITAL_ACTIVE_HIGH ? 1 : 0;
    uint8_t m = 0;
    if (gpio_ll_get_level(&GPIO, static_cast<gpio_num_t>(PIN_CLIFF_FL)) == trig) m |= 0x01;
    if (gpio_ll_get_level(&GPIO, static_cast<gpio_num_t>(PIN_CLIFF_FR)) == trig) m |= 0x02;
    if (gpio_ll_get_level(&GPIO, static_cast<gpio_num_t>(PIN_CLIFF_RL)) == trig) m |= 0x04;
    if (gpio_ll_get_level(&GPIO, static_cast<gpio_num_t>(PIN_CLIFF_RR)) == trig) m |= 0x08;
    portENTER_CRITICAL_ISR(&cliff_isr_mux);
    cliff_isr_latch |= m;
    portEXIT_CRITICAL_ISR(&cliff_isr_mux);
#endif
}

uint8_t read_cliff_mask_now() {
#if CLIFF_SENSORS_ENABLED
    #if CLIFF_SENSOR_MODE == CLIFF_MODE_TK57_ANALOG
    uint16_t raw = analogRead(PIN_CLIFF_FL);
        #if TK57_TRIGGER_ABOVE
    return (raw > TK57_ANALOG_THRESHOLD) ? 0x01 : 0x00;
        #else
    return (raw < TK57_ANALOG_THRESHOLD) ? 0x01 : 0x00;
        #endif
    #else
    const int trig = CLIFF_DIGITAL_ACTIVE_HIGH ? HIGH : LOW;
    uint8_t m = 0;
    if (digitalRead(PIN_CLIFF_FL) == trig) m |= 0x01;
    if (digitalRead(PIN_CLIFF_FR) == trig) m |= 0x02;
    if (digitalRead(PIN_CLIFF_RL) == trig) m |= 0x04;
    if (digitalRead(PIN_CLIFF_RR) == trig) m |= 0x08;
    return m;
    #endif
#else
    return 0;
#endif
}

void apply_motor_channel(int pin_in1, int pin_in2, uint8_t pwm_ch, int speed) {
#if MOBILITY_ENABLED
    int mag = abs(speed);
    if (mag > 255) mag = 255;
    if (speed > 0) {
        digitalWrite(pin_in1, HIGH);
        digitalWrite(pin_in2, LOW);
        ledcWrite(pwm_ch, mag);
    } else if (speed < 0) {
        digitalWrite(pin_in1, LOW);
        digitalWrite(pin_in2, HIGH);
        ledcWrite(pwm_ch, mag);
    } else {
        digitalWrite(pin_in1, LOW);
        digitalWrite(pin_in2, LOW);
        ledcWrite(pwm_ch, 0);
    }
#else
    (void)pin_in1;
    (void)pin_in2;
    (void)pwm_ch;
    (void)speed;
#endif
}

void write_servo_deg(uint8_t ch, int deg, int min_deg, int max_deg) {
#if MOBILITY_ENABLED && SERVOS_ENABLED
    if (deg < min_deg) deg = min_deg;
    if (deg > max_deg) deg = max_deg;
    int norm_deg = map(deg, min_deg, max_deg, 0, 180);
    uint32_t pulse_us = 500 + (static_cast<uint32_t>(norm_deg) * 1900U) / 180U;
    uint32_t duty = (pulse_us * 16383U) / 20000U;
    ledcWrite(ch, duty);
#else
    (void)ch;
    (void)deg;
    (void)min_deg;
    (void)max_deg;
#endif
}

bool init_mpu6050() {
#if IMU_TYPE_MPU6050
    Wire.beginTransmission(MPU6050_ADDR);
    if (Wire.endTransmission() != 0) {
        return false;
    }
    Wire.beginTransmission(MPU6050_ADDR);
    Wire.write(0x6B); // PWR_MGMT_1
    Wire.write(0x00); // Wake up
    return Wire.endTransmission() == 0;
#else
    return false;
#endif
}

float read_mpu6050_tilt_deg() {
    if (!imu_ready) return 0.0f;
    Wire.beginTransmission(MPU6050_ADDR);
    Wire.write(0x3B); // ACCEL_XOUT_H
    if (Wire.endTransmission(false) != 0) return last_tilt_deg;
    if (Wire.requestFrom(MPU6050_ADDR, static_cast<uint8_t>(6)) != 6) return last_tilt_deg;

    uint8_t ax_h = Wire.read(), ax_l = Wire.read();
    uint8_t ay_h = Wire.read(), ay_l = Wire.read();
    uint8_t az_h = Wire.read(), az_l = Wire.read();
    int16_t ax = static_cast<int16_t>((static_cast<uint16_t>(ax_h) << 8) | ax_l);
    int16_t ay = static_cast<int16_t>((static_cast<uint16_t>(ay_h) << 8) | ay_l);
    int16_t az = static_cast<int16_t>((static_cast<uint16_t>(az_h) << 8) | az_l);

    float fx = static_cast<float>(ax);
    float fy = static_cast<float>(ay);
    float fz = static_cast<float>(az);
    float norm = sqrtf(fx * fx + fy * fy + fz * fz);
    if (norm < 4000.0f) {
        // Free-fall / zero-G spike: treat as unsafe pickup hazard
        last_tilt_deg = 90.0f;
        return last_tilt_deg;
    }

    float cos_tilt = fz / norm;
    if (cos_tilt > 1.0f) cos_tilt = 1.0f;
    if (cos_tilt < -1.0f) cos_tilt = -1.0f;
    last_tilt_deg = acosf(cos_tilt) * (180.0f / static_cast<float>(M_PI));
    return last_tilt_deg;
}

bool read_pet_touched() {
#if TOUCH_MODE_TK43_DIGITAL
    return digitalRead(PIN_PET_TOUCH) == HIGH;
#else
    uint32_t touch_val = touchRead(PIN_PET_TOUCH);
    #if defined(CONFIG_IDF_TARGET_ESP32S3)
    return (touch_baseline > 0) && (touch_val > touch_baseline + (touch_baseline / 5) + 500);
    #else
    return (touch_baseline > 10) && (touch_val < (touch_baseline * 7) / 10);
    #endif
#endif
}

} // namespace

void motion_safety_init() {
    if (!drive_mutex) {
        drive_mutex = xSemaphoreCreateMutex();
    }
#if MOBILITY_ENABLED
    pinMode(PIN_MOTOR_AIN1, OUTPUT);
    pinMode(PIN_MOTOR_AIN2, OUTPUT);
    pinMode(PIN_MOTOR_BIN1, OUTPUT);
    pinMode(PIN_MOTOR_BIN2, OUTPUT);

    ledcSetup(CH_PWMA, MOTOR_PWM_HZ, MOTOR_PWM_BITS);
    ledcAttachPin(PIN_MOTOR_PWMA, CH_PWMA);
    ledcSetup(CH_PWMB, MOTOR_PWM_HZ, MOTOR_PWM_BITS);
    ledcAttachPin(PIN_MOTOR_PWMB, CH_PWMB);
    motion_stop();

    #if SERVOS_ENABLED
    ledcSetup(CH_SERVO_HEAD, SERVO_PWM_HZ, SERVO_PWM_BITS);
    ledcAttachPin(PIN_SERVO_HEAD, CH_SERVO_HEAD);
    ledcSetup(CH_SERVO_LIFT, SERVO_PWM_HZ, SERVO_PWM_BITS);
    ledcAttachPin(PIN_SERVO_LIFT, CH_SERVO_LIFT);
    motion_set_head(0);
    motion_set_lift(0);
    #endif
#else
    #if TINKERBLOCK_BUZZER_ENABLED
    ledcSetup(CH_BUZZER, 2000, 8);
    ledcAttachPin(PIN_BUZZER, CH_BUZZER);
    ledcWriteTone(CH_BUZZER, 0);
    #endif
    #if TINKERBLOCK_PURR_ENABLED
    ledcSetup(CH_VIBE, 5000, 8);
    ledcAttachPin(PIN_VIBRATION, CH_VIBE);
    ledcWrite(CH_VIBE, 0);
    #endif
    feedback_chirp(EyeMood::NEUTRAL);
#endif

#if CLIFF_SENSORS_ENABLED
    #if CLIFF_SENSOR_MODE == CLIFF_MODE_TK57_ANALOG
    pinMode(PIN_CLIFF_FL, INPUT);
    #else
        #if defined(CONFIG_IDF_TARGET_ESP32S3)
    pinMode(PIN_CLIFF_FL, INPUT_PULLUP);
    pinMode(PIN_CLIFF_FR, INPUT_PULLUP);
    pinMode(PIN_CLIFF_RL, INPUT_PULLUP);
    pinMode(PIN_CLIFF_RR, INPUT_PULLUP);
        #else
    pinMode(PIN_CLIFF_FL, INPUT);
    pinMode(PIN_CLIFF_FR, INPUT);
    pinMode(PIN_CLIFF_RL, INPUT);
    pinMode(PIN_CLIFF_RR, INPUT);
        #endif
    const int isr_edge = CLIFF_DIGITAL_ACTIVE_HIGH ? RISING : FALLING;
    attachInterrupt(digitalPinToInterrupt(PIN_CLIFF_FL), on_cliff_isr, isr_edge);
    attachInterrupt(digitalPinToInterrupt(PIN_CLIFF_FR), on_cliff_isr, isr_edge);
    attachInterrupt(digitalPinToInterrupt(PIN_CLIFF_RL), on_cliff_isr, isr_edge);
    attachInterrupt(digitalPinToInterrupt(PIN_CLIFF_RR), on_cliff_isr, isr_edge);
    #endif
#endif

    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
    Wire.setTimeOut(10);
    imu_ready = init_mpu6050();
    tof_sensor.setTimeout(10);
    tof_ready = tof_sensor.init();
    if (tof_ready) {
        tof_sensor.startContinuous(50);
    }

#if TOUCH_MODE_TK43_DIGITAL
    pinMode(PIN_PET_TOUCH, INPUT_PULLDOWN);
#else
    uint32_t sum = 0;
    for (int i = 0; i < 8; ++i) {
        sum += touchRead(PIN_PET_TOUCH);
        delay(5);
    }
    touch_baseline = sum / 8;
#endif
}

bool motion_drive(int left, int right, uint32_t ms) {
    if (uart_ota_is_active()) {
        return false;
    }
    bool safety_active = true; // Fail-closed on mutex timeout
    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        safety_active = g_state.safety_override;
        xSemaphoreGive(g_state.mutex);
    }
    if (safety_active) {
        return false;
    }

    if (left < -255) left = -255;
    if (left > 255)  left = 255;
    if (right < -255) right = -255;
    if (right > 255)  right = 255;
    if (ms == 0) ms = 1;
    if (ms > MAX_DRIVE_MS) ms = MAX_DRIVE_MS;

#if MOBILITY_ENABLED
    lock_drive();
    if (g_safety_override_fast || uart_ota_is_active()) {
        unlock_drive();
        return false;
    }
    cur_left_cmd = left;
    cur_right_cmd = right;
    drive_stop_at_ms = millis() + ms;
    if (drive_stop_at_ms == 0) drive_stop_at_ms = 1;
    apply_motor_channel(PIN_MOTOR_AIN1, PIN_MOTOR_AIN2, CH_PWMA, left);
    apply_motor_channel(PIN_MOTOR_BIN1, PIN_MOTOR_BIN2, CH_PWMB, right);
    unlock_drive();
#else
    (void)left;
    (void)right;
    (void)ms;
#endif
    return true;
}

void motion_stop() {
    lock_drive();
    cur_left_cmd = 0;
    cur_right_cmd = 0;
    drive_stop_at_ms = 0;
    apply_motor_channel(PIN_MOTOR_AIN1, PIN_MOTOR_AIN2, CH_PWMA, 0);
    apply_motor_channel(PIN_MOTOR_BIN1, PIN_MOTOR_BIN2, CH_PWMB, 0);
    unlock_drive();
}

void motion_set_head(int deg) {
    if (uart_ota_is_active()) return;
    if (deg < HEAD_MIN_DEG) deg = HEAD_MIN_DEG;
    if (deg > HEAD_MAX_DEG) deg = HEAD_MAX_DEG;
    write_servo_deg(CH_SERVO_HEAD, deg, HEAD_MIN_DEG, HEAD_MAX_DEG);
    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        g_state.head_deg = deg;
        xSemaphoreGive(g_state.mutex);
    }
}

void motion_set_lift(int deg) {
    if (uart_ota_is_active()) return;
    if (deg < LIFT_MIN_DEG) deg = LIFT_MIN_DEG;
    if (deg > LIFT_MAX_DEG) deg = LIFT_MAX_DEG;
    write_servo_deg(CH_SERVO_LIFT, deg, LIFT_MIN_DEG, LIFT_MAX_DEG);
    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        g_state.lift_deg = deg;
        xSemaphoreGive(g_state.mutex);
    }
}

void feedback_chirp(EyeMood mood) {
#if !MOBILITY_ENABLED && TINKERBLOCK_BUZZER_ENABLED
    uint32_t f1 = 1100;
    uint32_t f2 = 1500;
    switch (mood) {
        case EyeMood::HAPPY:     f1 = 1200; f2 = 1850; break;
        case EyeMood::CURIOUS:   f1 = 900;  f2 = 1400; break;
        case EyeMood::STARTLED:  f1 = 1900; f2 = 1150; break;
        case EyeMood::ANGRY:     f1 = 420;  f2 = 300;  break;
        case EyeMood::SLEEPY:    f1 = 680;  f2 = 460;  break;
        default:                 f1 = 1000; f2 = 1350; break;
    }
    lock_drive();
    chirp_step = 1;
    chirp_f2 = f2;
    chirp_next_ms = millis() + 45U;
    ledcWriteTone(CH_BUZZER, f1);
    unlock_drive();
#else
    (void)mood;
#endif
}

void feedback_purr(uint32_t ms) {
#if !MOBILITY_ENABLED && TINKERBLOCK_PURR_ENABLED
    if (ms > 2000) ms = 2000;
    lock_drive();
    purr_stop_at_ms = millis() + ms;
    if (purr_stop_at_ms == 0) purr_stop_at_ms = 1;
    ledcWrite(CH_VIBE, 145);
    unlock_drive();
#else
    (void)ms;
#endif
}

uint16_t sensor_read_tk57_raw() {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    return 0;
#else
    return static_cast<uint16_t>(analogRead(PIN_CLIFF_FL));
#endif
}

void task_safety(void* param) {
    (void)param;
    uint32_t clear_since_ms = 0;
    uint32_t last_slow_poll_ms = 0;
    uint32_t last_obstacle_evt_ms = 0;
    bool prev_safety = false;
    bool prev_picked_up = false;
    uint8_t prev_cliff_mask = 0;

    for (;;) {
        uint32_t now = millis();

        // Enforce drive & purr duration timeouts atomically inside drive_mutex
        lock_drive();
        int driving_l = cur_left_cmd;
        int driving_r = cur_right_cmd;
        if (drive_stop_at_ms > 0 && static_cast<int32_t>(now - drive_stop_at_ms) >= 0) {
            cur_left_cmd = 0;
            cur_right_cmd = 0;
            drive_stop_at_ms = 0;
            apply_motor_channel(PIN_MOTOR_AIN1, PIN_MOTOR_AIN2, CH_PWMA, 0);
            apply_motor_channel(PIN_MOTOR_BIN1, PIN_MOTOR_BIN2, CH_PWMB, 0);
        }
#if !MOBILITY_ENABLED && TINKERBLOCK_PURR_ENABLED
        if (purr_stop_at_ms > 0 && static_cast<int32_t>(now - purr_stop_at_ms) >= 0) {
            purr_stop_at_ms = 0;
            ledcWrite(CH_VIBE, 0);
        }
#endif
        unlock_drive();
#if !MOBILITY_ENABLED && TINKERBLOCK_BUZZER_ENABLED
        lock_drive();
        if (chirp_step == 1 && static_cast<int32_t>(now - chirp_next_ms) >= 0) {
            chirp_step = 2;
            chirp_next_ms = now + 55U;
            ledcWriteTone(CH_BUZZER, chirp_f2);
        } else if (chirp_step == 2 && static_cast<int32_t>(now - chirp_next_ms) >= 0) {
            chirp_step = 0;
            ledcWriteTone(CH_BUZZER, 0);
        }
        unlock_drive();
#endif

        // Read cliff sensors + atomic ISR latch
        portENTER_CRITICAL(&cliff_isr_mux);
        uint8_t latched = cliff_isr_latch;
        cliff_isr_latch = 0;
        portEXIT_CRITICAL(&cliff_isr_mux);
        uint8_t cliff_mask = read_cliff_mask_now() | latched;

        float tilt_deg = read_mpu6050_tilt_deg();
        bool picked_up = (tilt_deg > TILT_PICKUP_DEG);
        bool hazard = (cliff_mask != 0) || picked_up;

        if (hazard) {
            clear_since_ms = 0;
            bool was_forward = (driving_l > 0 || driving_r > 0);
            bool entering_safety = !prev_safety;

            lock_drive();
            g_safety_override_fast = true;
            cur_left_cmd = 0;
            cur_right_cmd = 0;
            drive_stop_at_ms = 0;
            apply_motor_channel(PIN_MOTOR_AIN1, PIN_MOTOR_AIN2, CH_PWMA, 0);
            apply_motor_channel(PIN_MOTOR_BIN1, PIN_MOTOR_BIN2, CH_PWMB, 0);
            unlock_drive();

            if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
                g_state.safety_override = true;
                g_state.mode = RobotMode::SAFETY_OVERRIDE;
                g_state.cliff_mask = cliff_mask;
                g_state.picked_up = picked_up;
                g_state.last_interaction_ms = now;
                xSemaphoreGive(g_state.mutex);
                if (entering_safety) {
                    eyes_set_mood(EyeMood::STARTLED, 1500);
                    feedback_chirp(EyeMood::STARTLED);
                }
                prev_safety = true;
            }

#if MOBILITY_ENABLED
            if ((cliff_mask & 0x03) != 0 && was_forward && entering_safety && !picked_up && !uart_ota_is_active()) {
                for (int step = 0; step < 18; ++step) {
                    if ((read_cliff_mask_now() & 0x0C) != 0 || read_mpu6050_tilt_deg() > TILT_PICKUP_DEG || uart_ota_is_active()) {
                        break;
                    }
                    lock_drive();
                    apply_motor_channel(PIN_MOTOR_AIN1, PIN_MOTOR_AIN2, CH_PWMA, -140);
                    apply_motor_channel(PIN_MOTOR_BIN1, PIN_MOTOR_BIN2, CH_PWMB, -140);
                    unlock_drive();
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                motion_stop();
            }
#else
            (void)was_forward;
#endif

            if (cliff_mask != 0 && cliff_mask != prev_cliff_mask) {
                robot_enqueue_event({EventType::CLIFF, cliff_mask, false, 0, 0});
            }
            if (picked_up && !prev_picked_up) {
                robot_enqueue_event({EventType::PICKED_UP, 0, true, 0, 0});
            }
            prev_picked_up = picked_up;
            prev_cliff_mask = cliff_mask;
        } else {
            if (prev_picked_up && tilt_deg < TILT_RECOVER_DEG) {
                robot_enqueue_event({EventType::PICKED_UP, 0, false, 0, 0});
                prev_picked_up = false;
            }
            prev_cliff_mask = 0;

            if ((prev_safety || g_safety_override_fast) && tilt_deg < TILT_RECOVER_DEG) {
                if (clear_since_ms == 0) {
                    clear_since_ms = now;
                } else if (now - clear_since_ms >= SAFETY_RECOVER_MS) {
                    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
                        uint32_t hb_now = millis();
                        g_state.safety_override = false;
                        g_state.cliff_mask = 0;
                        g_state.picked_up = false;
                        uint32_t hb_elapsed = hb_now - g_state.last_net_hb_ms;
                        bool online = g_state.net_online && (hb_elapsed < HEARTBEAT_TIMEOUT_MS);
                        g_state.mode = online ? RobotMode::ONLINE_AGENT : RobotMode::OFFLINE_PET;
                        xSemaphoreGive(g_state.mutex);
                        lock_drive();
                        g_safety_override_fast = false;
                        unlock_drive();
                        prev_safety = false;
                    }
                }
            } else {
                clear_since_ms = 0;
            }
        }

        // 10 Hz poll for ToF, battery ADC, and pet touch
        if (now - last_slow_poll_ms >= 100) {
            last_slow_poll_ms = now;

            static uint16_t last_tof_mm = 9999;
            uint16_t mm = last_tof_mm;
            if (tof_ready && (tof_sensor.readReg(0x13) & 0x07) != 0) {
                uint16_t reading = tof_sensor.readRangeContinuousMillimeters();
                if (!tof_sensor.timeoutOccurred()) {
                    last_tof_mm = reading;
                    mm = reading;
                }
            }

            uint32_t mv = analogReadMilliVolts(PIN_VBAT_ADC);
            float vbat = (static_cast<float>(mv) / 1000.0f) * VBAT_DIVIDER_RATIO;

            bool touched = read_pet_touched();
            if (touched && !touch_active) {
                touch_active = true;
                touch_start_ms = now;
            } else if (!touched && touch_active) {
                uint32_t dur = now - touch_start_ms;
                touch_active = false;
                if (dur >= 150) {
                    robot_enqueue_event({EventType::PETTED, 0, false, dur, 0});
                    feedback_chirp(EyeMood::HAPPY);
                    feedback_purr(450);
                }
            }

            if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
                g_state.tof_mm = mm;
                g_state.vbat = vbat;
                if (touched) {
                    g_state.last_interaction_ms = now;
                }
                xSemaphoreGive(g_state.mutex);
            }

            if (mm < OBSTACLE_MM && (now - last_obstacle_evt_ms > 1000)) {
                last_obstacle_evt_ms = now;
                robot_enqueue_event({EventType::OBSTACLE, 0, false, 0, mm});
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10)); // 100 Hz
    }
}
