#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace epaper_hub {
enum class Section { Dashboard, Calendar, Brief, Mijia, Words, Photos, Menu };

inline bool isCollection(Section section) {
  return section >= Section::Mijia && section <= Section::Photos;
}

inline constexpr std::array menuOrder{Section::Brief, Section::Dashboard, Section::Calendar,
                                      Section::Mijia, Section::Words, Section::Photos};

inline Section menuSection(std::string_view name) {
  constexpr std::array<std::string_view, 6> names{"dashboard", "calendar", "brief", "mijia", "words", "photos"};
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i] == name) return static_cast<Section>(i);
  }
  return Section::Menu;
}

struct MenuConfig {
  std::array<Section, 6> order = menuOrder;
  uint8_t hidden = 0;
  Section selected = menuOrder.front();

  static uint8_t mask(Section item) { return 1u << static_cast<unsigned>(item); }
  bool visible(Section item) const { return item < Section::Menu && !(hidden & mask(item)); }
  bool operator==(const MenuConfig& other) const {
    return order == other.order && hidden == other.hidden && selected == other.selected;
  }
};

struct Sections {
  Section active = Section::Menu;
  Section choice = menuOrder.front();
  int monthOffset = 0;
  MenuConfig config;

  void configure(const MenuConfig& next) {
    if (config == next) return;
    config = next;
    choice = config.selected;
  }

  void menu() {
    if (config.visible(active)) choice = active;
    active = Section::Menu;
  }
  void move(int delta) {
    if (active == Section::Menu) {
      std::array<Section, menuOrder.size()> visible{};
      int count = 0;
      int cursor = 0;
      for (const auto section : config.order) {
        if (!config.visible(section)) continue;
        if (section == choice) cursor = count;
        visible[count++] = section;
      }
      if (count) choice = visible[(cursor + delta % count + count) % count];
    } else if (active == Section::Calendar) {
      if (monthOffset + delta >= -120 && monthOffset + delta <= 120) monthOffset += delta;
    } else if (active == Section::Brief) {
      const auto target = delta < 0 ? Section::Calendar : Section::Dashboard;
      if (config.visible(target)) active = target;
      monthOffset = 0;
    }
  }
  void open() {
    if (active == Section::Menu) active = choice;
    monthOffset = 0;
  }
};

using KeyHints = std::array<const char*, 4>;
inline KeyHints keyHints(Section active, bool detail, size_t count, bool paged, bool canRefresh,
                         bool hasSnapshot) {
  if (detail) return {"返回", "列表", count > 1 ? "上一台" : "", count > 1 ? "下一台" : ""};
  const char* refresh = canRefresh ? "刷新" : "";
  if (active == Section::Menu) return {"书库", "进入", "上移", "下移"};
  if (!hasSnapshot) return {"功能", refresh, "", ""};
  switch (active) {
    case Section::Calendar: return {"功能", "快照月", "上月", "下月"};
    case Section::Brief: return {"功能", refresh, "日历", "看板"};
    default: return {"功能", refresh, "功能", paged ? "下页" : count ? "详情" : ""};
  }
}
}  // namespace epaper_hub
