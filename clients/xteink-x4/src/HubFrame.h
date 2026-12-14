#pragma once

#include <cstddef>
#include <cstdint>

class GfxRenderer;

namespace epaper_hub {
struct Frame {
  static constexpr size_t image = 48000;
  static constexpr size_t prefix = 20 + image + 32;
  static constexpr size_t stride = 20000 + 2 * image;
  static constexpr size_t maximum = prefix + 12 * stride + 32;
  static constexpr auto path = "/.crosspoint/epaper-hub-photos.pack";
  static constexpr bool interval(unsigned value) {
    return value == 0 || value == 1 || value == 5 || value == 15 || value == 30 || value == 60;
  }
  static constexpr size_t preview(unsigned index) { return prefix + index * stride; }
  static constexpr size_t start(unsigned index, bool wide) {
    return preview(index) + 20000 + (wide ? image : 0);
  }
  // A block holds 10 portrait rows or 6 landscape rows. Never allocate a
  // second framebuffer while the reader and Wi-Fi are using the heap.
  template <typename Read, typename Pixel>
  static bool draw(int width, int height, Read read, Pixel pixel) {
    if (!((width == 480 && height == 800) || (width == 800 && height == 480))) return false;
    uint8_t bytes[600];
    int x = 0, y = 0;
    for (size_t off = 0; off < image; off += sizeof(bytes)) {
      if (!read(bytes, sizeof(bytes))) return false;
      for (auto byte : bytes) {
        for (int b = 0; b < 8; ++b)
          if (byte & (0x80 >> b)) pixel(x + b, y);
        x += 8;
        if (x == width) {
          x = 0;
          ++y;
        }
      }
    }
    return true;
  }
};

struct Slideshow {
  bool full = false, playing = false;
  uint32_t last = 0, lastPowerCheck = 0, batteryStart = 0;
  static constexpr uint32_t batteryLimit = 90 * 60000u;
  void start(uint32_t now, bool autoplay) {
    full = true;
    playing = autoplay;
    last = lastPowerCheck = batteryStart = now;
  }
  void power(uint32_t now, bool usb, unsigned battery) {
    lastPowerCheck = now;
    if (usb) batteryStart = now;
    else if (battery <= 15 || battery > 100 || now - batteryStart >= batteryLimit) playing = false;
  }
  bool due(uint32_t now, unsigned minutes) const {
    return full && playing && minutes && now - last >= minutes * 60000u;
  }
};

enum class LockMode : uint8_t { Shared, Photo, Cover, Blank, Native, Invalid };
inline constexpr int lockRows = int(LockMode::Invalid) + 1;
LockMode lockMode();
int photoCount();
bool saveLock(LockMode mode, unsigned index);
bool drawPinned(GfxRenderer& renderer);
bool drawFrame(GfxRenderer& renderer, unsigned page);
bool drawWallpaper(GfxRenderer& renderer);
}  // namespace epaper_hub
