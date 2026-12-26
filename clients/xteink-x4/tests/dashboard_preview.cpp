// Compile against the same drawing code and UTF-8 decoder as the firmware.
#include "HubDashboardLayout.h"
#include "HubCalendar.h"
#include "HubSystem.h"
#include "HubOtaBuild.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

using namespace epaper_hub;

struct Bitmap final : DashboardCanvas {
  int w, h;
  std::vector<unsigned char> pixels;

  Bitmap(int width, int height) : w(width), h(height), pixels(w * h, 255) {}
  void pixel(int x, int y, bool black) override {
    assert(x >= 0 && y >= 0 && x < w && y < h);
    pixels[y * w + x] = black ? 0 : 255;
  }
  int fallback(const char* glyph, int, int, bool, bool) override {
    std::fprintf(stderr, "Missing built-in glyph: %s\n", glyph);
    std::abort();
  }
  void save(const char* file, const Bitmap* keys = nullptr) {
    auto* f = std::fopen(file, "wb");
    assert(f);
    std::fprintf(f, "P5\n%d %d\n255\n", w + (keys && w > h ? keys->h : 0), h + (keys && w < h ? keys->h : 0));
    for (int y = 0; y < h; ++y) {
      if (keys && w > h)
        for (int x = 0; x < keys->h; ++x) std::fputc(keys->pixels[(keys->h - 1 - x) * h + y], f);
      std::fwrite(pixels.data() + y * w, 1, w, f);
    }
    if (keys && w < h) std::fwrite(keys->pixels.data(), 1, keys->pixels.size(), f);
    assert(!std::ferror(f));
    std::fclose(f);
  }
};

void preview(const char* filename, const DashboardView& view, bool landscape = false) {
  Bitmap content(landscape ? 760 : 480, landscape ? 480 : 760), keys(480, 40);
  drawDashboard(content, content.w, content.h, view);
  const bool pages = view.snapshot.hostCount > dashboardRows(content.h);
  auto hints = keyHints(view.sections.active, view.detail.has_value(), view.snapshot.hostCount, pages, true, view.snapshot.timestamp != 0);
  if (isCollection(view.sections.active)) hints = view.cards->keys(view.sections.active);
  if (view.sections.active == Section::Menu && view.snapshot.timestamp) hints[0] = "续读";
  drawDashboardKeys(keys, 480, 40, hints);
  if (filename) content.save(filename, &keys);
}

int main() {
  // Run under UTC0 (matching ESP32 default) to verify dashboard times use gatewayDate() UTC+8.
  setenv("TZ", "UTC0", 1);
  tzset();
  assert(dashboardRows(760) == 7 && dashboardRows(480) == 4);
  auto leapDay = gatewayDate(1709164800);  // 2024-02-29
  assert(calendarMonth(leapDay, 0).days() == 29);
  assert(calendarMonth(leapDay, 0).first == 3);
  assert(calendarMonth(leapDay, -2).year == 2023 && calendarMonth(leapDay, -2).month == 12);
  assert(calendarMonth(leapDay, 1).first == 4);
  for (int delta = -120; delta <= 120; ++delta) {
    auto expected = leapDay;
    expected.tm_mday = 1;
    expected.tm_mon += delta;
    mktime(&expected);
    auto actual = calendarMonth(leapDay, delta);
    assert(actual.year == expected.tm_year + 1900 && actual.month == expected.tm_mon + 1);
    assert(actual.first == (expected.tm_wday + 6) % 7);
  }
  for (bool wide : {false, true}) {
    Bitmap keys(480, 40);
    drawDashboardKeys(keys, 480, 40, {"返回", "确认", "上项", "下项"});
    Config config{"http://192.0.2.10:8080", "", false, "x4-123456789abc"};
    for (int row = 0; row < lockRows; ++row) {
      Bitmap screen(wide ? 760 : 480, wide ? 480 : 760);
      drawLockMenu(screen, screen.w, screen.h, row, LockMode::Shared, "");
      if (row == 1) screen.save(wide ? "lock-wide.pgm" : "lock.pgm", &keys);
    }
    for (int row = 0; row < systemRows; ++row) {
      Bitmap screen(wide ? 760 : 480, wide ? 480 : 760);
      drawSystem(screen, screen.w, screen.h, row, config, row == Gateway, HUB_FW_VERSION,
                 row == WirelessBooks ? "连接网关 / 选书下载到存储卡" : row == Identity ? "再次确认使用新 ID 和默认看板" : "下载后请在阅读设置选择字体");
      if (row == WirelessBooks) screen.save(wide ? "system-wide.pgm" : "system.pgm", &keys);
    }
  }
  Snapshot s{};
  DashboardView view{s, 0, HUB_FW_VERSION, 100, SyncState::Error, "请检查 epaper-hub.json", false};
  assert(view.sections.active == Section::Menu && view.sections.choice == Section::Brief);
  preview("menu-empty.pgm", view);
  preview("menu-empty-wide.pgm", view, true);
  view.sections.open();
  assert(view.sections.active == Section::Brief);
  preview("empty.pgm", view);
  view.sections.active = Section::Dashboard;
  s.timestamp = 1797052545;
  s.temperature = 12.1f;
  s.city = "上海";
  s.weather = "多云";
  s.alert = "Home-NAS  磁盘使用率 96%";
  s.hostCount = s.total = 7;
  s.hosts[0] = {"Home-NAS", true, true, 23, 68};
  s.hosts[1] = {"Mac-mini", true, false, 7, 45};
  s.hosts[2] = {"Raspberry-Pi", true, false, 12, 56};
  s.hosts[3] = {"Media-Server", true, false, 38, 71};
  s.hosts[4] = {"客厅主机", true, false, 0, 29};
  s.hosts[5] = {"Home-Assistant", true, false, 15, 32};
  s.hosts[6] = {"Router", true, false, 5, 17};
  view.state = SyncState::Fresh;
  view.message = "已刷新";
  preview("dashboard.pgm", view);
  s.daily = {"农历冬月初四", "丙午马", 6.5f, 14.2f, 22.4f, 51, s.timestamp - 180, 7, 1};
  auto& nav = view.sections;
  nav = {};
  assert(menuOrder.front() == Section::Brief);
  assert(nav.choice == Section::Brief);
  nav.move(-1);
  assert(nav.choice == Section::Photos);
  nav.move(1);
  assert(nav.choice == Section::Brief);
  preview("menu.pgm", view);
  preview("menu-wide.pgm", view, true);
  MenuConfig custom;
  std::swap(custom.order.front(), custom.order.back());
  custom.hidden = MenuConfig::mask(Section::Brief) | MenuConfig::mask(Section::Dashboard);
  custom.selected = Section::Photos;
  nav.configure(custom);
  assert(nav.choice == Section::Photos);
  preview("menu-custom.pgm", view);
  preview("menu-custom-wide.pgm", view, true);
  nav.move(1);
  assert(nav.choice == Section::Calendar);
  nav.move(-1);
  assert(nav.choice == Section::Photos);
  nav.open();
  assert(nav.active == Section::Photos);
  nav.menu();
  custom.hidden = MenuConfig::mask(Section::Menu) - 1 - MenuConfig::mask(Section::Photos);
  nav.configure(custom);
  nav.move(1);
  nav.move(-1);
  assert(nav.choice == Section::Photos && !nav.config.visible(Section::Brief));
  preview(nullptr, view);
  preview(nullptr, view, true);
  nav = {};
  nav.move(1);
  assert(nav.choice == Section::Dashboard);
  nav.open();
  assert(nav.active == Section::Dashboard);
  nav.menu();
  assert(nav.choice == Section::Dashboard);
  nav.move(1);
  nav.open();
  assert(nav.active == Section::Calendar);
  preview("calendar.pgm", view);
  preview("calendar-wide.pgm", view, true);
  // Months that use the sixth calendar row must still fit above the key strip.
  for (int offset : {-120, -34, -1, 2, 5, 120}) {
    nav.monthOffset = offset;
    preview(nullptr, view);
    preview(nullptr, view, true);
  }
  nav.monthOffset = 0;
  nav.move(1);
  preview("next.pgm", view);
  assert(nav.monthOffset == 1);
  nav.open();
  assert(nav.monthOffset == 0);
  nav.menu();
  nav.move(-2);
  nav.open();
  assert(nav.active == Section::Brief);
  preview("brief.pgm", view);
  preview("brief-wide.pgm", view, true);
  s.daily = {};
  view.cached = true;
  preview("brief-cache.pgm", view);
  s.showWeather = false;
  preview(nullptr, view, true);
  s.showWeather = true;
  nav.move(-1);
  assert(nav.active == Section::Calendar);
  preview(nullptr, view, true);
  nav.menu();
  assert(nav.active == Section::Menu && nav.choice == Section::Calendar);
  nav.move(-1);
  nav.open();
  assert(nav.active == Section::Dashboard);
  view.cached = false;
  // Fixed record sizes and big-endian metadata match the gateway.
  uint8_t header[Pack::header] = {'X','4','C','1',2,12,0,0,0,12,0,0,1,0,0,0,0,1};
  Pack info;
  assert(info.parse(Section::Words, header, 50 + 12*16033));
  assert(info.offset == 12 && info.total == 256 && info.nextBatch() == 24);
  assert(!info.parse(Section::Mijia, header, 50 + 12*16033));
  assert(!info.parse(Section::Words, header, 50 + 12*16033 - 1));
  header[5] = 13;
  assert(!info.parse(Section::Words, header, 50 + 13*16033));
  header[5] = 0;
  assert(!info.parse(Section::Words, header, 50));
  header[9] = header[12] = 0;
  assert(info.parse(Section::Words, header, 50) && info.nextBatch() == 0);
  header[2] = 'F';
  header[4] = 3;
  header[5] = header[13] = 12;
  assert(info.parse(Section::Photos, header, 1440084) && info.frame);
  assert(!info.parse(Section::Photos, header, 1440083));
  assert(!info.parse(Section::Words, header, 1440084));
  assert(Frame::start(11, true) + 48000 + 32 == Frame::maximum);
  assert(!Frame::interval(2) && Frame::interval(60));
  Slideshow show;
  uint32_t start = UINT32_MAX - 9000;
  show.start(start, true);
  assert(!show.due(start + 59999, 1) && show.due(start + 60000, 1));
  show.power(start + 60000, false, 15);
  assert(!show.playing && !show.due(start + 60000, 1));
  show.start(0, true);
  show.power(Slideshow::batteryLimit, true, 5);
  assert(show.playing);
  show.power(2 * Slideshow::batteryLimit, false, 85);
  assert(!show.playing);
  for (int width : {480, 800}) {
    const auto height = 384000 / width;
    Bitmap photo(width, height);
    int reads = 0, dots = 0;
    assert(Frame::draw(width, height, [&](uint8_t* dst, size_t n) {
      std::memset(dst, 0, n);
      dst[0] = 128;
      dst[n-1] = 1;
      ++reads;
      return true;
    }, [&](int x, int y) { photo.pixel(x,y,true); ++dots; }));
    assert(reads == 80 && dots == 160 && !photo.pixels.front() && !photo.pixels.back());
    assert(!Frame::draw(width, height, [](uint8_t*, size_t) { return false; }, [](int,int) { assert(false); }));
  }
  for (auto kind : {Section::Mijia, Section::Words, Section::Photos}) {
    Cards c;
    nav.active = kind;
    view.cards = &c;
    preview(nullptr, view);
    preview(nullptr, view, true);
    const bool photo = kind == Section::Photos;
    c.pack = {0, kind == Section::Words ? 1300u : 11u, s.timestamp, 11, photo ? 20000u : 16000u};
    c.bitmap.reset(new uint8_t[c.pack.pixels]());
    const std::string name = photo ? "photos" : kind == Section::Words ? "words" : "mijia";
    if (const auto* dir = std::getenv("X4_SAMPLE_DIR")) {
      auto* f = std::fopen((std::string(dir) + "/" + name + ".bin").c_str(), "rb");
      assert(f && std::fread(c.bitmap.get(), 1, c.pack.pixels, f) == c.pack.pixels);
      std::fclose(f);
    }
    c.status = "已同步";
    c.action = kind == Section::Mijia ? 2 : 0;
    preview((name+".pgm").c_str(), view);
    preview((name+"-wide.pgm").c_str(), view, true);
    if (kind == Section::Words) {
      c.pack.count = 12;
      c.index = 1;
      c.status = "已保存";
      c.word = std::string(32, 'a');
      c.reviews.entries = std::string(32, 'b') + "1";
      assert(c.reviews.valid() && c.reviews.count() == 1);
      assert(!c.grading());
      preview("study-front.pgm", view);
      c.answer = true;
      assert(c.grading() && !std::strcmp(c.keys(kind)[2], "复习") && !std::strcmp(c.keys(kind)[3], "认识"));
      preview("study.pgm", view);
      preview("study-wide.pgm", view, true);
      c.reviews.entries += c.word + "0";
      assert(!c.grading() && c.reviews.grade(c.word) == '0');
      c.status = "上传失败,已保留";
      preview("study-retry.pgm", view);
      preview(nullptr, view, true);
    }
    if (photo) {
      c.pack.frame = true;
      c.pack.minutes = 15;
      c.pack.wallpaper = true;
      assert(!std::strcmp(c.keys(kind)[1], "全屏"));
      preview("frame.pgm", view);
      preview("frame-wide.pgm", view, true);
      c.pack.minutes = 0;
      c.pack.wallpaper = false;
      preview(nullptr, view, true);
    }
    c.confirming = kind == Section::Mijia;
    c.answer = true;
    preview((name+"-detail.pgm").c_str(), view);
    preview((name+"-detail-wide.pgm").c_str(), view, true);
    c.disarm();
    assert(!c.action && !c.live && !c.confirming);
    for (const auto msg : {"已发送,请稍后刷新", "米家未登录", "已失效,请刷新", "正在同步..."}) {
      c.status = msg;
      preview(nullptr, view, true);
    }
    view.cards = nullptr;
  }
  nav.active = Section::Dashboard;
  if (auto* path = std::getenv("X4_NOTE_BITMAP")) {
    auto* file = std::fopen(path, "rb");
    assert(file);
    s.note.resize(416 * 56 / 8);
    assert(std::fread(s.note.data(), 1, s.note.size(), file) == s.note.size());
    std::fclose(file);
    preview("note.pgm", view);
    preview("note-wide.pgm", view, true);
    s.note.clear();
  }
  s.hosts[0].disk = 96;
  s.hosts[0].temperature = 48.3f;
  s.hosts[0].containersRunning = 4;
  s.hosts[0].containersTotal = 5;
  view.detail = 0;
  preview("detail.pgm", view);
  preview("detail-wide.pgm", view, true);
  view.detail.reset();
  s.showWeather = false;
  preview("summary.pgm", view);
  preview(nullptr, view, true);
  s.showWeather = true;
  s.alert = "Home-NAS 容器 4/5 · Mac-mini CPU 100.0%";
  s.hosts[1].alert = true;
  s.hosts[1].cpu = 100;
  preview("alerts.pgm", view);
  preview("wide.pgm", view, true);
  s.hosts[1].cpu = 7;
  s.hosts[1].alert = false;
  s.hosts[0].alert = false;
  s.weather = "晴";
  s.alert.clear();
  preview("normal.pgm", view);
  s.weather = "小雨";
  s.temperature = -18.6f;
  s.hosts[7] = {"Office-Backup-Server-Long-Name", true, true, 100, {}};
  s.hosts[8] = {"书房", false, true, {}, {}};
  s.hosts[9] = {"客厅", true, false, {}, 0};
  s.hostCount = s.total = 10;
  view.page = 1;
  view.state = SyncState::Error;
  view.message = "网关未连接";
  view.cached = true;
  view.detail = 8;
  preview("offline.pgm", view);
  view.detail = 9;
  preview(nullptr, view, true);
  view.detail.reset();
  preview("cached.pgm", view);
  preview("landscape.pgm", view, true);
  s.alert = std::string(100, 'W');
  s.weather = "大雪";
  s.temperature = -99.9f;
  s.city = "上海上海上海上海上海上海上海";
  view.state = SyncState::Ready;
  for (int count : {0, 1, 4, 5, 7, 8, 14, 24}) {
    s.hostCount = count;
    s.total = count == 24 ? 127 : count;
    for (bool landscape : {true, false}) {
      const auto rows = dashboardRows(landscape ? 480 : 760);
      for (view.page = 0; view.page <= s.hostCount / rows + 1; ++view.page)
        preview(nullptr, view, landscape);
    }
  }
  s.temperature.reset();
  view.state = SyncState::Loading;
  view.message = "正在刷新...";
  preview(nullptr, view);
}
