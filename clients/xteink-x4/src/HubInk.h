#pragma once

#include "HubDashboardLayout.h"
#include "HubGlyphs.h"

#include <Utf8.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace epaper_hub::drawing {
using namespace hub_fonts;
inline constexpr int margin = 18;
enum class Align { Left, Center, Right };

class Ink {
 public:
  explicit Ink(DashboardCanvas& canvas) : out(canvas) {}

  void box(int x, int y, int w, int h, bool black = true) {
    for (int j = y; j < y + h; ++j)
      for (int i = x; i < x + w; ++i) out.pixel(i, j, black);
  }

  void frame(int x, int y, int w, int h, int stroke = 1) {
    box(x, y, w, stroke);
    box(x, y + h - stroke, w, stroke);
    box(x, y, stroke, h);
    box(x + w - stroke, y, stroke, h);
  }

  void dot(int x, int y, int r, bool black = true) {
    for (int j = -r; j <= r; ++j) {
      int half = static_cast<int>(std::sqrt(r * r - j * j));
      box(x - half, y + j, 2 * half + 1, 1, black);
    }
  }

  void warning(int x, int y, bool black) {
    for (int j = 0; j < 20; ++j) box(x - j / 2 - 1, y - 10 + j, (j / 2) * 2 + 3, 1, black);
    box(x - 1, y - 4, 3, 7, !black);
    box(x - 1, y + 5, 3, 3, !black);
  }

  int text(int x, int y, int width, const std::string& str, const Face& face = body,
           Align align = Align::Left, bool black = true) {
    auto* start = reinterpret_cast<const unsigned char*>(str.c_str());
    auto* p = start;
    int size = 0;
    while (*p && size <= width) size += glyph(face, p, 0, 0, black, false);
    const bool clipped = size > width;
    const int ellipsis = clipped ? lookup(body, 0x2026)->advance : 0;
    if (!clipped) {
      if (align == Align::Center) x += (width - size) / 2;
      if (align == Align::Right) x += width - size;
    }
    const int end = x + width - (clipped ? ellipsis : 0);
    p = start;
    while (*p) {
      auto* next = p;
      if (clipped && x + glyph(face, next, 0, 0, black, false) > end) break;
      const int advance = glyph(face, p, x, y, black, true);
      x += advance;
    }
    if (clipped && width >= ellipsis) {
      auto* dots = reinterpret_cast<const unsigned char*>("…");
      x += glyph(body, dots, x, y + (face.height - body.height) / 2, black, true);
    }
    return x;
  }

  void metric(int center, int mid, const std::optional<float>& value) {
    const bool valid = value && *value >= 0 && *value <= 100;
    char number[10] = "--";
    if (valid) snprintf(number, sizeof(number), "%.0f%%", *value);
    text(center - 45, mid - (valid ? 23 : 15), 90, number, body, Align::Center);
    if (!valid) return;
    frame(center - 39, mid + 10, 78, 8);
    box(center - 38, mid + 11, static_cast<int>(std::round(*value * 0.76f)), 6);
  }

  void weather(int x, int y, const std::string& description) {
    if (description.find("晴") != std::string::npos) {
      dot(x, y, 14);
      dot(x, y, 10, false);
      for (int i : {-1, 1}) {
        box(x - 1, y + 20 * i - 3, 3, 7);
        box(x + 20 * i - 3, y - 1, 7, 3);
        for (int j : {-1, 1})
          for (int d = 12; d <= 16; ++d) dot(x + i * d, y + j * d, 1);
      }
      return;
    }
    const bool rain = description.find("雨") != std::string::npos;
    const bool snow = description.find("雪") != std::string::npos;
    if (rain || snow) y -= 5;
    for (int inset : {0, 3}) {
      dot(x - 13, y + 2, 11 - inset, !inset);
      dot(x + 2, y - 3, 16 - inset, !inset);
      dot(x + 15, y + 3, 10 - inset, !inset);
      box(x - 13, y, 28, 14 - inset, !inset);
    }
    for (int i : {-12, 0, 12}) {
      if (rain) for (int j = 0; j < 7; ++j) box(x + i - j / 2, y + 17 + j, 3, 1);
      if (snow) dot(x + i, y + 20, 3);
    }
  }

 private:
  DashboardCanvas& out;

  static const Glyph* lookup(const Face& face, uint32_t cp) {
    const auto* end = face.glyphs + face.count;
    auto* entry = std::lower_bound(face.glyphs, end, cp, [](const Glyph& g, uint32_t c) { return g.code < c; });
    return entry != end && entry->code == cp ? entry : nullptr;
  }

  int glyph(const Face& face, const unsigned char*& p, int x, int y, bool black, bool draw) {
    const auto* first = p;
    const auto* entry = lookup(face, utf8NextCodepoint(&p));
    if (p <= first) ++p;
    if (!entry) {
      const std::string ch(reinterpret_cast<const char*>(first), p - first);
      return out.fallback(ch.c_str(), x, y, black, draw);
    }
    if (draw) {
      const auto* row = face.pixels + (entry - face.glyphs) * face.height * face.stride;
      for (int j = 0; j < face.height; ++j, row += face.stride)
        for (int i = 0; i < entry->advance; ++i)
          if (row[i / 8] & (0x80 >> (i % 8))) out.pixel(x + i, y + j, black);
    }
    return entry->advance;
  }
};

void drawBanner(Ink& ink, int right, int y, const DashboardView& view);
void drawSection(Ink& ink, int width, int height, const DashboardView& view);
}  // namespace epaper_hub::drawing
