# X4 USB 调试

原版 X4 使用 ESP32-C3 内置 USB Serial/JTAG。使用支持数据传输的 USB 线，唤醒阅读器，保持在要检查的页面。更新写入期间不要拔线或复位。设备充电只能证明供电正常。

[诊断工具](../../../tools/x4_usb.py)使用 115200 波特率，不切换启动模式，不执行刷写。以下命令在仓库根目录运行，替换为实际串口。

```sh
python3 -m pip install pyserial pillow
python3 tools/x4_usb.py list
python3 tools/x4_usb.py status --port /dev/cu.usbmodem101
python3 tools/x4_usb.py monitor --port /dev/cu.usbmodem101 --seconds 30
python3 tools/x4_usb.py screen --port /dev/cu.usbmodem101 --out x4.png
```

- `list` 只列出常见的 Espressif 原生串口。多个开发板可能共用同一个 USB 型号，按插拔前后的差异确认设备。macOS 也可使用 `ls /dev/cu.*`。只有蓝牙和 debug-console 时，先换数据线、接口或绕过扩展坞。
- `status` 需要 v0.9.7 或更新版本。发送 `CMD:HUB_STATUS`，返回固件版本、OTA 序号、当前和历史最低可用内部堆、启动毫秒数和 Wi-Fi 连接状态。看板完成刷新后会关闭自己开启的 Wi-Fi，wifi=0 本身不表示失败。
- `monitor` 仅显示 HUB 和 MEM 日志。打开后刷新看板或检查更新，可核对 HTTP 状态、响应大小、耗时和版本比较。v0.9.5 没有 HUB 专用日志。
- `screen` 发送已有的 `CMD:SCREENSHOT`。读取 48000 字节的单色缓冲区，旋转后输出 480 × 800 的 PNG。它可以检查布局，无法判断实物残影、亮度和刷新闪烁。截图可能包含私人内容，请选取新文件并妥善保存。
- 串口无法连接时，可在看板刷新后到网关「设备管理」查看版本、电量和最近请求。网关记录无法代替 USB 日志。

[安装与在线更新](installation.md) · [实机验收](validation.md)
