#include "HubCalendar.h"
#include "HubInk.h"

namespace epaper_hub::drawing {
namespace {
constexpr const char* weekdays[] = {"一", "二", "三", "四", "五", "六", "日"};

std::string two(int number) { return (number < 10 ? "0" : "") + std::to_string(number); }
std::string clockText(const tm& date) { return two(date.tm_hour) + ":" + two(date.tm_min); }
std::string weekText(const tm& date) { return std::string("星期") + weekdays[(date.tm_wday + 6) % 7]; }

void heading(Ink& ink, int right, const char* name, const DashboardView& view, const tm& date) {
  ink.text(margin, 73, 130, name);
  const auto stamp = view.sections.active == Section::Menu && view.state != SyncState::Ready
      ? std::string(view.message)
      : view.snapshot.timestamp
      ? std::string(view.cached ? "缓存 " : "快照 ") + std::to_string(date.tm_year + 1900) + "/" +
            two(date.tm_mon + 1) + "/" + two(date.tm_mday) + " " + clockText(date)
      : "暂无快照";
  ink.text(right - 307, 73, 307, stamp, body, Align::Right);
}

void menu(Ink& ink, int right, int height, const DashboardView& view, const tm& date) {
  const bool tall = height >= 600;
  const auto& s = view.snapshot;
  const int width = tall ? right - margin : (right - margin - 12) / 2;
  const int step = (height - 156) / (tall ? 6 : 3);
  const int rowHeight = step - 12;
  const char* labels[] = {"家庭看板", "月历", "每日晨报", "米家", "背单词", "电子相框"};
  const std::string captions[] = {
      s.timestamp ? "主机 " + std::to_string(s.total) + " 台   /   告警" : "主机与告警",
      s.timestamp ? weekText(date) + "   " + s.daily.lunar : "农历与日期",
      "天气   /   室内", "设备状态与开关", "词卡与复习", "离线照片"};
  int i = 0;
  for (const auto section : view.sections.config.order) {
    if (!view.sections.config.visible(section)) continue;
    const int entry = static_cast<int>(section);
    const int x = margin + (tall ? 0 : (i % 2) * (width + 12));
    const int top = 120 + (tall ? i : i / 2) * step;
    const int mid = top + rowHeight / 2;
    const bool selected = view.sections.choice == section;
    if (selected) ink.box(x, top, width, rowHeight);
    else ink.frame(x, top, width, rowHeight, 2);
    ink.text(x + 8, mid - 28, 78, two(i + 1), big, Align::Center, !selected);
    ink.box(x + 92, mid - 28, 2, 56, !selected);
    ink.text(x + 114, mid - 34, width - 128, labels[entry], body, Align::Left, !selected);
    ink.text(x + 114, mid + 4, width - 128, captions[entry], body, Align::Left, !selected);
    ++i;
  }
  ink.text(margin, height - 35, right - margin, "长按：下页设置 / 确认同步 / 返回首页", body, Align::Center);
}

void collection(Ink& ink, int width, int height, const DashboardView& view) {
  const auto kind = view.sections.active;
  const auto& c = *view.cards;
  const bool tall = height >= 600;
  const bool words = kind == Section::Words;
  const bool photo = kind == Section::Photos;
  const int x = tall ? (width - 400) / 2 : margin;
  const int h = photo ? 400 : 320;
  const int y = tall ? (height - h) / 2 : (height + 60 - h) / 2;
  const int side = tall ? margin : x + 420;
  const int space = width - side - margin;
  const int top = tall ? 82 : 110;
  ink.text(side, top, 138, photo ? "电子相框" : words ? "背单词" : "米家");
  if (c.pack.count) {
    const auto progress = std::to_string(c.pack.offset + c.index + 1) + " / " + std::to_string(c.pack.total);
    ink.text(side + 138, top, space - 138, progress, body, Align::Right);
    const auto date = gatewayDate(c.pack.timestamp);
    const auto stamp = two(date.tm_mon + 1) + "/" + two(date.tm_mday) + "  " + clockText(date);
    ink.text(side, top + 44, space, stamp, small, Align::Right);
    if (words && !c.word.empty()) {
      const auto count = c.reviews.count();
      const auto progressText = "待同步 " + std::to_string(count) + "/" + std::to_string(c.pack.count);
      ink.text(side, top + 40, space - 144, progressText);
      const int bar = (space - 2 * (c.pack.count - 1)) / c.pack.count;
      for (int i = 0; i < c.pack.count; ++i) {
        const int left = side + (bar + 2) * i;
        if (i < int(count)) ink.box(left, top + 82, bar, 9);
        else ink.frame(left, top + 82, bar, 9);
      }
    }
    ink.frame(x - 5, y - 5, 410, h + 10, 2);
    const int rows = words && !c.answer ? 150 : kind == Section::Mijia ? 275 : h;
    for (int row = 0; row < rows; ++row) {
      for (int col = 0; col < 400; ++col) {
        if (c.bitmap[row * 50 + col / 8] & (0x80 >> (col % 8))) ink.box(x + col, y + row, 1, 1);
      }
    }
    if (words && !c.answer) {
      ink.box(x + 14, y + 151, 372, 2);
      ink.text(x, y + 220, 400, "按确认查看释义", body, Align::Center);
    }
    if (kind == Section::Mijia)
      ink.text(x, y + 276, 400, c.action ? "可控制" : "只读", body, Align::Center);
  } else {
    const auto text = words && c.pack.timestamp ? "暂无待学单词" : "暂无内容";
    ink.text(x, y + h / 2 - 15, 400, text, body, Align::Center);
  }
  const int bottom = tall ? height - 128 : words ? 308 : photo ? 288 : 252;
  const char* hint = !c.pack.count ? "按确认同步" : c.pack.total > c.pack.count ?
                     "长按确认同步下一批" : "长按确认刷新";
  std::string frameHint;
  if (photo && c.pack.count && c.pack.frame) {
    frameHint = c.pack.minutes && c.pack.count > 1 ? std::to_string(c.pack.minutes) + " 分钟轮播" : "手动翻页";
    ink.text(side, top + 40, space - 144, frameHint);
  }
  if (words && c.pack.count) {
    if (c.word.empty()) hint = "长按确认更新词卡";
    else if (c.reviews.count()) hint = "长按确认同步进度";
    else if (c.grading()) hint = "选择复习或认识";
    const char grade = c.reviews.grade(c.word);
    if (grade || c.grading()) {
      const char* label = !grade ? "记住这个词了吗?" : grade == '1' ? "已选认识" : "已选复习";
      ink.text(side, bottom - 56, space, label, body, Align::Center);
    }
  }
  if (c.confirming) {
    ink.box(side, bottom - 10, space, 52);
    ink.text(side, bottom, space, c.action == 1 ? "确认关闭此设备?" : "确认开启此设备?", body, Align::Center, false);
    hint = "按返回取消";
  } else {
    const std::string suffix = photo && c.pack.wallpaper ? " / 壁纸已启用" : "";
    ink.text(side, bottom, space, c.status + suffix, body, Align::Center);
  }
  ink.text(side, bottom + 61, space, hint, body, Align::Center);
}

void calendar(Ink& ink, int right, int height, const DashboardView& view, const tm& date) {
  const bool tall = height >= 600;
  const auto& daily = view.snapshot.daily;
  const auto offset = view.sections.monthOffset;
  const auto month = calendarMonth(date, offset);
  const int x = tall ? margin : 287;
  const int width = right - x;
  const int gridTop = tall ? 267 : 121;
  const int row = tall ? 66 : 50;
  const int y = tall ? 124 : 138;
  const int end = ink.text(margin, y, 126, two(month.month), hero);
  ink.text(end + 5, y + 58, 32, "月");
  const int infoX = tall ? right - 268 : margin;
  const int infoY = tall ? y - 2 : y + 111;
  const int infoWidth = tall ? 268 : 246;
  const auto align = tall ? Align::Right : Align::Left;
  ink.text(infoX, infoY, infoWidth, std::to_string(month.year) + " 年", body, align);
  if (offset == 0) {
    ink.text(infoX, infoY + 37, infoWidth, two(date.tm_mday) + " 日   " + weekText(date), body, align);
    ink.text(infoX, infoY + 74, infoWidth, daily.lunar, body, align);
  } else {
    ink.text(infoX, infoY + 37, infoWidth, "共 " + std::to_string(month.days()) + " 天", body, align);
  }
  ink.box(x, gridTop - 7, width, 43);
  for (int col = 0; col < 7; ++col) {
    const int left = x + col * width / 7;
    ink.text(left, gridTop, width / 7, weekdays[col], body, Align::Center, false);
  }
  for (int day = 1; day <= month.days(); ++day) {
    const int cell = month.first + day - 1;
    const int left = x + (cell % 7) * width / 7;
    const int cy = gridTop + 43 + (cell / 7) * row + row / 2;
    const bool mark = offset == 0 && date.tm_mday == day;
    if (mark) ink.box(left + width / 14 - 24, cy - 22, 48, 44);
    ink.text(left, cy - 18, width / 7, std::to_string(day), monthDay, Align::Center, !mark);
  }
  const int foot = tall ? height - 56 : height - 85;
  const int footW = tall ? right - margin : 238;
  ink.box(margin, foot, footW, 2);
  if (offset == 0) {
    if (tall && !daily.zodiac.empty()) ink.text(margin, foot + 11, 180, daily.zodiac + "年");
    ink.text(margin + footW - 210, foot + 11, 210, "本年第 " + std::to_string(date.tm_yday + 1) + " 天",
             body, Align::Right);
  } else {
    ink.text(margin, foot + 11, footW, "按确认返回快照月", body, Align::Center);
  }
}

std::string metric(const std::optional<float>& reading, bool humidity = false) {
  if (!reading || !std::isfinite(*reading) || *reading > 100 || *reading < (humidity ? 0 : -99)) return "--";
  char number[24];
  snprintf(number, sizeof(number), humidity ? "%.0f%%" : "%.1f °C", *reading);
  return number;
}

void brief(Ink& ink, int right, int height, const DashboardView& view, const tm& date) {
  const auto& s = view.snapshot;
  const auto& d = s.daily;
  const bool tall = height >= 600;
  const int width = right - margin;
  const int mid = (right + margin) / 2;
  const int outdoorWidth = tall ? width : width / 2 - 16;
  const int top = tall ? 135 : 123;
  ink.box(margin, top - 12, width, 2);
  ink.text(margin, top, outdoorWidth, weekText(date) + "   " + d.lunar);
  const int tempY = top + (tall ? 57 : 38);
  if (s.showWeather && s.temperature && std::isfinite(*s.temperature) && std::abs(*s.temperature) < 100) {
    if (!s.weather.empty()) ink.weather(margin + 28, tempY + 28, s.weather);
    const int start = margin + (s.weather.empty() ? 0 : 70);
    char temp[16];
    snprintf(temp, sizeof(temp), "%.1f", *s.temperature);
    const int end = ink.text(start, tempY, 144, temp, big);
    ink.text(end + 3, tempY + 3, 45, "°C", unit);
    ink.text(margin, tempY + 66, outdoorWidth, s.city + "  " + s.weather);
    if (d.low && d.high)
      ink.text(margin, tempY + 104, outdoorWidth, "气温   " + metric(d.low) + "  至  " + metric(d.high));
  } else {
    ink.text(margin, tempY + 13, outdoorWidth, s.showWeather ? "天气暂无" : "天气已关闭");
  }

  const int innerX = tall ? margin : mid + 24;
  const int innerW = right - innerX;
  const int innerY = tall ? 357 : top;
  if (tall) ink.box(margin, innerY - 17, width, 2);
  else ink.box(mid, top, 1, 174);
  ink.text(innerX, innerY, 100, "室内");
  ink.text(innerX + 92, innerY, innerW - 92,
           d.indoorTime ? clockText(gatewayDate(d.indoorTime)) + " 上报" : "暂无近期上报", body, Align::Right);
  const int split = innerX + innerW / 2;
  const int labelY = innerY + (tall ? 57 : 53);
  ink.box(split, labelY, 1, 75);
  for (int i : {0, 1}) {
    const int col = innerX + i * (innerW / 2);
    ink.text(col, labelY, innerW / 2, i ? "湿度" : "温度", body, Align::Center);
    ink.text(col, labelY + 43, innerW / 2, i ? metric(d.humidity, true) : metric(d.indoor), body, Align::Center);
  }

  const int lanY = tall ? 542 : 322;
  ink.box(margin, lanY - 12, width, 2);
  const bool complete = d.online >= 0 && d.attention >= 0;
  const auto online = complete ? d.online : std::count_if(s.hosts.begin(), s.hosts.begin()+s.hostCount,
                                                           [](const Host& h) { return h.online; });
  const auto count = complete ? s.total : s.hostCount;
  ink.text(margin, lanY, width / 2, "主机  " + std::to_string(online) + "/" + std::to_string(count) + " 在线");
  if (complete) ink.text(mid, lanY, width / 2, std::to_string(d.attention) + " 台需关注", body, Align::Right);
  if (tall) {
    ink.frame(margin, lanY + 54, width, 12);
    if (count) ink.box(margin + 1, lanY + 55, (width - 2) * std::clamp<int>(online, 0, count) / count, 10);
  }
  drawBanner(ink, right, height - (tall ? 106 : 94), view);
}
}  // namespace

void drawSection(Ink& ink, int width, int height, const DashboardView& view) {
  const int right = width - margin;
  const auto date = gatewayDate(view.snapshot.timestamp);
  const auto active = view.sections.active;
  if (isCollection(active) && view.cards) return collection(ink, width, height, view);
  heading(ink, right, active == Section::Menu ? "功能中心" : active == Section::Calendar ? "月历" : "每日晨报",
          view, date);
  if (active == Section::Menu) menu(ink, right, height, view, date);
  else if (active == Section::Calendar) calendar(ink, right, height, view, date);
  else brief(ink, right, height, view, date);
}
}  // namespace epaper_hub::drawing
