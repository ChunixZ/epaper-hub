#include "HubInk.h"

#include <ctime>

namespace epaper_hub {
using namespace drawing;
namespace {
constexpr int portraitTable = 282;
constexpr int landscapeTable = 232;

void header(Ink& ink, int right, const DashboardView& view) {
  for (int i = 0; i < 4; ++i) ink.box(margin + (i % 2) * 14, 17 + (i / 2) * 14, 11, 11);
  ink.box(margin + 16, 19, 7, 7, false);
  const int end = ink.text(margin + 36, 12, 190, "ePaper Hub", title);
  ink.text(end + 10, 20, right - end - 128, view.version, small);
  if (view.battery >= 0 && view.battery <= 100) {
    ink.text(right - 115, 15, 76, std::to_string(view.battery) + "%", body, Align::Right);
    ink.frame(right - 31, 22, 28, 16, 2);
    ink.box(right - 2, 26, 2, 8);
    ink.box(right - 27, 26, (view.battery + 2) / 5, 8);
  }
  ink.box(margin, 58, right - margin, 2);
}

void overview(Ink& ink, int right, bool tall, const DashboardView& view) {
  const auto& s = view.snapshot;
  const int mid = (right + margin) / 2;
  const time_t ts = s.timestamp;
  tm local{};
  char date[12] = "--/--", clock[12] = "--:--";
  if (localtime_r(&ts, &local)) {
    strftime(date, sizeof(date), "%m/%d", &local);
    strftime(clock, sizeof(clock), "%H:%M", &local);
  }
  if (s.note.size() == 416 * 56 / 8) {
    const int left = tall ? (right + margin - 416) / 2 : margin;
    const int top = tall ? 102 : 62;
    for (int y = 0; y < 56; ++y)
      for (int x = 0; x < 416; ++x)
        if (s.note[y * 52 + x / 8] & (0x80 >> (x % 8))) ink.box(left + x, top + y, 1, 1);
    if (tall) ink.text(margin, 66, 110, "便签");
    const std::string stamp = std::string(view.cached ? "缓存 " : "快照 ") + date + " " + clock;
    ink.text(right - 232, tall ? 66 : 74, 232, stamp, body, Align::Right);
    return;
  }
  const int y = tall ? 69 : 64;
  const int infoY = tall ? 127 : y + 13;
  const int infoX = tall ? margin : margin + 248;
  const int timeRight = tall ? right : right - 157;
  const bool available = s.temperature && std::isfinite(*s.temperature) && std::abs(*s.temperature) < 100;
  if (!s.showWeather) {
    const auto count = std::count_if(s.hosts.begin(), s.hosts.begin() + s.hostCount,
                                     [](const Host& h) { return h.online; });
    const auto end = ink.text(margin, y, 80, std::to_string(count), big);
    ink.text(end + 8, y + 20, 130, "/ " + std::to_string(s.hostCount) + " 台");
  } else if (available) {
    char number[12];
    snprintf(number, sizeof(number), "%.1f", *s.temperature);
    int start = margin;
    if (!s.weather.empty()) {
      ink.weather(margin + 26, y + 28, s.weather);
      start += 65;
    }
    const int end = ink.text(start, y, 144, number, big);
    ink.text(end + 2, y + 3, 44, "°C", unit);
  } else {
    ink.text(margin, y + 13, 172, "天气暂无");
  }
  ink.text(timeRight - 138, y, 138, clock, big, Align::Right);
  const std::string place = !s.showWeather ? "在线主机" : s.city + (s.city.empty() ? "" : " ") + s.weather;
  ink.text(infoX, infoY, tall ? mid - margin : timeRight - 150 - infoX, place);
  const char* source = view.cached ? "缓存" : "快照";
  ink.text(right - 152, infoY, 152, std::string(date) + " " + source, body, Align::Right);
}

void hostDetails(Ink& ink, int right, int height, const DashboardView& view) {
  const auto& s = view.snapshot;
  const auto index = *view.detail;
  const auto& host = s.hosts[index];
  const bool tall = height >= 600;
  const int width = right - margin;
  const time_t ts = s.timestamp;
  tm local{};
  char stamp[24] = "--/-- --:--";
  if (localtime_r(&ts, &local)) strftime(stamp, sizeof(stamp), "%m/%d %H:%M", &local);
  ink.text(margin, 73, width - 208, "主机详情  " + std::to_string(index + 1) + "/" + std::to_string(s.hostCount));
  ink.text(right - 208, 73, 208, std::string(view.cached ? "缓存 " : "快照 ") + stamp, body, Align::Right);

  const int titleY = tall ? 126 : 110;
  const bool issue = !host.online || host.alert;
  if (issue) ink.box(margin, titleY, width, 53);
  else ink.frame(margin, titleY, width, 53, 2);
  ink.text(margin + 12, titleY + 11, width - 101, host.name, body, Align::Left, !issue);
  ink.text(right - 78, titleY + 11, 66, !host.online ? "离线" : issue ? "告警" : "在线", body, Align::Right, !issue);

  const auto meter = [&](int row, const char* label, const std::optional<float>& value) {
    const int y = (tall ? 216 : 177) + row * (tall ? 116 : 68);
    const bool valid = host.online && value && *value >= 0 && *value <= 100;
    char number[16] = "--";
    if (valid) snprintf(number, sizeof(number), "%.1f%%", *value);
    ink.text(margin, y, width - 130, label);
    ink.text(right - 130, y, 130, number, body, Align::Right);
    if (valid) {
      const int h = tall ? 18 : 12;
      const int top = y + (tall ? 47 : 36);
      ink.frame(margin, top, width, h, 2);
      ink.box(margin + 2, top + 2, static_cast<int>(std::round((width - 4) * *value / 100)), h - 4);
    }
  };
  meter(0, "CPU", host.cpu);
  meter(1, "内存", host.memory);
  meter(2, "磁盘", host.disk);

  const int top = tall ? 566 : 388;
  const int mid = (right + margin) / 2;
  const int col = width / 2 - 8;
  ink.box(margin, top, width, 2);
  ink.box(mid, top + 14, 1, height - top - 28);
  const int labelY = top + (tall ? 27 : 10);
  const int valueY = labelY + (tall ? 54 : 34);
  ink.text(margin, labelY, col, "温度", body, Align::Center);
  ink.text(mid + 8, labelY, col, "Docker 容器", body, Align::Center);
  char temp[20] = "--";
  if (host.online && host.temperature && *host.temperature > -100 && *host.temperature < 300)
    snprintf(temp, sizeof(temp), "%.1f °C", *host.temperature);
  ink.text(margin, valueY, col, temp, body, Align::Center);
  const bool haveCounts = host.online && host.containersRunning >= 0 && host.containersTotal >= host.containersRunning;
  const auto containers = haveCounts ? std::to_string(host.containersRunning) + " / " +
                                      std::to_string(host.containersTotal) : "--";
  ink.text(mid + 8, valueY, col, containers, body, Align::Center);
}

}  // namespace

void drawing::drawBanner(Ink& ink, int right, int y, const DashboardView& view) {
  const auto& s = view.snapshot;
  const bool busy = view.state == SyncState::Loading;
  const bool error = view.state == SyncState::Error;
  const bool warning = error || !s.alert.empty() ||
      std::any_of(s.hosts.begin(), s.hosts.begin() + s.hostCount, [](const Host& h) { return h.alert; });
  std::string msg = s.alert;
  if (busy || error) msg = view.message;
  else if (msg.empty()) {
    if (s.hostCount == 0) msg = "暂无主机";
    else if (warning) msg = "主机异常";
    else if (s.total > s.hostCount) msg = "仅显示前 " + std::to_string(s.hostCount) + " 台";
    else msg = std::to_string(s.hostCount) + " 台主机全部在线";
  }
  // The gateway joins alerts with a spaced middle dot. Reserve two lines
  // without moving the host table when a new warning appears.
  const bool dark = warning && !busy;
  constexpr char separator[] = " · ";
  const auto split = msg.find(separator);
  if (dark && split != std::string::npos) {
    ink.box(margin, y, right - margin, 64);
    for (int line : {0, 1}) {
      const int lineY = y + 2 + line * 30;
      ink.warning(margin + 24, lineY + 15, false);
      const auto part = line ? msg.substr(split + sizeof(separator) - 1) : msg.substr(0, split);
      ink.text(margin + 46, lineY, right - margin - 56, part, body, Align::Left, false);
    }
    return;
  }
  y += 9;
  if (dark) {
    ink.box(margin, y, right - margin, 46);
    ink.warning(margin + 24, y + 22, false);
  } else {
    ink.frame(margin, y, right - margin, 46, 2);
    ink.dot(margin + 24, y + 23, 7);
    if (busy || !s.hostCount) ink.dot(margin + 24, y + 23, 4, false);
  }
  ink.text(margin + 46, y + 8, right - margin - 56, msg, body, Align::Left, !dark);
}

std::size_t dashboardRows(int height) {
  const bool tall = height >= 600;
  return std::clamp((height - (tall ? portraitTable : landscapeTable)) / 62, 1, 7);
}

void drawDashboard(DashboardCanvas& canvas, int width, int height, const DashboardView& view) {
  Ink ink(canvas);
  const int right = width - margin;
  const bool tall = height >= 600;
  const auto& s = view.snapshot;
  header(ink, right, view);
  if (view.sections.active == Section::Menu || isCollection(view.sections.active)) {
    drawSection(ink, width, height, view);
    return;
  }
  if (!s.timestamp) {
    const int y = height / 2 - 34;
    ink.text(margin, y, right - margin, "暂无快照", body, Align::Center);
    ink.text(margin, y + 50, right - margin, view.message, body, Align::Center);
    return;
  }
  if (view.sections.active != Section::Dashboard) {
    drawSection(ink, width, height, view);
    return;
  }
  if (view.detail && *view.detail < s.hostCount) {
    hostDetails(ink, right, height, view);
    return;
  }
  overview(ink, right, tall, view);
  const int top = tall ? portraitTable : landscapeTable;
  drawBanner(ink, right, top - 112, view);
  if (!s.hostCount) return;
  const auto capacity = dashboardRows(height);
  const auto pages = (s.hostCount + capacity - 1) / capacity;
  const auto page = std::min(view.page, pages - 1);
  const auto first = page * capacity;
  const auto last = std::min(s.hostCount, first + capacity);
  const int col = tall ? 105 : 150;
  const int cpu = right - col * 3 / 2, ram = right - col / 2;
  const int nameWidth = right - col * 2 - margin;
  std::string label = "主机  ";
  if (s.total > s.hostCount) label += std::to_string(s.hostCount) + "/";
  label += std::to_string(s.total);
  if (pages == 1) label += " 台";
  if (pages > 1) label += "   " + std::to_string(page + 1) + "/" + std::to_string(pages) + " 页";
  ink.text(margin, top - 39, nameWidth, label);
  ink.text(cpu - 45, top - 39, 90, "CPU", body, Align::Center);
  ink.text(ram - 45, top - 39, 90, "内存", body, Align::Center);
  ink.box(margin, top - 1, right - margin, 2);
  const int row = std::min(84, (height - top) / static_cast<int>(capacity));
  for (auto i = first; i < last; ++i) {
    const auto& host = s.hosts[i];
    const int y = top + (i - first) * row;
    const int mid = y + row / 2;
    if (i != first) {
      for (int x = margin; x + 4 <= right; x += 8) ink.box(x, y, 4, 1);
    }
    if (!host.online) {
      ink.dot(margin + 11, mid, 8);
      ink.dot(margin + 11, mid, 5, false);
    } else if (host.alert) ink.warning(margin + 11, mid, true);
    else ink.dot(margin + 11, mid, 6);
    ink.text(margin + 33, mid - 15, nameWidth - 35, host.name);
    if (host.online) {
      ink.metric(cpu, mid, host.cpu);
      ink.metric(ram, mid, host.memory);
    } else {
      ink.text(cpu - 45, mid - 15, 90, "离线", body, Align::Center);
    }
  }
}

void drawDashboardKeys(DashboardCanvas& canvas, int width, int height, const std::array<const char*, 4>& labels) {
  Ink ink(canvas);
  ink.box(margin, 0, width - margin * 2, 2);
  constexpr int centers[] = {78, 183, 298, 403};
  for (int i = 0; i < 4; ++i)
    if (labels[i] && *labels[i])
      ink.text(centers[i] * width / 480 - 48, (height - 30) / 2 + 1, 96, labels[i], body, Align::Center);
}
}  // namespace epaper_hub
