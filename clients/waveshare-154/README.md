# 微雪 1.54 固件

适用于 Waveshare ESP32-S3-ePaper-1.54 V1。项目使用 ESP-IDF v5.4.2，应用和板级驱动位于 `main/`，双槽 OTA 布局定义在 `partitions.csv`。[使用手册](../../docs/products/waveshare-154/manual.html) · [固件参考](../../docs/products/waveshare-154/firmware-reference.md) · [硬件实测](../../docs/products/waveshare-154/hardware.md)

## 构建与安装

CMake 从[全局版本台账](../../firmware-versions.json)读取微雪版本并写入应用描述符。在仓库根目录使用 Docker 构建，产物写入 `clients/waveshare-154/build/`。

```sh
docker run --rm -v "$PWD/clients/waveshare-154:/repo/clients/waveshare-154" -v "$PWD/tools:/repo/tools:ro" -v "$PWD/firmware-versions.json:/repo/firmware-versions.json:ro" -w /repo/clients/waveshare-154 espressif/idf:v5.4.2 idf.py build
```

部署专用镜像可在固件目录新建本地 `sdkconfig.local`，用 `CONFIG_EPAPER_DEFAULT_GATEWAY_URL="http://gateway.example:8080"` 指定实际网关地址。使用新构建目录合并两份配置。

```sh
idf.py -B build_deployment -DSDKCONFIG=build_deployment/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.local" build
```

固件在首次配置或设备仍使用原示例地址 `http://epaper-hub.local:8080` 时选用部署默认值。设备已保存的自定义地址优先。

首次安装通过 USB 写入微雪 V1 的 bootloader、分区表、OTA 初始数据和应用镜像。以下地址与仓库中的分区布局配套。

```sh
python3 -m esptool --chip esp32s3 -b 460800 write_flash \
  0x0 clients/waveshare-154/build/bootloader/bootloader.bin \
  0x8000 clients/waveshare-154/build/partition_table/partition-table.bin \
  0xf000 clients/waveshare-154/build/ota_data_initial.bin \
  0x20000 clients/waveshare-154/build/epaper_hub_v1.bin
```

后续可在网关 Web 管理页发布 `epaper_hub_v1.bin`，经 Wi-Fi 或 iPhone 蓝牙中转更新。[网关运维说明](../../gateway/README.md)

## 本机回归测试

v0.9.26 新增默认 1 小时的[定时状态上报](../../docs/products/ios/status-reporting.md)。通过 App 微雪详情配置，设备使用已保存的 Wi-Fi 自醒上报，自动锁屏及 App 锁屏保留此能力；实体组合键关机和低电量保护不安排唤醒。X4 不增加该功能。需要升级配套网关和固件后生效。

在仓库根目录运行 `sh clients/waveshare-154/tests/host.sh`。需要支持 AddressSanitizer 和 UndefinedBehaviorSanitizer 的 C11 编译器，可通过 `CC=clang` 指定。摘要测试在 macOS 使用 CommonCrypto，Linux 需要 OpenSSL 开发库。测试在临时目录模拟存储卡和字体缓存，无需连接开发板。[测试范围与实机验收](../../docs/research/firmware-review.md#微雪-154)
