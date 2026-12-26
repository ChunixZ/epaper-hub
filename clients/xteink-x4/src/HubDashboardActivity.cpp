#include "HubDashboardActivity.h"
#include "HubOtaBuild.h"
#include "HubSystem.h"
#include "activities/browser/OpdsBookBrowserActivity.h"
#include "SdCardFontSystem.h"
#include "activities/settings/TextSettingsActivity.h"
#include "activities/settings/FontDownloadActivity.h"
#include "activities/settings/OtaUpdateActivity.h"
#include "activities/settings/SettingsActivity.h"

#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <WiFi.h>
#include <algorithm>
#include <utility>

#include "RecentBooksStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
using epaper_hub::FetchResult;
using epaper_hub::SyncState;

const char* fetchStatus(FetchResult result) {
  switch (result) {
    case FetchResult::Success: return "已刷新";
    case FetchResult::Uncached: return "已刷新 / 缓存写入失败";
    case FetchResult::ConnectionError: return "网关未连接";
    case FetchResult::Unauthorized: return "请检查设备令牌";
    case FetchResult::InvalidData: return "数据过大或格式错误";
    case FetchResult::StorageError: return "请检查存储卡";
  }
  return "刷新失败";
}

}  // namespace

void HubDashboardActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock(*this);
    config = epaper_hub::loadConfig();
    detached = epaper_hub::gatewayDetached();
    epaper_hub::syncCacheScope(config);
    lockRow = photoChoice = -1;
    systemRow = -1;
    confirmChange = false;
    snapshot = {};
    cacheSlot = epaper_hub::loadCache(snapshot);
    cached = cacheSlot >= 0;
    detail.reset();
    sections = {};
    sections.configure(snapshot.menu);
    const auto& books = RECENT_BOOKS.getBooks();
    const auto book = std::find_if(books.begin(), books.end(), [](const auto& value) {
      return !RecentBooksStore::isMissing(value);
    });
    recentBookPath = book == books.end() ? "" : book->path;
    slideshow = {};
    cards = {};
    page = 0;
    state = config.gatewayUrl.empty() ? SyncState::Error : SyncState::Ready;
    status = detached ? "已断开网关" : config.gatewayUrl.empty() ? "请检查 epaper-hub.json" : "按确认刷新";
  }
  requestUpdate();
}

void HubDashboardActivity::onExit() {
  releaseWifi();
  Activity::onExit();
}

void HubDashboardActivity::releaseWifi() {
  listening = false;
  push.stop();
  if (!ownsWifi) return;
  WiFi.disconnect(false);
  WiFi.mode(WIFI_OFF);
  ownsWifi = false;
}

void HubDashboardActivity::beginRefresh() {
  if (config.gatewayUrl.empty()) {
    RenderLock lock(*this);
    status = detached ? "已断开网关" : "请检查 epaper-hub.json";
    cards.status = status;
    requestUpdate();
    return;
  }
  if (WiFi.status() == WL_CONNECTED) {
    fetchPending = true;
    return;
  }
  ownsWifi = WiFi.getMode() == WIFI_MODE_NULL;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) {
                             releaseWifi();
                             RenderLock lock(*this);
                             state = SyncState::Error;
                             status = "已取消 Wi-Fi";
                             cards.disarm();
                             cards.status = status;
                             requestUpdate();
                           } else {
                             fetchPending = true;
                           }
                         });
}

void HubDashboardActivity::refresh(bool pushed) {
  fetchPending = false;
  if (!pushed) {
    push.stop();
    RenderLock lock(*this);
    state = SyncState::Loading;
    status = "正在刷新...";
  }
  if (!pushed) requestUpdateAndWait();
  FetchResult result;
  {
    // The SD card and display share the SPI bus.
    RenderLock lock(*this);
    epaper_hub::Snapshot fresh;
    result = pushed ? epaper_hub::applyPush(push.data(), fresh, cacheSlot)
                    : epaper_hub::fetchSnapshot(config, fresh, cacheSlot);
    const bool received = result == FetchResult::Success || result == FetchResult::Uncached;
    cached = !received && snapshot.timestamp != 0;
    if (received) {
      snapshot = std::move(fresh);
      sections.configure(snapshot.menu);
      if (!pushed || page * pageSize() >= snapshot.hostCount) page = 0;
    }
    state = result == FetchResult::Success ? SyncState::Fresh : SyncState::Error;
    status = fetchStatus(result);
    LOG_INF("HUB", "refresh result=%s cached=%d ts=%u hosts=%u", status, cached,
            static_cast<unsigned>(snapshot.timestamp), static_cast<unsigned>(snapshot.hostCount));
  }
  if (pushed) {
    requestUpdateAndWait();
    push.acknowledge(config, result);
  } else {
    requestUpdate();
  }
  listening = snapshot.push && state == SyncState::Fresh;
  if (!listening) releaseWifi();
}

void HubDashboardActivity::fetchCards() {
  fetchPending = false;
  {
    RenderLock lock(*this);
    cards.status = "正在同步...";
  }
  requestUpdateAndWait();
  {
    RenderLock lock(*this);
    cards.sync(sections.active, config, batchOffset);
  }
  // Turn Wi-Fi off after offline collections (Words/Photos) finish syncing to save battery.
  if (sections.active != epaper_hub::Section::Mijia || (!listening && !cards.live)) releaseWifi();
  requestUpdate();
}

void HubDashboardActivity::frameInput(bool back, bool confirm, bool prev, bool next) {
  const uint32_t now = millis();
  const bool autoMode = cards.pack.minutes && cards.pack.count > 1;
  const bool check = slideshow.playing && now - slideshow.lastPowerCheck >= 30000u;
  if (!back && !confirm && !prev && !next && !check && !slideshow.due(now, cards.pack.minutes)) return;
  RenderLock lock(*this);
  if (back || (confirm && !autoMode)) {
    slideshow = {};
  } else if (confirm) {
    slideshow.start(now, !slideshow.playing);
    slideshow.power(now, gpio.isUsbConnected(), powerManager.getBatteryPercentage());
  } else {
    if (check) slideshow.power(now, gpio.isUsbConnected(), powerManager.getBatteryPercentage());
    if (prev || next || slideshow.due(now, cards.pack.minutes)) {
      const auto n = cards.pack.count;
      if (!cards.readPage(epaper_hub::Section::Photos, (cards.index + (prev ? n - 1 : 1)) % n)) slideshow = {};
      slideshow.last = now;
    } else if (slideshow.playing) {
      return;
    }
  }
  requestUpdate();
}

void HubDashboardActivity::cardInput(bool back, bool confirm) {
  using Button = MappedInputManager::Button;
  using epaper_hub::Section;
  const auto kind = sections.active;
  const bool held = mappedInput.wasLongPressed(Button::Confirm, 600);
  const bool prev = mappedInput.wasReleased(Button::NavPrevious);
  const bool next = mappedInput.wasReleased(Button::NavNext);
  if (slideshow.full) {
    frameInput(back, confirm, prev, next);
    return;
  }
  if (!back && !confirm && !held && !prev && !next) return;
  bool sync = false;
  {
    RenderLock lock(*this);
    if (cards.confirming) {
      if (back) cards.confirming = false;
      else if (confirm) {
        if (WiFi.status() == WL_CONNECTED) cards.command(config);
        else {
          cards.disarm();
          cards.status = "请联网刷新";
        }
        if (!listening) releaseWifi();
      }
    } else if (back) {
      sections.menu();
      cards = {};
      if (!listening) releaseWifi();
    } else if (held || confirm) {
      if (confirm && kind == Section::Photos && cards.pack.frame && cards.pack.count) {
        releaseWifi();
        const uint32_t now = millis();
        slideshow.start(now, cards.pack.minutes && cards.pack.count > 1);
        slideshow.power(now, gpio.isUsbConnected(), powerManager.getBatteryPercentage());
      } else if (confirm && kind == Section::Words && cards.pack.count) cards.answer = !cards.answer;
      else if (confirm && cards.action) cards.confirming = true;
      else {
        const bool legacy = (kind == Section::Words && cards.word.empty()) ||
                            (kind == Section::Photos && !cards.pack.frame);
        batchOffset = legacy ? 0 : held ? cards.pack.nextBatch() : cards.pack.offset;
        cards.disarm();
        sync = true;
      }
    } else if (kind == Section::Words && cards.grading()) {
      if (prev != next) cards.mark(next);
    } else if (cards.pack.count > 1) {
      const int n = cards.pack.count;
      cards.readPage(kind, (cards.index + n + (prev ? -1 : 1)) % n);
    }
  }
  if (sync) beginRefresh();
  requestUpdate();
}

void HubDashboardActivity::lockInput(bool back, bool prev, bool next, bool confirm) {
  using namespace epaper_hub;
  if (confirm && lockRow == lockRows - 1) {
    startActivityForResult(std::make_unique<SettingsActivity>(renderer, mappedInput, SettingsSection::Display),
                           [](const ActivityResult&) {});
    return;
  }
  RenderLock lock(*this);
  systemMessage = "";
  if (back) {
    if (photoChoice >= 0) photoChoice = -1;
    else lockRow = -1;
  } else if (prev || next) {
    auto& cursor = photoChoice >= 0 ? photoChoice : lockRow;
    const int n = photoChoice >= 0 ? photoTotal : lockRows;
    cursor = (cursor + (prev ? n - 1 : 1)) % n;
  } else if (lockRow == int(LockMode::Photo) && photoChoice < 0) {
    photoTotal = photoCount();
    if (!photoTotal) systemMessage = "请先在电子相框同步照片";
    else photoChoice = 0;
  } else {
    const auto mode = static_cast<LockMode>(lockRow);
    if (saveLock(mode, photoChoice < 0 ? 0 : photoChoice)) {
      currentLock = mode;
      systemMessage = "已保存 / 下次普通休眠生效";
    } else systemMessage = "保存失败 / 请检查存储卡";
    photoChoice = -1;
  }
  requestUpdate();
}

void HubDashboardActivity::systemInput() {
  using namespace epaper_hub;
  using Button = MappedInputManager::Button;
  const bool back = mappedInput.wasReleased(Button::Back);
  const bool prev = mappedInput.wasReleased(Button::NavPrevious);
  const bool next = mappedInput.wasReleased(Button::NavNext);
  const bool confirm = mappedInput.wasReleased(Button::Confirm);
  if (!back && !prev && !next && !confirm) return;
  if (lockRow >= 0) return lockInput(back, prev, next, confirm);
  const bool needsGateway = systemRow == Fonts || systemRow == WirelessBooks || systemRow == Update;
  if (confirm && systemRow < Identity && (!needsGateway || !config.gatewayUrl.empty())) {
    auto done = [](const ActivityResult&) {};
    if (systemRow == Fonts) {
      startActivityForResult(std::make_unique<FontDownloadActivity>(
          renderer, mappedInput, config.gatewayUrl + "/api/v1/x4/fonts/"), done);
    } else if (systemRow == WirelessBooks) {
      OpdsServer server;
      server.name = "ePaper Hub";
      server.url = config.gatewayUrl + "/api/v1/x4/opds";
      size_t headerIdx = 0;
      if (!config.deviceToken.empty()) server.customHeaders[headerIdx++] = {"X-Device-Token", config.deviceToken};
      if (!config.deviceId.empty()) server.customHeaders[headerIdx++] = {"X-Device-Id", config.deviceId};
      startActivityForResult(std::make_unique<OpdsBookBrowserActivity>(renderer, mappedInput, std::move(server)), done);
    } else if (systemRow == Reading) {
      startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                                    TextSettingsActivity::Tab::Family), done);
    } else if (systemRow == Update) {
      startActivityForResult(std::make_unique<OtaUpdateActivity>(renderer, mappedInput), done);
    } else {
      RenderLock lock(*this);
      currentLock = lockMode();
      lockRow = int(currentLock);
      systemMessage = "";
      requestUpdate();
    }
    return;
  }
  RenderLock lock(*this);
  systemMessage = "";
  if (back || prev || next) {
    if (back && !confirmChange) systemRow = -1;
    if (!back) systemRow = (systemRow + (prev ? -1 : 1) + epaper_hub::systemRows) % epaper_hub::systemRows;
    confirmChange = false;
    if (systemRow == WirelessBooks) systemMessage = "连接网关 / 选书下载到存储卡";
  } else if (config.gatewayUrl.empty() && !(systemRow == Gateway && detached)) {
    systemMessage = detached ? "请先重新连接网关" : "请检查 epaper-hub.json";
  } else if (systemRow == Identity && !config.deviceId.empty()) {
    systemMessage = "已使用独立设备 ID";
  } else if (!confirmChange) {
    confirmChange = true;
    if (systemRow == Identity) {
      epaper_hub::Reviews pending;
      pending.restore(epaper_hub::configScope(config));
      systemMessage = pending.count() ? "有未同步词卡,确认将隔离旧记录" : "再次确认使用新 ID 和默认看板";
    } else {
      systemMessage = detached ? "再次确认重新连接" : "再次确认断开并保留本地数据";
    }
  } else {
    confirmChange = false;
    const bool ok = systemRow == Identity ? epaper_hub::assignDeviceId() : epaper_hub::changeGatewayLink(detached);
    config = epaper_hub::loadConfig();
    detached = epaper_hub::gatewayDetached();
    if (!epaper_hub::syncCacheScope(config)) {
      snapshot = {};
      cacheSlot = -1;
      cached = false;
      cards = {};
    }
    state = config.gatewayUrl.empty() ? SyncState::Error : SyncState::Ready;
    status = detached ? "已断开网关" : config.gatewayUrl.empty() ? "请检查 epaper-hub.json" : "按确认刷新";
    systemMessage = !ok ? "操作失败 / 请检查存储卡" : detached ? "已断开网关" : "返回菜单长按确认同步";
  }
  requestUpdate();
}

void HubDashboardActivity::loop() {
  using Button = MappedInputManager::Button;
  if (systemRow >= 0) return systemInput();
  if (detail) {
    const bool back = mappedInput.wasReleased(Button::Back) || mappedInput.wasReleased(Button::Confirm);
    const bool previous = mappedInput.wasReleased(Button::NavPrevious);
    if (back || previous || mappedInput.wasReleased(Button::NavNext)) {
      RenderLock lock(*this);
      if (back) {
        page = *detail / pageSize();
        detail.reset();
      } else {
        *detail = (*detail + (previous ? snapshot.hostCount - 1 : 1)) % snapshot.hostCount;
      }
      requestUpdate();
    }
    return;
  }
  if (listening && WiFi.status() != WL_CONNECTED) releaseWifi();
  using epaper_hub::Section;
  if (!fetchPending && sections.active == Section::Menu) {
    if (mappedInput.wasLongPressed(Button::NavNext, 600)) {
      releaseWifi();
      RenderLock lock(*this);
      systemRow = 0;
      systemMessage = "下载后请在阅读设置选择字体";
      requestUpdate();
      return;
    }
    if (mappedInput.wasLongPressed(Button::Back, 600)) {
      onGoHome();
      return;
    }
    if (!config.gatewayUrl.empty() && mappedInput.wasLongPressed(Button::Confirm, 600)) {
      beginRefresh();
      return;
    }
  }
  const bool back = mappedInput.wasReleased(Button::Back);
  const bool confirm = mappedInput.wasReleased(Button::Confirm);
  const auto menuKey = mappedInput.isNavDirectionSwapped() ? Button::Right : Button::Left;
  if (fetchPending) {
    if (epaper_hub::isCollection(sections.active)) fetchCards();
    else refresh();
    return;
  }
  if (epaper_hub::isCollection(sections.active)) {
    cardInput(back, confirm);
    return;
  }
  if (sections.active != Section::Dashboard) {
    const bool previous = mappedInput.wasReleased(Button::NavPrevious);
    const bool next = mappedInput.wasReleased(Button::NavNext);
    if (back && sections.active == Section::Menu) {
      std::string book;
      {
        RenderLock lock(*this);
        if (!recentBookPath.empty() && !RecentBooksStore::isMissing(RecentBook{recentBookPath, {}, {}, {}}))
          book = recentBookPath;
      }
      onSelectBook(book);  // CrossPoint opens the SD book browser with no path.
    } else if (confirm && (sections.active == Section::Brief ||
                           (sections.active == Section::Calendar && !snapshot.timestamp))) {
      beginRefresh();
    } else if (confirm && sections.active == Section::Menu && epaper_hub::isCollection(sections.choice)) {
      push.stop();
      bool sync;
      {
        RenderLock lock(*this);
        sections.open();
        cards = {};
        sync = !cards.load(sections.active, false, epaper_hub::configScope(config)) ||
               !cards.pack.count || sections.active == Section::Mijia;
        batchOffset = 0;
      }
      if (sync) beginRefresh();
      else if (sections.active != Section::Mijia) releaseWifi();
      requestUpdate();
    } else if (back || confirm || previous || next) {
      bool sync = false;
      {
        RenderLock lock(*this);
        if (back) {
          sections.menu();
        } else if (confirm) {
          const bool entering = sections.active == Section::Menu;
          sections.open();
          sync = entering && (!snapshot.timestamp ||
                              (sections.active == Section::Dashboard && snapshot.refreshOnOpen));
        } else if (snapshot.timestamp || sections.active == Section::Menu) {
          sections.move(previous ? -1 : 1);
        }
      }
      if (sync) beginRefresh();
      requestUpdate();
    } else if (listening && push.poll(config)) {
      refresh(true);
    }
    return;
  }
  if (back || mappedInput.wasReleased(menuKey)) {
    RenderLock lock(*this);
    sections.menu();
    requestUpdate();
  } else if (snapshot.hostCount && (mappedInput.wasLongPressed(Button::Confirm, 600) ||
             (snapshot.hostCount <= pageSize() && mappedInput.wasReleased(Button::NavNext)))) {
    RenderLock lock(*this);
    detail = std::min(page * pageSize(), snapshot.hostCount - 1);
    requestUpdate();
  } else if (confirm) {
    beginRefresh();
  } else if (listening && push.poll(config)) {
    refresh(true);
  } else if (snapshot.hostCount > pageSize()) {
    const bool up = mappedInput.wasReleased(Button::NavPrevious);
    if (up || mappedInput.wasReleased(Button::NavNext)) {
      const size_t pages = (snapshot.hostCount + pageSize() - 1) / pageSize();
      RenderLock lock(*this);
      page = (page + (up ? pages - 1 : 1)) % pages;
      requestUpdate();
    }
  }
}

namespace {
class ScreenCanvas final : public epaper_hub::DashboardCanvas {
 public:
  ScreenCanvas(GfxRenderer& r, const Rect& area) : renderer(r), left(area.x), top(area.y) {}
  void pixel(int x, int y, bool black) override { renderer.drawPixel(left + x, top + y, black); }
  int fallback(const char* glyph, int x, int y, bool black, bool draw) override {
    if (draw) renderer.drawText(UI_10_FONT_ID, left + x, top + y, glyph, black);
    return std::max(1, renderer.getTextAdvanceX(UI_10_FONT_ID, glyph, EpdFontFamily::REGULAR));
  }

 private:
  GfxRenderer& renderer;
  int left, top;
};
}  // namespace

size_t HubDashboardActivity::pageSize() const {
  return epaper_hub::dashboardRows(UITheme::getInstance().getScreenSafeArea(renderer, true, false).height);
}

void HubDashboardActivity::render(RenderLock&&) {
  if (slideshow.full) {
    if (epaper_hub::drawFrame(renderer, cards.index)) {
      if (!slideshow.playing && cards.pack.minutes && cards.pack.count > 1) {
        ScreenCanvas overlay(renderer, Rect{0, 0, renderer.getScreenWidth(), renderer.getScreenHeight()});
        for (int y = 12; y < 58; ++y)
          for (int x = 12; x < 58; ++x)
            overlay.pixel(x, y, x > 13 && x < 56 && y > 13 && y < 56 &&
                !(y >= 23 && y < 47 && ((x >= 25 && x < 32) || (x >= 38 && x < 45))));
      }
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      return;
    }
    slideshow = {};
    cards.status = "请检查存储卡";
  }
  auto& theme = UITheme::getInstance();
  const auto area = theme.getScreenSafeArea(renderer, true, false);
  renderer.clearScreen();
  ScreenCanvas content(renderer, area);
  if (photoChoice >= 0) {
    if (epaper_hub::drawFrame(renderer, photoChoice)) {
      epaper_hub::drawing::Ink ink(content);
      ink.box(0, area.height - 48, area.width, 48, false);
      ink.text(8, area.height - 42, area.width - 16,
               std::to_string(photoChoice + 1) + " / " + std::to_string(photoTotal) + "   确认设为锁屏");
    } else {
      photoChoice = -1;
      systemMessage = "请检查存储卡";
      renderer.clearScreen();
    }
  }
  if (photoChoice < 0 && lockRow >= 0)
    epaper_hub::drawLockMenu(content, area.width, area.height, lockRow, currentLock, systemMessage);
  else if (photoChoice < 0 && systemRow >= 0)
    epaper_hub::drawSystem(content, area.width, area.height, systemRow, config, detached, HUB_FW_VERSION, systemMessage);
  else if (photoChoice < 0) epaper_hub::drawDashboard(content, area.width, area.height,
                            {snapshot, page, HUB_FW_VERSION, static_cast<int>(powerManager.getBatteryPercentage()),
                             state, status, cached, detail, sections, &cards});

  // Front buttons stay on the short physical edge in every orientation.
  const bool paged = snapshot.hostCount > pageSize();
  auto hints = epaper_hub::keyHints(sections.active, detail.has_value(), snapshot.hostCount, paged,
                                   !config.gatewayUrl.empty(), snapshot.timestamp != 0);
  if (epaper_hub::isCollection(sections.active)) hints = cards.keys(sections.active);
  else if (sections.active == epaper_hub::Section::Menu && !recentBookPath.empty()) hints[0] = "续读";
  else if (sections.active == epaper_hub::Section::Brief) {
    if (!sections.config.visible(epaper_hub::Section::Calendar)) hints[2] = "";
    if (!sections.config.visible(epaper_hub::Section::Dashboard)) hints[3] = "";
  }
  if (systemRow >= 0) hints = {"返回", "确认", "上项", "下项"};
  const auto keys = mappedInput.mapLabels(hints[0], hints[1], hints[2], hints[3]);
  const auto orientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const auto bounds = theme.getContentArea(renderer);
  const int strip = theme.getMetrics().buttonHintsHeight;
  if (strip > 0) {
    ScreenCanvas footer(renderer, Rect{bounds.x, bounds.y + bounds.height - strip, bounds.width, strip});
    epaper_hub::drawDashboardKeys(footer, bounds.width, strip, {keys.btn1, keys.btn2, keys.btn3, keys.btn4});
  }
  renderer.setOrientation(orientation);
  renderer.displayBuffer(cleanInitialRefresh ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanInitialRefresh = false;
}
