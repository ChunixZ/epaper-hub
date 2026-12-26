# 树莓派网关开发

Go 负责 HTTP、React 静态资源、设备注册、微雪遥测和双设备 OTA。Python 通过私有 Unix 套接字处理现有鉴权、采集、快照、诊断、媒体和语音。两者共享 SQLite 和一个 Docker 容器。网关从 `gateway/` 目录启动。

[部署](../docs/operations/deployment.md) · [备份和回退](../docs/operations/backup-restore.md) · [发布固件](../docs/operations/firmware-release.md) · [架构](../docs/architecture.md)

## 本地开发

使用 Go 1.26、Node.js 22 及 Python 3.12。完整媒体处理还需要 FFmpeg、FLAC 和中文字体。以下命令从仓库根目录开始。

```sh
cd gateway
python3.12 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
npm --prefix frontend ci
npm --prefix frontend run build
go test ./...
go vet ./...
PYTHONPATH=. python tests/compact.py
PYTHONPATH=. python tests/widget.py
PYTHONPATH=. python tests/x4_cards.py
PYTHONPATH=. python tests/x4_study.py
python tests/smoke.py
HUB_LISTEN=127.0.0.1:8080 EPAPER_DATA_DIR="$PWD/data" go run ./cmd/hub
```

前端修改后重新构建。管理页为 `/`，全屏看板为 `/kiosk`。React 管理导航、设备页、发布页和看板。旧表单与画布仍使用 `frontend/public/controller.js` 处理交互。测试使用临时数据和本机 18732 端口，不接入生产数据库。

本机启动开发网关后，可在另一终端执行 `npm --prefix frontend run test:ui`。需要已安装的 Chrome。通过 HUB_TEST_URL 选择本机测试地址，默认使用 127.0.0.1 的 8080 端口。

## 网页主题

管理后台和全屏看板顶部的「界面主题」可选择「跟随系统」「浅色」或「深色」。管理后台默认跟随系统，看板默认深色并沿用原有选择。登录前也可以切换。浏览器分别保存两个页面的偏好，同一站点的多个后台标签页会同步更新。浏览器禁用本地存储时，选择仅在当前页面有效。

网页主题不会改变微雪布局演示、相片、二维码或设备的显示设置。更新部署时要一起发布前端构建目录中的 `theme.js` 和 `theme.css`。

## 发布 X4 固件

按[发布流程](../docs/operations/firmware-release.md)在开发机签名，网关仅接收清单与应用镜像。
