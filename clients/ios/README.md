# iPhone 伴侣 App

应用提供设备、内容、AI 和设置四个标签。X4 仅查看网关记录与版本。桥接与设备遥控用于微雪 1.54，网关数据由同一个树莓派服务提供。[系统架构](../../docs/architecture.md) · [操作手册](../../docs/products/waveshare-154/manual.html#companion)

在 Mac 上用 Xcode 打开 `ePaperHubApp/ePaperHubApp.xcodeproj`，选择开发团队和 `ePaperHubApp` scheme，连接 iPhone 后运行。工程同时包含主 App 与 WidgetKit 小组件，主 App 的部署目标为 iOS 16。[Xcode 工程](ePaperHubApp/ePaperHubApp.xcodeproj/project.pbxproj)

在 App「设置」中填写自己的网关地址。小组件默认访问 `http://epaper-hub.local:8080`，也可以在 Widget target 的 Build Settings 中覆盖 `EPAPER_WIDGET_GATEWAY_URL`。
