#include "HubReviews.h"
#include <HalStorage.h>
#include <mbedtls/sha256.h>
#include <cstring>

namespace epaper_hub {
namespace {
std::string slotPath(const std::string& scope, unsigned slot) {
  if (scope.empty()) return std::string("/.crosspoint/epaper-hub-reviews-") + (slot ? "1.dat" : "0.dat");
  return "/.crosspoint/epaper-hub-reviews-" + scope + (slot ? "-1.dat" : "-0.dat");
}

bool digest(const std::string& data, uint8_t* out) {
  return mbedtls_sha256(reinterpret_cast<const uint8_t*>(data.data()), data.size(), out, 0) == 0;
}

bool readLog(const std::string& path, unsigned slot, Reviews& log) {
  HalFile file;
  if (!Storage.openFileForRead("HUB", path.c_str(), file)) return false;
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

bool Reviews::restore(const std::string& scopeTag) {
  *this = {};
  scope = scopeTag;
  bool found = false;
  for (unsigned i = 0; i < 2; ++i) {
    const auto p = slotPath(scope, i);
    if (!Storage.exists(p.c_str())) continue;
    found = true;
    Reviews candidate;
    candidate.scope = scope;
    if (readLog(p, i, candidate) && candidate.generation > generation) *this = candidate;
  }
  healthy = !found || generation != 0;
  return healthy;
}

bool Reviews::save(const std::string& next) {
  if (!healthy || generation == UINT32_MAX || !validEntries(next)) return false;
  if (!Storage.ensureDirectoryExists("/.crosspoint")) return false;
  const uint32_t serial = generation + 1;
  const unsigned slot = serial % 2;
  const auto target = slotPath(scope, slot);
  const std::string data = std::string(reinterpret_cast<const char*>(&serial), 4) + next;
  uint8_t sha[32];
  HalFile file;
  if (!digest(data, sha) || !Storage.openFileForWrite("HUB", target.c_str(), file) ||
      file.write(reinterpret_cast<const uint8_t*>(data.data()), data.size()) != data.size() ||
      file.write(sha, 32) != 32) return false;
  file.close();
  Reviews check;
  check.scope = scope;
  if (!readLog(target, slot, check) || check.generation != serial || check.entries != next) return false;
  *this = check;
  return true;
}

bool Reviews::reset() {
  for (unsigned i = 0; i < 2; ++i) {
    const auto p = slotPath(scope, i);
    if (Storage.exists(p.c_str())) Storage.remove(p.c_str());
  }
  entries.clear();
  generation = 0;
  healthy = true;
  return true;
}
}  // namespace epaper_hub
