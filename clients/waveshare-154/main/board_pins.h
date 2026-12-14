#pragma once
#include "driver/gpio.h"

// Waveshare ESP32-S3-ePaper-1.54 V1 (ESP32-S3FH4R2) verified hardware map
#define EPD_WIDTH           200
#define EPD_HEIGHT          200
#define EPD_BUF_SIZE        5000

// SPI2 e-Paper (SSD1681 / GDEY0154D67)
#define EPD_SPI_HOST        SPI2_HOST
#define EPD_PIN_BUSY        GPIO_NUM_8
#define EPD_PIN_RST         GPIO_NUM_9
#define EPD_PIN_DC          GPIO_NUM_10
#define EPD_PIN_CS          GPIO_NUM_11
#define EPD_PIN_SCK         GPIO_NUM_12
#define EPD_PIN_MOSI        GPIO_NUM_13

// Power rails (verified from Waveshare V1 port_power.cpp)
#define PIN_EPD_PWR         GPIO_NUM_6   // Active LOW: 0=ON, 1=OFF
#define PIN_AUDIO_PWR       GPIO_NUM_42  // Active LOW: 0=ON, 1=OFF
#define PIN_VBAT_HOLD       GPIO_NUM_17  // Active HIGH: 1=ON, 0=OFF (latch!)
#define PIN_LED             GPIO_NUM_3   // Active LOW: 0=ON, 1=OFF

// Buttons & RTC interrupt (all active LOW, EXT1 wake capable)
#define PIN_BTN_BOOT        GPIO_NUM_0
#define PIN_BTN_PWR         GPIO_NUM_18
#define PIN_RTC_INT         GPIO_NUM_5

// Battery ADC (GPIO4 = ADC1_CH3, 2x divider)
#define BAT_ADC_CHANNEL     ADC_CHANNEL_3

// I2C0 shared bus (SHTC3 0x70, PCF85063 0x51, ES8311 0x18)
#define PIN_I2C_SDA         GPIO_NUM_47
#define PIN_I2C_SCL         GPIO_NUM_48
#define I2C_ADDR_SHTC3      0x70
#define I2C_ADDR_PCF85063   0x51

// 1-bit SDMMC TF card
#define PIN_SD_CLK          GPIO_NUM_39
#define PIN_SD_D0           GPIO_NUM_40
#define PIN_SD_CMD          GPIO_NUM_41
#define SDCARD_MOUNT_POINT  "/sdcard"

// I2S Audio (ES8311)
#define PIN_I2S_MCLK        GPIO_NUM_14
#define PIN_I2S_BCLK        GPIO_NUM_15
#define PIN_I2S_DIN         GPIO_NUM_16
#define PIN_I2S_WS          GPIO_NUM_38
#define PIN_I2S_DOUT        GPIO_NUM_45
#define PIN_PA_EN           GPIO_NUM_46
