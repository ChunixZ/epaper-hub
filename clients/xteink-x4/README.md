# Xteink X4

[设备使用](../../docs/products/xteink-x4/README.md) · [安装与配置](../../docs/products/xteink-x4/installation.md) · [实机验收](../../docs/products/xteink-x4/validation.md) · [USB 调试](../../docs/products/xteink-x4/usb.md)

## 构建

使用 Python 3.10–3.14 和 Git。建议在独立 Python 虚拟环境中安装 CrossPoint 使用的 PlatformIO Core。在仓库根目录运行：

```sh
python -m pip install pioarduino==6.1.19
python clients/xteink-x4/build.py --baseline
python clients/xteink-x4/build.py --current
```

基线与修改版分别输出到 `build/crosspoint-2.0.0-x4-baseline.bin` 和 `build/epaper-hub-x4-v0.9.8.bin`（示例）。`--current` 读取[版本台账](../../firmware-versions.json)中最近分配给 X4 的版本。同号不同内容会拒绝覆盖。脚本固定 CrossPoint 2.0.0 的提交，拉取依赖并应用首页与 OTA 补丁。`--release` 可指定已分配的 X4 内部 OTA 序号。X4 使用仓库中的 `ota-public-key.pem` 验证树莓派提供的发布清单。

自编译镜像无法打开需要官方发布版密钥的 Readium LCP 图书。CrossPoint 代码采用 MIT 许可证。[上游发布流程](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.0.0/.github/workflows/release.yml) · [许可证](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.0.0/LICENSE)

[本地签名与分渠道发布](../../docs/operations/firmware-release.md) · [设备上报](../../contracts/telemetry.md)

## 看板预览

先执行上面的集成构建，再从仓库根目录运行 `sh clients/xteink-x4/tests/preview.sh`。脚本用 clang++、AddressSanitizer 和 UndefinedBehaviorSanitizer 运行[布局测试](tests/dashboard_preview.cpp)，生成的 PGM 位图位于本客户端的 `build/dashboard-preview/`。

预览使用上游 UTF-8 解码器和固件的[单色绘制代码](src/HubDashboardLayout.cpp)，每次写像素都检查内容区和按键区的边界。示例数据只使用内置字形。阅读器的外部字体回退、实际按键、残影和刷新耗时须在真机检查。修改内置字形后，在 Mac 的仓库根目录运行 `swift tools/gen_zh_font.swift --x4` 仅重新生成 X4 字库。
