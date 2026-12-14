#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Self-contained ES8311 (I2C 0x18) + I2S0 (16kHz 16-bit) + PA (GPIO46) audio driver for Waveshare V1
bool bsp_audio_init(uint8_t volume_pct);
void bsp_audio_deinit(void);
void bsp_audio_set_volume(uint8_t volume_pct);

// Record 16kHz 16-bit mono WAV into buffer while BOOT (GPIO0) is held (up to max_sec)
// Returns total WAV byte length (including 44-byte RIFF header), or 0 on error.
size_t bsp_audio_record_wav_while_boot_held(uint8_t *wav_buf, size_t max_bytes, int max_sec);

// Tap-to-record: records up to max_sec automatically, stopping early if BOOT is pressed again after 0.5s
size_t bsp_audio_record_wav_tap(uint8_t *wav_buf, size_t max_bytes, int max_sec);

// Play raw 16kHz 16-bit mono PCM samples through ES8311 + PA speaker
void bsp_audio_play_pcm_mono(const int16_t *samples, size_t num_samples);
void bsp_audio_play_test_beep(uint8_t volume_pct);
void bsp_audio_pa_enable(bool on);

// Diagnostic helpers for microphone init / recording troubleshooting
const char *bsp_audio_last_error(void);
int bsp_audio_last_peak(void);
