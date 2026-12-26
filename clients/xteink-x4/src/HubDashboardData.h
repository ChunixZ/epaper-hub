#pragma once

#include "HubSections.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace epaper_hub {

struct Config {
  std::string gatewayUrl;
  std::string deviceToken;
  bool beta = false;
  std::string deviceId;
};

struct Host {
  std::string name;
  bool online = false;
  bool alert = false;
  std::optional<float> cpu;
  std::optional<float> memory;
  std::optional<float> disk{}, temperature{};
  int containersRunning = -1, containersTotal = -1;
};

struct Daily {
  std::string lunar, zodiac;
  std::optional<float> low, high, indoor, humidity;
  uint32_t indoorTime = 0;
  int online = -1, attention = -1;
};

struct Snapshot {
  Daily daily;
  uint32_t timestamp = 0;
  std::string city;
  std::string weather;
  std::optional<float> temperature;
  std::string alert;
  std::array<Host, 24> hosts;
  std::size_t hostCount = 0;
  std::size_t total = 0;
  bool showWeather = true;
  bool refreshOnOpen = false;
  bool push = false;
  MenuConfig menu;
  std::vector<uint8_t> note;  // 416 x 56, MSB-first, 1 is ink.
};

enum class FetchResult { Success, Uncached, ConnectionError, Unauthorized, InvalidData, StorageError };

Config loadConfig();
std::string configScope(const Config& config);
bool syncCacheScope(const Config& config);
bool gatewayDetached();
bool changeGatewayLink(bool reconnect);
bool assignDeviceId();
int loadCache(Snapshot& snapshot);
FetchResult applyPush(const std::string& data, Snapshot& snapshot, int& cacheSlot);
FetchResult fetchSnapshot(const Config& config, Snapshot& snapshot, int& cacheSlot);

}  // namespace epaper_hub
