# iPhone 伴侣 App

应用提供首页、设备、内容和 AI 四个标签，冷启动进入首页。首页集中展示天气、室内环境、家庭主机、设备摘要和公共工具；右上角进入全局设置。X4 仅查看网关记录与版本。桥接、设备遥控和网络管理用于微雪 1.54，网关数据由独立公共数据层提供。[系统架构](../../docs/architecture.md) · [操作手册](../../docs/products/waveshare-154/manual.html#companion)

在 Mac 上用 Xcode 打开 `ePaperHubApp/ePaperHubApp.xcodeproj`，选择开发团队和 `ePaperHubApp` scheme，连接 iPhone 后运行。工程同时包含主 App 与 WidgetKit 小组件，主 App 的部署目标为 iOS 16。[Xcode 工程](ePaperHubApp/ePaperHubApp.xcodeproj/project.pbxproj)

在 App「首页 → 右上角设置」中可以直接填写自己的网关地址。构建时也可以在 `ePaperHubApp/` 下新建本地 `Gateway.local.xcconfig`，填写 `EPAPER_GATEWAY_HOST = gateway.example:8080` 来配置主 App、快捷指令和小组件的默认地址。如果网关使用 HTTPS，同时设置 `EPAPER_GATEWAY_SCHEME = https`。主 App 已保存的自定义地址优先，原示例地址自动使用部署默认值。

App 0.9.3 在「设备 → 微雪 1.54 → 状态上报」提供默认每 1 小时的定时上报。需配套网关和微雪固件，设备通过 Wi-Fi 自行上报，手机无需常驻；X4 不增加此设置。保存后可在蓝牙连接时点「立即同步设置与状态」，再检查设备应用情况。[详细说明](../../docs/products/ios/status-reporting.md)

在 Mac 上从仓库根目录运行 `clients/ios/tests/run.sh` 可离线检查首页默认导航、设备查看与内容编辑解耦、共享请求合并、网关及令牌切换隔离、遥测时效、设备导航、X4 上报和版本比较、主机读数、告警去重、历史曲线、续航估算、小组件网关及设备隔离、控灯目标、推图队列、照片裁剪与点阵、书库回执、阅读进度、OTA 核验和 AI 操作确认。新版导航与真机验收见[改版方案](../../docs/products/ios/redesign.md)，此前界面和蓝牙验收见[优化计划](../../docs/products/ios/optimization.md)。
