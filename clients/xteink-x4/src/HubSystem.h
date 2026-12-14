#pragma once
#include "HubInk.h"

namespace epaper_hub {
enum SystemRow { Fonts, WirelessBooks, Reading, Display, Update, Identity, Gateway, systemRows };

inline void drawLockMenu(DashboardCanvas& canvas, int width, int height, int row, LockMode active,
                         const char* message) {
  using namespace drawing;
  Ink ink(canvas);
  const int w = width - 2 * margin;
  ink.text(margin, 12, w, "屏幕与锁屏");
  ink.box(margin, 54, w, 2);
  const char* names[] = {"跟随网关", "固定一张照片", "阅读时显示书封", "空白锁屏", "跟随原生设置", "更多显示设置"};
  const char* notes[] = {"使用相框同步的壁纸", "选择本机缓存照片", "其他场景跟随网关", "休眠时清空屏幕",
                         "忽略网关壁纸", "打开 CrossPoint 显示选项"};
  const int step = (height - 128) / lockRows;
  for (int i = 0; i < lockRows; ++i) {
    const int y = 74 + i * step;
    const bool selected = row == i;
    if (selected) ink.box(margin, y, w, step - 5);
    const int line = y + (step - 5 - body.height) / 2;
    ink.text(margin + 16, line, w - 130, names[i], body, Align::Left, !selected);
    if (i == int(active)) ink.text(margin, line, w - 16, "已选", body, Align::Right, !selected);
  }
  ink.text(margin, height - 42, w, *message ? message : notes[row], body, Align::Center);
}

inline void drawSystem(DashboardCanvas& canvas, int width, int height, int row, const Config& config,
                       bool detached, const char* version, const char* message) {
  using namespace drawing;
  Ink ink(canvas);
  const int w = width - 2 * margin;
  ink.text(margin, 8, w, "系统设置");
  ink.text(margin, 8, w, version, body, Align::Right);
  ink.box(margin, 46, w, 2);
  ink.text(margin, 55, w, detached ? "已断开网关" :
           config.gatewayUrl.empty() ? "请检查 epaper-hub.json" : config.gatewayUrl);
  ink.text(margin, 88, w, "ID   " + (config.deviceId.empty() ?
           std::string(config.gatewayUrl.empty() ? "--" : "默认设备") : config.deviceId));
  const char* labels[] = {"中文字体下载", "无线书库", "阅读与字体选择", "屏幕与锁屏", "在线升级",
                          "独立设备 ID", detached ? "重新连接网关" : "断开网关"};
  const int step = (height - 178) / systemRows;
  for (int i = 0; i < systemRows; ++i) {
    const int y = 129 + i * step;
    if (row == i) ink.box(margin, y, w, step - 4);
    ink.text(margin + 14, y + (step - 4 - body.height) / 2, w - 28, labels[i], body, Align::Left, row != i);
  }
  ink.text(margin, height - 40, w, message, body, Align::Center);
}
}  // namespace epaper_hub
