#include "bsp_audio.h"
#include "board_pins.h"
#include "bsp_power.h"
#include "bsp_sensors.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "bsp_audio";
#define AUDIO_SAMPLE_RATE 16000

static i2c_master_dev_handle_t s_es8311 = NULL;
static uint8_t s_es8311_addr = 0x18;
static i2s_chan_handle_t s_tx_chan = NULL;
static i2s_chan_handle_t s_rx_chan = NULL;
static bool s_inited = false;
static bool s_pwr_inverted = false;
static uint8_t s_vol_pct = 70;
static char s_last_err[32] = "";
static int s_last_peak = 0;

static void set_audio_rail(bool on) {
    bsp_audio_power(s_pwr_inverted ? !on : on);
}

const char *bsp_audio_last_error(void) { return s_last_err; }
int bsp_audio_last_peak(void) { return s_last_peak; }

static esp_err_t es_write(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_es8311, buf, 2, 120);
}

void bsp_audio_pa_enable(bool on) {
    gpio_set_level(PIN_PA_EN, on ? 1 : 0);
}

void bsp_audio_set_volume(uint8_t volume_pct) {
    s_vol_pct = volume_pct > 100 ? 100 : volume_pct;
    if (!s_es8311) return;
    // ES8311 DAC_REG32: 0x00 = mute, 0xBF = 0dB, 0xD0 = +8.5dB
    uint8_t reg = (s_vol_pct == 0) ? 0x00 : (uint8_t)(0x70 + ((uint32_t)s_vol_pct * 0x5C) / 100);
    es_write(0x32, reg);
}

static bool es8311_configure_16k(uint8_t vol_pct) {
    // Official Espressif esp_codec_dev ES8311 Slave I2S 16kHz (MCLK=256*fs=4.096MHz) sequence
    if (es_write(0x44, 0x08) != ESP_OK) return false;
    es_write(0x44, 0x08); // Recommended double-write for I2C noise immunity
    es_write(0x01, 0x30); // Power on clocks during setup
    es_write(0x02, 0x00); // pre_div=1, pre_multi=1x
    es_write(0x03, 0x10); // single-speed, adc_osr=0x10
    es_write(0x04, 0x10); // dac_osr=0x10
    es_write(0x05, 0x00); // div_adc=1, div_dac=1
    es_write(0x06, 0x03); // div_bclk=4
    es_write(0x07, 0x00); // lrck_h=0
    es_write(0x08, 0xFF); // lrck_l=255 -> 256 ratio

    // System & Analog Bias / VMID Startup (CRITICAL for MICBIAS & ADC capture!)
    es_write(0x0B, 0x00); // Power-up state machine ramp
    es_write(0x0C, 0x00);
    es_write(0x10, 0x1F); // Analog bias current
    es_write(0x11, 0x7F); // Internal reference / VMID startup
    es_write(0x00, 0x80); // CSM power on, Slave mode

    // Enable all internal clocks (MCLK, BCLK, ADC, DAC)
    es_write(0x01, 0x3F);

    // SDP format: 16-bit standard Philips I2S
    es_write(0x09, 0x0C); // SDP_IN  (DAC) 16-bit I2S
    es_write(0x0A, 0x0C); // SDP_OUT (ADC) 16-bit I2S

    // Power up Analog, PGA, ADC Modulator, DAC & Speaker Driver
    es_write(0x0D, 0x01); // Power up analog circuitry + VREF + VMID
    es_write(0x0E, 0x02); // Enable analog PGA & ADC modulator
    es_write(0x12, 0x00); // Power up DAC
    es_write(0x13, 0x10); // Enable output to HP/SPK drive
    es_write(0x14, 0x1A); // Analog MIC1P/1N input, +30dB PGA gain
    es_write(0x15, 0x40); // ADC ramp rate
    es_write(0x16, 0x24); // ADC scale +24dB
    es_write(0x17, 0xCF); // ADC digital volume (+8dB for clear pickup)
    es_write(0x1B, 0x0A); // ADC HPF stage 1
    es_write(0x1C, 0x6A); // ADC EQ bypass + DC offset cancel
    es_write(0x31, 0x00); // DAC unmute
    es_write(0x37, 0x08); // DAC ramp rate
    bsp_audio_set_volume(vol_pct);
    vTaskDelay(pdMS_TO_TICKS(40)); // Wait for VMID & MICBIAS settle
    return true;
}

static bool probe_es8311_on_bus(i2c_master_bus_handle_t bus, uint8_t *found_addr) {
    const uint8_t addrs[2] = {0x18, 0x19};
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(bus, addrs[i], 80) == ESP_OK) {
            *found_addr = addrs[i];
            return true;
        }
    }
    return false;
}

bool bsp_audio_init(uint8_t volume_pct) {
    s_vol_pct = volume_pct;
    s_last_err[0] = 0;
    if (s_inited) {
        bsp_audio_set_volume(volume_pct);
        return true;
    }

    // Power on audio rail & configure PA_EN (GPIO46) muted
    set_audio_rail(true);
    gpio_config_t pa_cfg = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_PA_EN),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&pa_cfg);
    bsp_audio_pa_enable(false);
    vTaskDelay(pdMS_TO_TICKS(100)); // Give audio rail capacitors full charge time

    // Setup I2S0 full-duplex standard mode (16kHz 16-bit stereo slots, MCLK=256*fs)
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = 256;
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &s_tx_chan, &s_rx_chan) != ESP_OK) {
        snprintf(s_last_err, sizeof(s_last_err), "E1:I2S_CH");
        ESP_LOGE(TAG, "i2s_new_channel failed");
        bsp_audio_deinit();
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK,
            .bclk = PIN_I2S_BCLK,
            .ws   = PIN_I2S_WS,
            .dout = PIN_I2S_DOUT,
            .din  = PIN_I2S_DIN,
            .invert_flags = {false, false, false},
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    if (i2s_channel_init_std_mode(s_tx_chan, &std_cfg) != ESP_OK ||
        i2s_channel_init_std_mode(s_rx_chan, &std_cfg) != ESP_OK) {
        snprintf(s_last_err, sizeof(s_last_err), "E2:I2S_INIT");
        ESP_LOGE(TAG, "i2s std init failed");
        bsp_audio_deinit();
        return false;
    }
    i2s_channel_enable(s_tx_chan);
    i2s_channel_enable(s_rx_chan);

    // Attach ES8311 on shared I2C0 bus (auto-probe 0x18/0x19; fallback test GPIO42 polarity if NACK)
    i2c_master_bus_handle_t bus = bsp_i2c_get_bus();
    if (!bus) {
        snprintf(s_last_err, sizeof(s_last_err), "E3:NO_I2C");
        bsp_audio_deinit();
        return false;
    }

    uint8_t detected_addr = 0x18;
    bool found = probe_es8311_on_bus(bus, &detected_addr);
    if (!found) {
        // Retry once after extra 80ms settle, then test inverted GPIO42 polarity just in case
        vTaskDelay(pdMS_TO_TICKS(80));
        found = probe_es8311_on_bus(bus, &detected_addr);
        if (!found) {
            s_pwr_inverted = !s_pwr_inverted;
            set_audio_rail(true);
            vTaskDelay(pdMS_TO_TICKS(120));
            found = probe_es8311_on_bus(bus, &detected_addr);
            if (!found) {
                s_pwr_inverted = !s_pwr_inverted;
                set_audio_rail(true);
            } else {
                ESP_LOGW(TAG, "ES8311 responded with inverted audio rail polarity (%d)", (int)s_pwr_inverted);
            }
        }
    }
    if (!found) {
        snprintf(s_last_err, sizeof(s_last_err), "E3:ES_NACK");
        ESP_LOGE(TAG, "ES8311 not found at 0x18/0x19");
        bsp_audio_deinit();
        return false;
    }

    if (s_es8311 && s_es8311_addr != detected_addr) {
        i2c_master_bus_rm_device(s_es8311);
        s_es8311 = NULL;
    }
    if (!s_es8311) {
        s_es8311_addr = detected_addr;
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = s_es8311_addr,
            .scl_speed_hz = 100000,
        };
        i2c_master_bus_add_device(bus, &dev_cfg, &s_es8311);
    }

    if (!s_es8311 || !es8311_configure_16k(volume_pct)) {
        snprintf(s_last_err, sizeof(s_last_err), "E3:ES_CFG");
        ESP_LOGE(TAG, "ES8311 I2C init failed (addr=0x%02X)", (unsigned)s_es8311_addr);
        bsp_audio_deinit();
        return false;
    }
    s_inited = true;
    ESP_LOGI(TAG, "ES8311(0x%02X) + I2S0 initialized (16kHz, vol=%u%%)", (unsigned)s_es8311_addr, (unsigned)volume_pct);
    return true;
}

void bsp_audio_deinit(void) {
    bsp_audio_pa_enable(false);
    if (s_tx_chan) {
        i2s_channel_disable(s_tx_chan);
        i2s_del_channel(s_tx_chan);
        s_tx_chan = NULL;
    }
    if (s_rx_chan) {
        i2s_channel_disable(s_rx_chan);
        i2s_del_channel(s_rx_chan);
        s_rx_chan = NULL;
    }
    if (s_es8311 && s_inited) {
        es_write(0x00, 0x1F); // Put ES8311 in standby
    }
    s_inited = false;
    set_audio_rail(false);
}

static void write_wav_header(uint8_t *hdr, uint32_t data_bytes, uint32_t sample_rate) {
    uint32_t riff_size = data_bytes + 36;
    uint32_t byte_rate = sample_rate * 2;
    memcpy(hdr + 0,  "RIFF", 4); memcpy(hdr + 4,  &riff_size, 4);
    memcpy(hdr + 8,  "WAVE", 4); memcpy(hdr + 12, "fmt ", 4);
    uint32_t fmt_sz = 16; uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    memcpy(hdr + 16, &fmt_sz, 4); memcpy(hdr + 20, &pcm, 2); memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &sample_rate, 4); memcpy(hdr + 28, &byte_rate, 4);
    memcpy(hdr + 32, &align, 2); memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4); memcpy(hdr + 40, &data_bytes, 4);
}

static inline int16_t pick_mono_sample(int16_t l, int16_t r) {
    return (l == 0 && r != 0) ? r : l;
}

size_t bsp_audio_record_wav_while_boot_held(uint8_t *wav_buf, size_t max_bytes, int max_sec) {
    // If user already released BOOT during the ~0.5s EPD screen refresh, gracefully record in tap mode!
    if (gpio_get_level(PIN_BTN_BOOT) != 0) {
        return bsp_audio_record_wav_tap(wav_buf, max_bytes, max_sec > 6 ? 6 : max_sec);
    }
    s_last_peak = 0;
    if (!s_inited || !s_rx_chan || max_bytes <= 44) {
        if (!s_last_err[0]) snprintf(s_last_err, sizeof(s_last_err), "E4:NOT_INIT");
        return 0;
    }
    size_t max_pcm = max_bytes - 44;
    size_t sec_cap = (size_t)max_sec * AUDIO_SAMPLE_RATE * 2;
    if (max_pcm > sec_cap) max_pcm = sec_cap;

    int16_t stereo_chunk[512]; // 256 stereo frames = 16ms
    size_t written = 0;

    // Discard initial 80ms of mic settle transient
    for (int i = 0; i < 5; i++) {
        size_t br = 0;
        i2s_channel_read(s_rx_chan, stereo_chunk, sizeof(stereo_chunk), &br, pdMS_TO_TICKS(100));
    }

    int64_t t_start = esp_timer_get_time();
    int64_t deadline = t_start + (int64_t)(max_sec + 1) * 1000000LL;
    int consecutive_err = 0;
    while (gpio_get_level(PIN_BTN_BOOT) == 0 && written + 512 <= max_pcm && esp_timer_get_time() < deadline) {
        (void)esp_task_wdt_reset();
        size_t br = 0;
        if (i2s_channel_read(s_rx_chan, stereo_chunk, sizeof(stereo_chunk), &br, pdMS_TO_TICKS(150)) == ESP_OK && br > 0) {
            consecutive_err = 0;
            size_t frames = br / 4;
            int16_t *dst = (int16_t *)(wav_buf + 44 + written);
            for (size_t f = 0; f < frames; f++) {
                int16_t s = pick_mono_sample(stereo_chunk[f * 2], stereo_chunk[f * 2 + 1]);
                dst[f] = s;
                int a = s < 0 ? -s : s;
                if (a > s_last_peak) s_last_peak = a;
            }
            written += frames * 2;
        } else if (++consecutive_err >= 10) {
            snprintf(s_last_err, sizeof(s_last_err), "E4:RX_STALL");
            break;
        }
    }

    if (written < AUDIO_SAMPLE_RATE / 2) {
        if (!s_last_err[0]) snprintf(s_last_err, sizeof(s_last_err), "E5:SHORT(%u)", (unsigned)written);
        return 0;
    }
    write_wav_header(wav_buf, (uint32_t)written, AUDIO_SAMPLE_RATE);
    ESP_LOGI(TAG, "Recorded PTT %u bytes PCM (%.2fs, peak=%d)", (unsigned)written, (float)written / (AUDIO_SAMPLE_RATE * 2), s_last_peak);
    return 44 + written;
}

size_t bsp_audio_record_wav_tap(uint8_t *wav_buf, size_t max_bytes, int max_sec) {
    s_last_peak = 0;
    if (!s_inited || !s_rx_chan || max_bytes <= 44) {
        if (!s_last_err[0]) snprintf(s_last_err, sizeof(s_last_err), "E4:NOT_INIT");
        return 0;
    }
    size_t max_pcm = max_bytes - 44;
    size_t sec_cap = (size_t)max_sec * AUDIO_SAMPLE_RATE * 2;
    if (max_pcm > sec_cap) max_pcm = sec_cap;

    // Ensure button is released before starting tap recording
    int guard = 0;
    while (gpio_get_level(PIN_BTN_BOOT) == 0 && guard++ < 80) {
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    int16_t stereo_chunk[512]; // 256 stereo frames = 16ms
    size_t written = 0;

    // Discard initial 80ms of mic settle transient
    for (int i = 0; i < 5; i++) {
        size_t br = 0;
        i2s_channel_read(s_rx_chan, stereo_chunk, sizeof(stereo_chunk), &br, pdMS_TO_TICKS(100));
    }

    int64_t t_start = esp_timer_get_time();
    int64_t deadline = t_start + (int64_t)max_sec * 1000000LL;
    int consecutive_err = 0;
    // Energy-based Voice Activity Detection (VAD): auto-stop after 1.2s of trailing silence once speech ends!
    bool vad_speech_started = false;
    int vad_voice_chunks = 0;
    int64_t vad_speech_start_us = 0;
    int64_t vad_last_voice_us = 0;

    while (written + 512 <= max_pcm && esp_timer_get_time() < deadline) {
        (void)esp_task_wdt_reset();
        int64_t now_us = esp_timer_get_time();
        if ((now_us - t_start) >= 500000LL && gpio_get_level(PIN_BTN_BOOT) == 0) {
            vTaskDelay(pdMS_TO_TICKS(25));
            if (gpio_get_level(PIN_BTN_BOOT) == 0) {
                int rg = 0;
                while (gpio_get_level(PIN_BTN_BOOT) == 0 && rg++ < 150) {
                    (void)esp_task_wdt_reset();
                    vTaskDelay(pdMS_TO_TICKS(15));
                }
                break;
            }
        }
        size_t br = 0;
        if (i2s_channel_read(s_rx_chan, stereo_chunk, sizeof(stereo_chunk), &br, pdMS_TO_TICKS(150)) == ESP_OK && br > 0) {
            consecutive_err = 0;
            size_t frames = br / 4;
            int16_t *dst = (int16_t *)(wav_buf + 44 + written);
            int chunk_peak = 0;
            for (size_t f = 0; f < frames; f++) {
                int16_t s = pick_mono_sample(stereo_chunk[f * 2], stereo_chunk[f * 2 + 1]);
                dst[f] = s;
                int a = s < 0 ? -s : s;
                if (a > chunk_peak) chunk_peak = a;
                if (a > s_last_peak) s_last_peak = a;
            }
            written += frames * 2;
            if (chunk_peak >= 850) {
                vad_last_voice_us = now_us;
                if (!vad_speech_started && ++vad_voice_chunks >= 5) {
                    vad_speech_started = true;
                    vad_speech_start_us = now_us;
                }
            } else if (vad_speech_started &&
                       (now_us - vad_speech_start_us) >= 700000LL &&
                       (now_us - vad_last_voice_us) >= 1200000LL) {
                ESP_LOGI(TAG, "VAD auto-stop after %.2fs (peak=%d)",
                         (float)written / (AUDIO_SAMPLE_RATE * 2), s_last_peak);
                break;
            }
        } else if (++consecutive_err >= 10) {
            snprintf(s_last_err, sizeof(s_last_err), "E4:RX_STALL");
            ESP_LOGE(TAG, "I2S RX read stalled, aborting recording");
            break;
        }
    }

    if (written < AUDIO_SAMPLE_RATE / 2) {
        if (!s_last_err[0]) snprintf(s_last_err, sizeof(s_last_err), "E5:SHORT(%u)", (unsigned)written);
        return 0;
    }
    write_wav_header(wav_buf, (uint32_t)written, AUDIO_SAMPLE_RATE);
    ESP_LOGI(TAG, "Recorded TAP %u bytes PCM (%.2fs, peak=%d)", (unsigned)written, (float)written / (AUDIO_SAMPLE_RATE * 2), s_last_peak);
    return 44 + written;
}

void bsp_audio_play_pcm_mono(const int16_t *samples, size_t num_samples) {
    if (!s_inited || !s_tx_chan || !samples || num_samples == 0 || s_vol_pct == 0) return;
    int16_t stereo[512];
    size_t pos = 0;
    while (pos < num_samples) {
        (void)esp_task_wdt_reset();
        size_t n = num_samples - pos;
        if (n > 256) n = 256;
        for (size_t i = 0; i < n; i++) {
            stereo[i * 2] = samples[pos + i];
            stereo[i * 2 + 1] = samples[pos + i];
        }
        size_t bw = 0;
        i2s_channel_write(s_tx_chan, stereo, n * 4, &bw, pdMS_TO_TICKS(200));
        pos += n;
    }
}

void bsp_audio_play_test_beep(uint8_t volume_pct) {
    if (volume_pct == 0) return;
    if (!bsp_audio_init(volume_pct)) return;
    bsp_audio_pa_enable(true);
    vTaskDelay(pdMS_TO_TICKS(20));

    // Pleasant 2-tone chime (880Hz 80ms + 1175Hz 100ms triangle wave, zero heap allocation)
    int16_t tone[256];
    const int freqs[2] = {880, 1175};
    const int blocks[2] = {5, 6}; // 256 samples = 16ms per block
    for (int step = 0; step < 2; step++) {
        int period = AUDIO_SAMPLE_RATE / freqs[step];
        if (period < 4) period = 4;
        int phase = 0;
        for (int b = 0; b < blocks[step]; b++) {
            for (int i = 0; i < 256; i++) {
                int half = period / 2;
                int p = phase % period;
                int tri = (p < half) ? ((p * 2 * 9000) / half - 9000) : (9000 - ((p - half) * 2 * 9000) / half);
                tone[i] = (int16_t)tri;
                phase++;
            }
            bsp_audio_play_pcm_mono(tone, 256);
        }
    }
    vTaskDelay(pdMS_TO_TICKS(30));
    bsp_audio_deinit();
}
