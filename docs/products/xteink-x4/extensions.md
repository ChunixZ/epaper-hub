# X4 功能扩展

[看板使用](README.md) · [网关管理](../gateway/README.md) · [快照与推送协议](../../../contracts/kiosk-snapshot.md) · [真机验收](validation.md)

## 已实现的路径

v0.9.10 用便签验证了整条链路。管理员在 [React 看板配置](../../../gateway/frontend/src/X4Dashboard.jsx)录入内容，[Go 配置接口](../../../gateway/internal/hub/dashboard.go)按阅读器 ID 保存到 SQLite，Python [便签绘制](../../../gateway/backend/media/x4_note.py)生成两行单色位图。[Go 推送](../../../gateway/internal/hub/push.go)沿设备建立的连接发送完整精简快照。固件的[数据层](../../../clients/xteink-x4/src/HubDashboardData.cpp)验证快照并轮换缓存，[布局层](../../../clients/xteink-x4/src/HubDashboardLayout.cpp)负责显示。新内容沿用现有便签格式时可以只更新网关。

v0.9.11 增加[功能中心和按键导航](../../../clients/xteink-x4/src/HubSections.h)。[月历和晨报](../../../clients/xteink-x4/src/HubDailyLayout.cpp)直接在 X4 上绘制，复用[画线与文字排版](../../../clients/xteink-x4/src/HubInk.h)、快照缓存和推送连接。后续页面可以在功能中心注册入口和按键，再按需要扩展快照中的少量字段。

v0.9.12 把米家、词卡和照片接入同一套[分批下载协议](../../../contracts/x4-cards.md)。网关负责[排版和抖动](../../../gateway/backend/media/x4_cards.py)，X4 使用[按页读取](../../../clients/xteink-x4/src/HubCards.cpp)，只保留当前位图。米家通过[独立授权接口](../../../gateway/backend/api/x4.py)处理开关。

v0.9.13 增加[离线作答日志](../../../clients/xteink-x4/src/HubReviews.cpp)，将旧版浏览和学习模式分开。网关在[一次事务](../../../gateway/backend/media/x4_study.py)内完成收据去重和复习排程。管理后台的[单词本](../../../gateway/frontend/src/Vocab.jsx)显示当前词库汇总。

v0.9.14 使用[独立相框包](../../../gateway/backend/media/x4_frame.py)。[轮播和分块绘制](../../../clients/xteink-x4/src/HubFrame.h)复用原有 SD 卡下载和缓存校验。待机入口在[小型补丁](../../../clients/xteink-x4/patches/frame-sleep.patch)中，未启用或壁纸校验失败时走 CrossPoint 原流程。

## 后续建议

1. 先完成三页实机验收，关注联网耗时、翻页残影和休眠重连。
2. 增加查词时复用网关词典。
3. 检查多次轮播后的残影和 USB 供电切换，按实测结果调整刷新策略。
4. 为传书保留原始 EPUB，再为 CrossPoint 的 OPDS 浏览器提供目录和原书下载。现有文本同步继续可用。

## 选择接入方式

- **顶部摘要** 使用 416 × 56 便签区，适合最多 32 个字的提醒。新增自动内容源时先约定手写便签优先级，避免后台任务覆盖用户输入。
- **独立页面** 适合需要翻页、详情和本地交互的内容。建议保留列表短按刷新、长按详情，从「功能」进入月历、晨报或后续新增页面。离开页面时恢复原有页码。
- **大文件** 只在推送中带受控的资源标识和摘要。480 × 800 的 1 位全屏原图为 48,000 字节，超过 24 KiB 快照上限。图片和书籍经独立鉴权接口分块下载到卡，不把完整文件内嵌进快照。
- **控制操作** 与展示分开。由用户在设备上明确确认后调用受限操作，区分已发送、已执行和失败。只读推送通道不接受任意命令、路径或固件写入。

## 验收

对新字段保留默认值和旧缓存兼容。用示例数据检查中文、空内容、横竖屏、网络中断、错误回执和休眠重连。将旧版固件接入升级后的网关，确认手动刷新和阅读仍可用。真机验证后再把对应功能标为已支持。
