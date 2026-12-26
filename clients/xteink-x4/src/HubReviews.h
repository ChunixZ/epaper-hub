#pragma once

#include <cstdint>
#include <string>

namespace epaper_hub {
// Only the active lesson can be graded offline. Records have a 32-byte
// server ticket and one ASCII grade, with no vocabulary text or credentials.
struct Reviews {
  static constexpr size_t record = 33, limit = 12;
  std::string scope;
  std::string entries;
  uint32_t generation = 0;
  bool healthy = true;

  size_t count() const { return entries.size() / record; }
  char grade(const std::string& ticket) const {
    for (size_t pos = 0; pos < entries.size(); pos += record)
      if (entries.compare(pos, 32, ticket) == 0) return entries[pos + 32];
    return 0;
  }
  static bool validEntries(const std::string& data) {
    if (data.size() % record || data.size() / record > limit) return false;
    for (size_t pos = 0; pos < data.size(); pos += record) {
      if (data.substr(pos, 32).find_first_not_of("0123456789abcdef") != std::string::npos) return false;
      if (data[pos + 32] != '0' && data[pos + 32] != '1') return false;
    }
    return true;
  }
  bool valid() const { return validEntries(entries); }
  std::string payload() const {
    std::string json = "{\"answers\":[";
    for (size_t pos = 0; pos < entries.size(); pos += record) {
      if (pos) json += ',';
      json += "{\"ticket\":\"" + entries.substr(pos, 32) + "\",\"known\":";
      json += entries[pos + 32] == '1' ? "true}" : "false}";
    }
    return json + "]}";
  }

  bool restore(const std::string& scopeTag = "");
  bool save(const std::string& next);
  bool reset();
};
}  // namespace epaper_hub
