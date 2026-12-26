#pragma once

#include "HubDashboardData.h"
#include "HubSections.h"
#include "HubReviews.h"
#include "HubFrame.h"
#include <cstring>
#include <memory>

namespace epaper_hub {
struct Pack {
  static constexpr size_t header = 18, meta = 33, digest = 32;
  uint32_t offset = 0, total = 0, timestamp = 0;
  uint8_t count = 0;
  size_t pixels = 0;
  bool frame = false;
  uint8_t minutes = 0;
  bool wallpaper = false;

  static uint32_t be32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  }
  bool parse(Section kind, const uint8_t* p, size_t length) {
    if (!isCollection(kind) || length < header + digest) return false;
    frame = kind == Section::Photos && !std::memcmp(p, "X4F1", 4);
    if ((!frame && std::memcmp(p, "X4C1", 4)) ||
        p[4] != static_cast<int>(kind) - static_cast<int>(Section::Mijia) + 1) return false;
    count = p[5];
    offset = be32(p + 6);
    total = be32(p + 10);
    timestamp = be32(p + 14);
    pixels = kind == Section::Photos ? 20000 : 16000;
    return timestamp && count <= (kind == Section::Mijia ? 16 : 12) && offset <= total &&
           total <= INT32_MAX && count <= total - offset && (count || !total) &&
           length == (frame ? Frame::preview(count) : header + count * (meta + pixels)) + digest;
  }
  uint32_t nextBatch() const { return offset + count < total ? offset + count : 0; }
};

struct Cards {
  Pack pack;
  std::unique_ptr<uint8_t[]> bitmap;
  uint8_t index = 0, action = 0;
  bool answer = false, confirming = false, live = false;
  char ticket[33]{};
  const char* status = "按确认同步";

  Reviews reviews;
  std::string word;
  bool grading() const {
    return answer && !word.empty() && reviews.healthy && !reviews.grade(word) && reviews.count() < Reviews::limit;
  }
  void mark(bool known);
  bool upload(const Config& config, bool& stale);
  void disarm() {
    live = confirming = false;
    action = 0;
    ticket[0] = 0;
  }
  bool load(Section kind, bool fresh = false, const std::string& reviewScope = "");
  bool readPage(Section kind, uint8_t page);
  void sync(Section kind, const Config& config, uint32_t offset);
  void command(const Config& config);
  KeyHints keys(Section kind) const {
    if (kind == Section::Photos && pack.frame && pack.count)
      return {"功能", "全屏", pack.count > 1 ? "上一页" : "", pack.count > 1 ? "下一页" : ""};
    if (kind == Section::Words && grading()) return {"功能", "正面", "复习", "认识"};
    if (confirming) return {"取消", "确认", "", ""};
    const char* ok = !pack.count ? "同步" : kind == Section::Words ? "翻面" : action ? "开关" : "刷新";
    return {"功能", ok, pack.count > 1 ? "上一页" : "", pack.count > 1 ? "下一页" : ""};
  }
};
}  // namespace epaper_hub
