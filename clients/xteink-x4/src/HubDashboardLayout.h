#pragma once

#include "HubDashboardData.h"
#include "HubCards.h"

namespace epaper_hub {
enum class SyncState { Ready, Loading, Fresh, Error };

struct DashboardView {
  const Snapshot& snapshot;
  std::size_t page;
  const char* version;
  int battery;
  SyncState state;
  const char* message;
  bool cached;
  std::optional<std::size_t> detail{};
  Sections sections{};
  const Cards* cards = nullptr;
};

// Direct drawing on the device. The host preview supplies a checked pixel sink.
struct DashboardCanvas {
  virtual void pixel(int x, int y, bool black) = 0;
  virtual int fallback(const char* glyph, int x, int y, bool black, bool draw) = 0;
};

std::size_t dashboardRows(int height);
void drawDashboard(DashboardCanvas& canvas, int width, int height, const DashboardView& view);
void drawDashboardKeys(DashboardCanvas& canvas, int width, int height, const std::array<const char*, 4>& labels);
}  // namespace epaper_hub
