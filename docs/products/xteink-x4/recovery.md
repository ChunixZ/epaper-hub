# X4 恢复与排错

官方恢复镜像为 [CrossPoint 2.0.0 发布页](https://github.com/crosspoint-reader/crosspoint-reader/releases/tag/2.0.0) 的 `crosspoint-2.0.0-x3-x4.bin`。本机副本在 `backups/xteink-x4/`。它恢复 CrossPoint 阅读系统，不含 ePaper Hub。历史 SD 备份中的 `update.bin` 内部校验失败，不能用来恢复。官方文件摘要见[验收记录](validation.md)。

**能进入设置时**，从 Settings → System → SD Card Firmware Update 选已核验的官方文件。确认写入后等待自动重启。

**无法进入设置时**，原版 X4 关机，按住侧面向上键再按电源键，选择官方文件。此入口依赖 CrossPoint 能启动到恢复逻辑。若只演练恢复，停在文件选择页。此模式按返回会再次打开列表。确认没有校验或写入任务后，按下并松开 Reset，再按住电源键数秒，不按向上键。若入口不可达，停止尝试，记录屏幕提示、型号和版本。

| 屏幕现象 | 先检查 |
| --- | --- |
| 首页没有入口 | 检查设置右侧 Wi-Fi 图标。配置缺失不会隐藏入口 |
| Set up epaper-hub.json | 卡根目录、JSON 格式、1 KiB 上限、HTTP 地址是否带路径 |
| Gateway unavailable | 同一 Wi-Fi 能否访问网关，确认端口和局域网隔离设置 |
| Check device token | 核对网关鉴权开关及卡上令牌 |
| Updated - cache write failed | 在线数据已更新，检查卡空间及写入能力 |
| Invalid ePaper Hub signature | 暂停升级，核对发布公钥和签名清单 |

[启动源码](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.0.0/src/main.cpp) · [SD 更新逻辑](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.0.0/src/activities/settings/SdFirmwareUpdateActivity.cpp)
