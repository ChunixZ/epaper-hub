# iPhone 伴侣 App

应用提供设备、内容、AI 和设置四个标签。X4 仅查看网关记录与版本。桥接与设备遥控用于微雪 1.54，网关数据由同一个树莓派服务提供。[系统架构](../../docs/architecture.md) · [操作手册](../../docs/products/waveshare-154/manual.html#companion)

在 Mac 上用 Xcode 打开 `ePaperHubApp/ePaperHubApp.xcodeproj`，选择开发团队和 `ePaperHubApp` scheme，连接 iPhone 后运行。工程同时包含主 App 与 WidgetKit 小组件，主 App 的部署目标为 iOS 16。[Xcode 工程](ePaperHubApp/ePaperHubApp.xcodeproj/project.pbxproj)

在 App「设置」中可以直接填写自己的网关地址。构建时也可以在 `ePaperHubApp/` 下新建本地 `Gateway.local.xcconfig`，填写 `EPAPER_GATEWAY_HOST = gateway.example:8080` 来配置主 App、快捷指令和小组件的默认地址。如果网关使用 HTTPS，同时设置 `EPAPER_GATEWAY_SCHEME = https`。主 App 已保存的自定义地址优先，原示例地址自动使用部署默认值。
