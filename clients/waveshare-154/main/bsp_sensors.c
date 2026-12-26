#include "bsp_sensors.h"
#include "board_pins.h"
#include "bsp_power.h"
#include "fw_utils.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bsp_sensors";
static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_shtc3 = NULL;
static i2c_master_dev_handle_t s_rtc = NULL;

static uint8_t bcd2dec(uint8_t b) { return ((b >> 4) * 10) + (b & 0x0F); }
static uint8_t dec2bcd(uint8_t d) { return ((d / 10) << 4) | (d % 10); }

bool bsp_sensors_init(void) {
    if (s_bus) return true;
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = PIN_I2C_SCL,
        .sda_io_num = PIN_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) return false;

    i2c_device_config_t sht_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = I2C_ADDR_SHTC3,
        .scl_speed_hz = 100000,
    };
    i2c_master_bus_add_device(s_bus, &sht_cfg, &s_shtc3);

    i2c_device_config_t rtc_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = I2C_ADDR_PCF85063,
        .scl_speed_hz = 100000,
    };
    i2c_master_bus_add_device(s_bus, &rtc_cfg, &s_rtc);
    return true;
}

i2c_master_bus_handle_t bsp_i2c_get_bus(void) {
    if (!s_bus) bsp_sensors_init();
    return s_bus;
}

bool bsp_shtc3_read(float *temp_c, float *hum_pct) {
    if (!s_shtc3) return false;
    uint8_t wake[2] = {0x35, 0x17};
    uint8_t meas[2] = {0x78, 0x66};
    uint8_t sleep[2] = {0xB0, 0x98};
    uint8_t buf[6] = {0};

    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt > 0) vTaskDelay(pdMS_TO_TICKS(12));
        if (i2c_master_transmit(s_shtc3, wake, 2, 100) != ESP_OK) continue;
        vTaskDelay(pdMS_TO_TICKS(2));
        bool ok_i2c = (i2c_master_transmit(s_shtc3, meas, 2, 100) == ESP_OK);
        if (ok_i2c) {
            vTaskDelay(pdMS_TO_TICKS(20));
            ok_i2c = (i2c_master_receive(s_shtc3, buf, 6, 100) == ESP_OK);
        }
        // Always put SHTC3 back to sleep once woken (~0.3 uA vs ~270 uA).
        (void)i2c_master_transmit(s_shtc3, sleep, 2, 100);
        if (!ok_i2c) continue;
        if (fw_shtc3_crc8(buf, 2) != buf[2] || fw_shtc3_crc8(buf + 3, 2) != buf[5]) continue;

        uint16_t raw_t = ((uint16_t)buf[0] << 8) | buf[1];
        uint16_t raw_h = ((uint16_t)buf[3] << 8) | buf[4];
        // Official Waveshare V1 board self-heating compensation (-4.0 C on battery, -5.2 C when USB charging)
        float heat_comp = bsp_is_usb_powered() ? 5.2f : 4.0f;
        float t = 175.0f * (float)raw_t / 65536.0f - 45.0f - heat_comp;
        float h = 100.0f * (float)raw_h / 65536.0f;
        if (t > -40.0f && t < 85.0f && h >= 0.0f && h <= 100.0f) {
            *temp_c = t;
            *hum_pct = h;
            return true;
        }
    }
    return false;
}

bool bsp_rtc_get_time(rtc_datetime_t *dt) {
    if (!s_rtc) return false;
    uint8_t reg = 0x04;
    uint8_t buf[7] = {0};
    if (i2c_master_transmit_receive(s_rtc, &reg, 1, buf, 7, 100) != ESP_OK) return false;
    // PCF85063 bit 7 of seconds register is Oscillator Stop (OS): time is invalid if set.
    if (buf[0] & 0x80) return false;
    rtc_datetime_t cand = {
        .second  = bcd2dec(buf[0] & 0x7F),
        .minute  = bcd2dec(buf[1] & 0x7F),
        .hour    = bcd2dec(buf[2] & 0x3F),
        .day     = bcd2dec(buf[3] & 0x3F),
        .weekday = buf[4] & 0x07,
        .month   = bcd2dec(buf[5] & 0x1F),
        .year    = 2000 + bcd2dec(buf[6]),
    };
    if (cand.second > 59 || cand.minute > 59 || cand.hour > 23 ||
        cand.month < 1 || cand.month > 12 || cand.day < 1 || cand.day > 31) {
        return false;
    }
    *dt = cand;
    return true;
}

bool bsp_rtc_set_time(const rtc_datetime_t *dt) {
    if (!s_rtc) return false;
    uint8_t buf[8] = {
        0x04,
        dec2bcd((uint8_t)dt->second),
        dec2bcd((uint8_t)dt->minute),
        dec2bcd((uint8_t)dt->hour),
        dec2bcd((uint8_t)dt->day),
        (uint8_t)(dt->weekday & 0x07),
        dec2bcd((uint8_t)dt->month),
        dec2bcd((uint8_t)(dt->year >= 2000 ? dt->year - 2000 : dt->year)),
    };
    esp_err_t err = i2c_master_transmit(s_rtc, buf, 8, 100);
    if (err != ESP_OK) ESP_LOGE(TAG, "RTC set failed: %d", err);
    return err == ESP_OK;
}
