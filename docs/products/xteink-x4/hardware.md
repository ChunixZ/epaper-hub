# X4 固件目标

本项目针对原版 Xteink X4，ESP32-C3，板型标记 `x4`，竖屏 480 × 800。X4 Pro 和 X4 Classic 使用不同镜像与按键映射，不适用本指南。

CrossPoint 2.0.0 的[分区表](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.0.0/partitions.csv)定义两个 0x640000 字节的应用槽。SD 更新和网关 OTA 均使用应用镜像。不要选择 factory 合并镜像或微雪的 ESP32-S3 镜像。

microSD 与显示屏共享 SPI。看板使用 `/.crosspoint/epaper-hub-0.json` 和 `/.crosspoint/epaper-hub-1.json` 轮换缓存，单份上限 24 KiB。备份时保留整个隐藏目录。
