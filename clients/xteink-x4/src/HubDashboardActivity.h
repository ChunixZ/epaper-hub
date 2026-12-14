#pragma once

#include "HubDashboardLayout.h"
#include "HubPush.h"
#include "activities/Activity.h"

class HubDashboardActivity final : public Activity {
 public:
  HubDashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool cleanInitialRefresh = false)
      : Activity("HubDashboard", renderer, mappedInput), cleanInitialRefresh(cleanInitialRefresh) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void prepareForSleep() override { slideshow = {}; releaseWifi(); }
  bool preventAutoSleep() override { return slideshow.full && slideshow.playing; }
  void render(RenderLock&&) override;

 private:
  void beginRefresh();
  void systemInput();
  void lockInput(bool back, bool prev, bool next, bool confirm);
  epaper_hub::LockMode currentLock = epaper_hub::LockMode::Shared;
  int lockRow = -1, photoChoice = -1, photoTotal = 0;
  int systemRow = -1;
  bool confirmChange = false;
  bool detached = false;
  const char* systemMessage = "";
  void refresh(bool pushed = false);
  epaper_hub::HubPush push;
  bool listening = false;
  void releaseWifi();

  epaper_hub::Config config;
  epaper_hub::Snapshot snapshot;
  int cacheSlot = -1;
  size_t page = 0;
  std::optional<size_t> detail;
  epaper_hub::Sections sections;
  std::string recentBookPath;
  epaper_hub::Cards cards;
  uint32_t batchOffset = 0;
  void cardInput(bool back, bool confirm);
  void fetchCards();
  epaper_hub::Slideshow slideshow;
  void frameInput(bool back, bool confirm, bool prev, bool next);
  size_t pageSize() const;
  bool cleanInitialRefresh;
  bool cached = false;
  bool ownsWifi = false;
  bool fetchPending = false;
  epaper_hub::SyncState state = epaper_hub::SyncState::Ready;
  const char* status = "";
};
