# 硬件实测档案（ESP32-S3-ePaper-1.54 V1）

> 采集时间：2026-12-09  
> 采集方式：macOS `ioreg` USB 枚举 + 串口启动日志捕获 + ESP32-S3 ROM Bootloader 只读寄存器/SPI 探测

---

## 1. USB 枚举信息

- **Vendor / Product**：`Espressif` / `USB JTAG/serial debug unit`
- **VID / PID**：`0x303A` / `0x1001`（`bcdDevice = 0x0101`）
- **链路速率与供电申请**：USB Full Speed `12 Mbps`，`500 mA`
- **USB 接口**：
  - Interface 0/1：CDC ACM 虚拟串口（macOS 设备节点 `/dev/cu.usbmodem*`、`/dev/tty.usbmodem*`）
  - Interface 2：Vendor-specific USB JTAG 调试接口
- **原生 USB 引脚**：`GPIO19`（USB D-）、`GPIO20`（USB D+）

---

## 2. 主控芯片与 eFuse 实测

通过 ROM Bootloader `READ_REG` 实测结果：

- **Chip Magic (`0x40001000`)**：`0x00000009`（ESP32-S3）
- **芯片型号**：`ESP32-S3FH4R2`
- **封装 / 硅片版本**：`PKG_VERSION = 0`（QFN56），Wafer `v0.2`，Bootloader 报告 eFuse Block `v1.3`
- **存储**：4 MB 内置 Flash（XMC）和 2 MB 内置 PSRAM（AP_3v3）。

### 安全与调试位（eFuse BLOCK0）

- `WR_DIS`: `0x00000000`
- `REPEAT_DATA0..4`: `0x00000000` `0x0000d1f5` `0x00000000` `0x00000000` `0x00000000`
- `SECURE_BOOT_EN`: `0`（未开启安全启动）
- `SPI_BOOT_CRYPT_CNT`: `0`（未开启 Flash 加密）
- `DIS_DOWNLOAD_MODE`: `0`、`DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE`: `0`、`ENABLE_SECURITY_DOWNLOAD`: `0`
- `DIS_USB_JTAG`: `0`、`HARD_DIS_JTAG`: `0`、`DIS_USB_OTG`: `0`

结论：**芯片处于完全开放的开发状态，可直接通过 USB-Serial/JTAG 烧录固件和进行 JTAG 调试。**

---

## 3. Flash 与 PSRAM 实测

### SPI Flash
- **物理容量与型号**：**4 MB**（合封于芯片内部）
- **JEDEC ID (`0x9F`)**：`0x20 0x40 0x16`
  - Manufacturer: `0x20`（XMC / 武汉新芯）
  - Memory Type: `0x40`
  - Capacity: `0x16`（`1 << 22 = 4 MB`）
- **Status Registers**：`SR1 = 0x00`，`SR2 = 0x02`（`QE = 1`，已启用 Quad 模式）
- **工作模式**：`QIO` @ `80 MHz`
- **出厂镜像 MD5 指纹**（便于日后对比是否改动过）：
  - Bootloader (`0x000000` - `0x008000`)：`5dd23124b93af7804c37a0aa8c476bee`
  - Partition Table (`0x008000` - `0x009000`)：`71e9c48d501370c48cc75431329ed687`
  - Full 4MB Flash (`0x000000` - `0x400000`)：`cbdc9e3fe54811d9d84c7defd54ce8b6`

### PSRAM
- **容量与规格**：**2 MB**（合封于芯片内部，3.3V Quad SPI，`AP_3v3`，105°C）
- **运行速率**：`80 MHz`，启动自检 `SPI SRAM memory test OK`

---

## 4. 出厂固件与分区表

- **Project Name**：`02_ePaper_1_54_Test`
- **App Version**：`1`
- **Compile Time**：`Aug 27 2025 18:05:16`
- **ESP-IDF Version**：`v5.4.2`（CPU 运行频率 `160 MHz`，双核启动）
- **ELF SHA256 前缀**：`e8cad13ac`

### 分区表

| # | Label | Usage | Type / SubType | Offset | Length | 大小 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | `nvs` | WiFi data | `01 / 02` | `0x00009000` | `0x00006000` | 24 KB |
| 1 | `phy_init` | RF data | `01 / 01` | `0x0000F000` | `0x00001000` | 4 KB |
| 2 | `factory` | factory app | `00 / 00` | `0x00010000` | `0x003F0000` | ~3.94 MB |

### 出厂固件启动行为摘要（12 秒日志观察）

[串口启动日志](factory-boot.txt)

1. 初始化 `GPIO6 / 17 / 42` 电源控制引脚；
2. 初始化 SPI 与 1.54" 墨水屏控制引脚（`GPIO8/9/10/11`）及 LVGL tick 定时器；
3. 读取 I2C 总线上的 **SHTC3** 温湿度传感器，识别到芯片 ID `0x0887`；
4. 初始化 `GPIO0` / `GPIO18` 按键输入；
5. 尝试以 1-bit SDMMC（`GPIO39/40/41`）挂载 TF 卡（未插卡时报 `ESP_ERR_TIMEOUT` 0x107，不中止启动）；
6. 启动 Wi-Fi STA（约 3.2s），随后于约 6.27s 关闭 Wi-Fi 并拉起 BLE（`GATTC_DEMO` 执行一次约 0.46s 的蓝牙扫描后关闭）；
7. 初始化 **ES8311** 音频编解码器（Slave 模式，`16 kHz / 16-bit / 2ch`，功放 PA 引脚 `GPIO46`，增益 `6`）并点亮/控制 `GPIO3` 指示灯。

---

## 5. 外设与 GPIO 引脚映射

> **来源标注**：`[实测]` 表示已在当前板子启动日志中直接观察到；`[官方]` 表示来自 Waveshare ESP32-S3-ePaper-1.54 官方资料/原理图。

### 1.54" 墨水屏（SPI，200×200）

| 功能 | GPIO | 方向 / 说明 | 来源 |
| --- | --- | --- | --- |
| `EPD_PWR` (`EPD3V3_EN`) | `GPIO6` | Output，墨水屏 3.3V 电源开关（**通常为低电平有效**） | `[实测]` `[官方]` |
| `EPD_BUSY` | `GPIO8` | Input（Pullup），墨水屏忙状态信号 | `[实测]` `[官方]` |
| `EPD_RST` | `GPIO9` | Output（Pullup），复位 | `[实测]` `[官方]` |
| `EPD_DC` | `GPIO10` | Output（Pullup），数据/命令选择 | `[实测]` `[官方]` |
| `EPD_CS` | `GPIO11` | Output（Pullup），SPI 片选 | `[实测]` `[官方]` |
| `EPD_SCK` | `GPIO12` | SPI 时钟 | `[官方]` |
| `EPD_MOSI` | `GPIO13` | SPI 数据输出 | `[官方]` |

### 共享 I2C 总线

| 功能 | GPIO | 说明 | 来源 |
| --- | --- | --- | --- |
| `I2C_SDA` | `GPIO47` | I2C 数据线 | `[实测]` `[官方]` |
| `I2C_SCL` | `GPIO48` | I2C 时钟线 | `[实测]` `[官方]` |

挂在 I2C 总线上的器件：
- **SHTC3** 温湿度传感器：默认地址 `0x70`，实测芯片 ID `0x0887` `[实测]`
- **ES8311** 音频编解码器：控制通道经 I2C0 初始化成功 `[实测]`（典型地址 `0x18`）
- **PCF85063** RTC 实时时钟：地址 `0x51`，中断引脚 `GPIO5` `[官方]`

### 音频子系统（ES8311 + 功放）

| 功能 | GPIO | 说明 | 来源 |
| --- | --- | --- | --- |
| `I2S_MCLK` | `GPIO14` | 主时钟（`use_mclk: 1`） | `[实测]` `[官方]` |
| `I2S_BCLK` | `GPIO15` | 位时钟 | `[实测]` `[官方]` |
| `I2S_DIN` | `GPIO16` | 麦克风录音输入 | `[实测]` `[官方]` |
| `I2S_WS` | `GPIO38` | 左右声道时钟（LRCK） | `[实测]` `[官方]` |
| `I2S_DOUT` | `GPIO45` | 扬声器播放输出 | `[实测]` `[官方]` |
| `AUDIO_PWR` | `GPIO42` | Output，音频电源使能 | `[实测]` `[官方]` |
| `PA_EN` | `GPIO46` | Output，功放使能（出厂配置 `pa_gain: 6`） | `[实测]` |

### TF / MicroSD 卡槽（1-bit SDMMC）

| 功能 | GPIO | 说明 | 来源 |
| --- | --- | --- | --- |
| `SD_CLK` | `GPIO39` | SDMMC 时钟 | `[实测]` `[官方]` |
| `SD_D0` | `GPIO40` | SDMMC 数据线 0 | `[实测]` `[官方]` |
| `SD_CMD` | `GPIO41` | SDMMC 命令线 | `[实测]` `[官方]` |

### 电源管理、按键、指示灯与串口

| 功能 | GPIO | 说明 | 来源 |
| --- | --- | --- | --- |
| `BOOT` 按键 | `GPIO0` | Input（Pullup），下载模式/用户按键 | `[实测]` `[官方]` |
| `LED` 指示灯 | `GPIO3` | Output（Pullup），板载状态灯 | `[实测]` `[官方]` |
| `BAT_ADC` | `GPIO4` | 电池电压 ADC 采样（分压比约 1/2，`VBAT ≈ VADC × 2`） | `[官方]` |
| `PWR_HOLD` (`BAT_Control`) | `GPIO17` | Output，**电池供电自锁脚**，需拉高维持供电 | `[实测]` `[官方]` |
| `PWR` 按键 (`BAT_KEY`) | `GPIO18` | Input（Pullup），电源/唤醒键（低电平有效） | `[实测]` `[官方]` |
| `USB_D-` / `USB_D+` | `GPIO19` / `GPIO20` | 原生 USB-Serial/JTAG | `[官方]` |
| `U0TXD` / `U0RXD` | `GPIO43` / `GPIO44` | 预留扩展 UART0 | `[官方]` |

---

## 6. 自研固件注意事项（已结合微雪 V1 官方源码实测核对）

1. **三路电源脚极性（来自微雪官方 V1 `port_power.cpp` 实证）**：
   - `GPIO17`（`VBAT_PWR_PIN`）：**高电平 `1` 开启**（电池供电自锁）。进入 Deep Sleep 前必须保持 `ESP_PD_DOMAIN_RTC_PERIPH` 开启，并通过 `rtc_gpio_init` + `rtc_gpio_set_direction(OUTPUT_ONLY)` + `rtc_gpio_set_level(1)` + `rtc_gpio_hold_en(GPIO_NUM_17)` + `gpio_deep_sleep_hold_en()` 锁定输出高电平；唤醒初始化时先设置数字高电平再释放 hold，避免电池瞬断。彻底关机时释放 hold 并拉低 `0`（等待 250ms 让电池电容放尽）。
   - `GPIO6`（`EPD_PWR_PIN`）：**低电平 `0` 开启墨水屏 3.3V**，高电平 `1` 关闭（Deep Sleep 期间保持 `1` 防漏电）。
   - `GPIO42`（`Audio_PWR_PIN`）：**低电平 `0` 开启音频供电**，高电平 `1` 关闭。
   - `GPIO3`（`LED_PIN`）：低电平 `0` 点亮，高电平 `1` 熄灭。
2. **实机外壳物理方位（V1 实机核对）**：
   - **顶部正中**：扬声器（Speak）开槽
   - **右侧上方**：TF / MicroSD 卡槽（FAT32）；其下方依次为 **上键 `BOOT` (`GPIO0`)** 与 **下键 `PWR` (`GPIO18`)**
   - **正面左下角**：绿色状态指示灯（`LED` `GPIO3`）
   - **底部正中**：`USB-C` 充电/烧录口；其**左右两侧**为双麦克风（`Mic`）拾音孔
2. **三路低功耗唤醒（`ESP_EXT1_WAKEUP_ANY_LOW`）**：
   - `GPIO0`（`BOOT`）、`GPIO18`（`PWR`）、`GPIO5`（`PCF85063 RTC_INT`，需启用 `rtc_gpio_pullup_en(GPIO_NUM_5)`）可同时作为 Deep Sleep 唤醒源；同时支持 ESP32 内部 timer 唤醒。
3. **传感器与电池校准参数（来自微雪官方 V1 源码）**：
   - 电池 ADC：`ADC_UNIT_1 / ADC_CHANNEL_3`（`GPIO4`），12dB 衰减曲线拟合校准，`Vbat = mV * 0.001 * 2`，满电 `4.12V`、空电 `3.00V`。
   - SHTC3 温湿度：官方带 `4°C` 板级温升补偿（`temp = 175 * raw / 65536 - 45 - 4`）。
4. **存储配置（V1 vs V2 差异）**：本板为 **V1（`ESP32-S3FH4R2`，4MB Flash + 2MB Quad PSRAM）**，PSRAM 需选 **Quad Mode** 而非 Octal Mode，Flash Size 选 **4MB**。
5. **出厂固件备份**：完整 4MB Flash 的 MD5 为 `cbdc9e3fe54811d9d84c7defd54ce8b6`，已备份于本地 `backups/factory_4mb.bin`（已加入 `.gitignore`）。
