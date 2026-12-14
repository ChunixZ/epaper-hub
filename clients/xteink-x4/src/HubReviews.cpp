#include "HubReviews.h"
#include <HalStorage.h>
#include <mbedtls/sha256.h>
#include <cstring>

namespace epaper_hub {
namespace {
constexpr const char* slots[] = {"/.crosspoint/epaper-hub-reviews-0.dat", "/.crosspoint/epaper-hub-reviews-1.dat"};

bool digest(const std::string& data, uint8_t* out) {
  return mbedtls_sha256(reinterpret_cast<const uint8_t*>(data.data()), data.size(), out, 0) == 0;
}

bool readLog(unsigned slot, Reviews& log) {
  HalFile file;
  if (!Storage.openFileForRead("HUB", slots[slot], file)) return false;
  const size_t length = file.size();
  if (length < 36 || length > 36 + Reviews::limit * Reviews::record) return false;
  std::string data(length - 32, 0);
  uint8_t expected[32], actual[32];
  if (file.read(data.data(), data.size()) != int(data.size()) || file.read(expected, 32) != 32 ||
      !digest(data, actual) || std::memcmp(actual, expected, 32)) return false;
  std::memcpy(&log.generation, data.data(), 4);
  log.entries = data.substr(4);
  return log.generation && (log.generation % 2 == slot) && log.valid();
}
}  // namespace

bool Reviews::restore() {
  *this = {};
  bool found = false;
  for (unsigned i = 0; i < 2; ++i) {
    if (!Storage.exists(slots[i])) continue;
    found = true;
    Reviews candidate;
    if (readLog(i, candidate) && candidate.generation > generation) *this = candidate;
  }
  healthy = !found || generation != 0;
  return healthy;
}

bool Reviews::save(const std::string& next) {
  if (!healthy || generation == UINT32_MAX) return false;
  const uint32_t serial = generation + 1;
  const unsigned slot = serial % 2;
  const std::string data = std::string(reinterpret_cast<const char*>(&serial), 4) + next;
  uint8_t sha[32];
  HalFile file;
  if (!digest(data, sha) || !Storage.openFileForWrite("HUB", slots[slot], file) ||
      file.write(reinterpret_cast<const uint8_t*>(data.data()), data.size()) != data.size() ||
      file.write(sha, 32) != 32) return false;
  file.close();
  Reviews check;
  if (!readLog(slot, check) || check.generation != serial || check.entries != next) return false;
  *this = check;
  return true;
}
}  // namespace epaper_hub
