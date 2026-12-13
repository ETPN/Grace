#include "audio_i2s.h"
#include "pins.h"
#include "config.h"

#include <driver/i2s.h>

namespace {

int32_t mic_raw_buf[MIC_CHUNK_SAMPLES];

} // namespace

bool audio_i2s_init() {
    // I2S0: INMP441 Mic (16 kHz, 32-bit slot -> 16-bit mono PCM)
    i2s_config_t mic_cfg = {};
    mic_cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_RX);
    mic_cfg.sample_rate = MIC_SAMPLE_RATE;
    mic_cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    mic_cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    mic_cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    mic_cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    mic_cfg.dma_buf_count = 6;
    mic_cfg.dma_buf_len = MIC_CHUNK_SAMPLES;
    mic_cfg.use_apll = false;

    i2s_pin_config_t mic_pins = {};
    mic_pins.bck_io_num = PIN_MIC_SCK;
    mic_pins.ws_io_num = PIN_MIC_WS;
    mic_pins.data_out_num = I2S_PIN_NO_CHANGE;
    mic_pins.data_in_num = PIN_MIC_SD;

    if (i2s_driver_install(I2S_NUM_0, &mic_cfg, 0, nullptr) != ESP_OK) {
        return false;
    }
    if (i2s_set_pin(I2S_NUM_0, &mic_pins) != ESP_OK) {
        return false;
    }

    // I2S1: NULLLAB NS4168 / MAX98357A Amp (24 kHz, 16-bit mono PCM)
    i2s_config_t amp_cfg = {};
    amp_cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
    amp_cfg.sample_rate = AMP_SAMPLE_RATE;
    amp_cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    amp_cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    amp_cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    amp_cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    amp_cfg.dma_buf_count = 8;
    amp_cfg.dma_buf_len = 480;
    amp_cfg.use_apll = false;
    amp_cfg.tx_desc_auto_clear = true;

    i2s_pin_config_t amp_pins = {};
    amp_pins.bck_io_num = PIN_AMP_BCLK;
    amp_pins.ws_io_num = PIN_AMP_LRC;
    amp_pins.data_out_num = PIN_AMP_DIN;
    amp_pins.data_in_num = I2S_PIN_NO_CHANGE;

    if (i2s_driver_install(I2S_NUM_1, &amp_cfg, 0, nullptr) != ESP_OK) {
        return false;
    }
    if (i2s_set_pin(I2S_NUM_1, &amp_pins) != ESP_OK) {
        return false;
    }

    return true;
}

size_t audio_read_mic_20ms(int16_t* out_320) {
    if (!out_320) return 0;
    size_t bytes_read = 0;
    esp_err_t err = i2s_read(
        I2S_NUM_0,
        mic_raw_buf,
        sizeof(mic_raw_buf),
        &bytes_read,
        pdMS_TO_TICKS(50)
    );
    if (err != ESP_OK || bytes_read == 0) {
        return 0;
    }

    size_t samples = bytes_read / sizeof(int32_t);
    if (samples > MIC_CHUNK_SAMPLES) samples = MIC_CHUNK_SAMPLES;
    for (size_t i = 0; i < samples; ++i) {
        // INMP441 outputs 24-bit left-justified in 32-bit slot; shift to 16-bit signed PCM
        out_320[i] = static_cast<int16_t>(mic_raw_buf[i] >> 14);
    }
    return samples;
}

size_t audio_write_speaker(const uint8_t* pcm, size_t len) {
    if (!pcm || len == 0) return 0;
    size_t bytes_written = 0;
    i2s_write(I2S_NUM_1, pcm, len, &bytes_written, pdMS_TO_TICKS(50));
    return bytes_written;
}
