#include "HubDashboardData.h"

#include <Arduino.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <ArduinoJson.h>
#include <Logging.h>
#include <HalStorage.h>
#include <HalPowerManager.h>

#include "HubOtaBuild.h"
#include <SecureHttpClient.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace epaper_hub {
namespace {
constexpr const char* CONFIG_PATH = "/epaper-hub.json";
constexpr const char* CACHE_PATHS[] = {"/.crosspoint/epaper-hub-0.json", "/.crosspoint/epaper-hub-1.json"};
constexpr const char* TEMP_PATH = "/.crosspoint/epaper-hub.part";
constexpr const char* SNAPSHOT_PATH = "/api/v1/kiosk/snapshot?view=x4";
constexpr size_t MAX_SNAPSHOT_BYTES = 24 * 1024;

bool isVisibleAscii(const std::string& value) {
  return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 0x21 && c <= 0x7e; });
}

std::optional<float> number(JsonVariantConst value) {
  if (!value.is<float>()) return std::nullopt;
  const auto result = value.as<float>();
  return std::isfinite(result) ? std::optional<float>(result) : std::nullopt;
}

MenuConfig readMenu(JsonVariantConst menu) {
  MenuConfig candidate;
  const auto order = menu["order"].as<JsonArrayConst>();
  const auto hidden = menu["hidden"].as<JsonArrayConst>();
  if (order.size() != candidate.order.size() || hidden.isNull() || hidden.size() >= order.size()) return {};
  uint8_t seen = 0;
  size_t i = 0;
  for (const auto value : order) {
    const auto section = menuSection(value | "");
    if (section == Section::Menu || (seen & MenuConfig::mask(section))) return {};
    seen |= MenuConfig::mask(section);
    candidate.order[i++] = section;
  }
  for (const auto value : hidden) {
    const auto section = menuSection(value | "");
    if (!candidate.visible(section)) return {};
    candidate.hidden |= MenuConfig::mask(section);
  }
  candidate.selected = menuSection(menu["selected"] | "");
  return candidate.visible(candidate.selected) ? candidate : MenuConfig{};
}

bool readSnapshot(const char* path, Snapshot& snapshot) {
  HalFile file;
  if (!Storage.openFileForRead("HUB", path, file) || file.size() > MAX_SNAPSHOT_BYTES) return false;

  JsonDocument filter;
  filter["host_total"] = true;
  filter["hosts"][0]["alert"] = true;
  filter["ts"] = true;
  for (const char* field : {"lunar", "zodiac", "temp_min", "temp_max", "indoor_ts", "indoor_c", "indoor_hum",
                            "online", "attention"})
    filter["daily"][field] = true;
  filter["dashboard"]["push"] = true;
  filter["dashboard"]["menu"] = true;
  filter["dashboard"]["note_1bpp"] = true;
  filter["dashboard"]["weather"] = true;
  filter["dashboard"]["refresh_on_open"] = true;
  for (const char* field : {"disk_pct", "temp_c", "docker_ok", "docker_total"})
    filter["hosts"][0][field] = true;
  filter["alert_banner"] = true;
  filter["weather"]["ok"] = true;
  filter["weather"]["city"] = true;
  filter["weather"]["weather_text"] = true;
  filter["weather"]["temp_c"] = true;
  filter["hosts"][0]["name"] = true;
  filter["hosts"][0]["online"] = true;
  filter["hosts"][0]["show_on_epd"] = true;
  filter["hosts"][0]["cpu_pct"] = true;
  filter["hosts"][0]["mem_pct"] = true;
  JsonDocument json;
  if (deserializeJson(json, file, DeserializationOption::Filter(filter))) return false;
  const auto timestamp = json["ts"].as<uint32_t>();
  if (timestamp == 0 || !json["weather"].is<JsonObjectConst>() || !json["hosts"].is<JsonArrayConst>()) return false;

  Snapshot parsed;
  parsed.timestamp = timestamp;
  const auto daily = json["daily"].as<JsonObjectConst>();
  parsed.daily = {daily["lunar"] | "", daily["zodiac"] | "", number(daily["temp_min"]), number(daily["temp_max"]),
                  number(daily["indoor_c"]), number(daily["indoor_hum"]), daily["indoor_ts"].as<uint32_t>(),
                  daily["online"] | -1, daily["attention"] | -1};
  parsed.push = json["dashboard"]["push"] | false;
  parsed.menu = readMenu(json["dashboard"]["menu"]);
  if (const char* note = json["dashboard"]["note_1bpp"].as<const char*>()) {
    parsed.note.resize(416 * 56 / 8);
    size_t length = 0;
    if (mbedtls_base64_decode(parsed.note.data(), parsed.note.size(), &length,
                              reinterpret_cast<const unsigned char*>(note), strlen(note)) != 0 ||
        length != parsed.note.size()) return false;
  }
  parsed.showWeather = json["dashboard"]["weather"] | true;
  parsed.refreshOnOpen = json["dashboard"]["refresh_on_open"] | false;
  parsed.alert = json["alert_banner"] | "";
  const auto weather = json["weather"].as<JsonObjectConst>();
  if (weather["ok"] | false) {
    parsed.city = weather["city"] | "";
    parsed.weather = weather["weather_text"] | "";
    parsed.temperature = number(weather["temp_c"]);
  }
  for (const auto host : json["hosts"].as<JsonArrayConst>()) {

    const char* name = host["name"] | "";
    if (!*name || !host["online"].is<bool>() || !(host["show_on_epd"] | true)) continue;
    ++parsed.total;
    const bool online = host["online"].as<bool>();
    const bool alert = !online || (host["alert"] | false);
    // Stable partition, including old SD snapshots and pre-r4 gateway responses.
    size_t pos = parsed.hostCount;
    if (alert) {
      pos = 0;
      while (pos < parsed.hostCount && parsed.hosts[pos].alert) ++pos;
    }
    if (pos >= parsed.hosts.size()) continue;
    if (parsed.hostCount < parsed.hosts.size()) ++parsed.hostCount;
    for (size_t i = parsed.hostCount - 1; i > pos; --i) parsed.hosts[i] = std::move(parsed.hosts[i - 1]);
    parsed.hosts[pos] = {name, online, alert, number(host["cpu_pct"]), number(host["mem_pct"]),
                         number(host["disk_pct"]), number(host["temp_c"]),
                         host["docker_ok"] | -1, host["docker_total"] | -1};
  }
  parsed.total = std::max(parsed.total, json["host_total"].as<size_t>());
  snapshot = std::move(parsed);
  return true;
}
}  // namespace

static constexpr const char* DETACHED = "/epaper-hub.disconnected";

bool gatewayDetached() {
  return !Storage.exists(CONFIG_PATH) && Storage.exists(DETACHED);
}

bool changeGatewayLink(bool reconnect) {
  const auto from = reconnect ? DETACHED : CONFIG_PATH;
  const auto to = reconnect ? CONFIG_PATH : DETACHED;
  return !Storage.exists(to) && Storage.rename(from, to);
}

static bool saveDeviceId(std::string& assigned) {
  HalFile file;
  if (!Storage.openFileForRead("HUB", CONFIG_PATH, file) || file.size() > 1024) return false;
  JsonDocument json;
  if (deserializeJson(json, file) || !json.is<JsonObject>() || *(json["device_id"] | "")) return false;
  file.close();
  char id[20];
  snprintf(id, sizeof(id), "x4-%08x%08x", static_cast<unsigned>(esp_random()), static_cast<unsigned>(esp_random()));
  json["device_id"] = id;
  json.remove("auto_device_id");
  constexpr auto temp = "/epaper-hub.json.part";
  if (json.overflowed() || measureJson(json) > 1024 || !Storage.openFileForWrite("HUB", temp, file)) return false;
  const auto written = serializeJson(json, file);
  file.close();
  if (written != measureJson(json) || !Storage.openFileForRead("HUB", temp, file)) return false;
  JsonDocument check;
  const bool ok = !deserializeJson(check, file) && check == json;
  file.close();
  if (!ok || !Storage.replaceFile(temp, CONFIG_PATH)) return false;
  assigned = id;
  return true;
}

bool assignDeviceId() {
  std::string assigned;
  return saveDeviceId(assigned);
}

Config loadConfig() {
  HalFile file;
  if (!Storage.openFileForRead("HUB", CONFIG_PATH, file) || file.size() > 1024) return {};
  JsonDocument json;
  if (deserializeJson(json, file)) return {};
  Config config{json["gateway_url"] | "", json["device_token"] | ""};
  config.deviceId = json["device_id"] | "";
  if (config.deviceId.size() > 32 ||
      config.deviceId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
          std::string::npos) return {};
  config.beta = json["ota_channel"] == "beta";
  while (!config.gatewayUrl.empty() && config.gatewayUrl.back() == '/') config.gatewayUrl.pop_back();
  const auto& url = config.gatewayUrl;
  // The gateway's LAN HTTP origin is used directly. Credentials never follow redirects.
  if (url.rfind("http://", 0) != 0 || url.size() <= 7 || url.size() > 160 || !isVisibleAscii(url) ||
      url.find_first_of("/\\@?#", 7) != std::string::npos || config.deviceToken.size() > 160 ||
      !isVisibleAscii(config.deviceToken)) {
    return {};
  }
  if (config.deviceId.empty() && json["auto_device_id"] == true) {
    file.close();
    if (!saveDeviceId(config.deviceId)) return {};
  }
  return config;
}

int loadCache(Snapshot& snapshot) {
  int slot = -1;
  for (int i = 0; i < 2; ++i) {
    Snapshot candidate;
    if (readSnapshot(CACHE_PATHS[i], candidate) && candidate.timestamp >= snapshot.timestamp) {
      snapshot = std::move(candidate);
      slot = i;
    }
  }
  return slot;
}

static FetchResult commitSnapshot(Snapshot& snapshot, int& cacheSlot) {
  if (!readSnapshot(TEMP_PATH, snapshot)) {
    Storage.remove(TEMP_PATH);
    return FetchResult::InvalidData;
  }
  const int nextSlot = cacheSlot == 0 ? 1 : 0;
  if (!Storage.replaceFile(TEMP_PATH, CACHE_PATHS[nextSlot])) {
    Storage.remove(TEMP_PATH);
    return FetchResult::Uncached;
  }
  cacheSlot = nextSlot;
  return FetchResult::Success;
}

FetchResult applyPush(const std::string& data, Snapshot& snapshot, int& cacheSlot) {
  if (data.empty() || data.size() > MAX_SNAPSHOT_BYTES) return FetchResult::InvalidData;
  HalFile file;
  if (!Storage.openFileForWrite("HUB", TEMP_PATH, file)) return FetchResult::StorageError;
  const auto written = file.write(reinterpret_cast<const uint8_t*>(data.data()), data.size());
  if (!file.close() || written != data.size()) {
    Storage.remove(TEMP_PATH);
    return FetchResult::StorageError;
  }
  return commitSnapshot(snapshot, cacheSlot);
}

FetchResult fetchSnapshot(const Config& config, Snapshot& snapshot, int& cacheSlot) {
  freeink::SecureHttpClient http;
  http.setTimeout(4000);
  if (!http.begin(config.gatewayUrl + SNAPSHOT_PATH)) return FetchResult::ConnectionError;
  if (!config.deviceToken.empty()) http.addHeader("X-Device-Token", config.deviceToken);
  http.addHeader("Accept", "application/json");
  http.addHeader("X-Device-Model", "xteink-x4");
  if (!config.deviceId.empty()) http.addHeader("X-Device-Id", config.deviceId);
  http.addHeader("X-Firmware-Version", HUB_FW_VERSION);
  http.addHeader("X-Firmware-Release", HUB_OTA_RELEASE_TEXT);
  const auto battery = powerManager.getBatteryPercentage();
  if (battery <= 100) http.addHeader("X-Battery-Percent", std::to_string(battery));

  HalFile file;
  if (!Storage.ensureDirectoryExists("/.crosspoint") || !Storage.openFileForWrite("HUB", TEMP_PATH, file)) {
    return FetchResult::StorageError;
  }
  size_t size = 0;
  bool full = false;
  bool writeFailed = false;
  const auto start = millis();
  const int status = http.GET(
      [&](const uint8_t* bytes, size_t length) {
        if (http.getStatus() != 200) return false;
        full = length > MAX_SNAPSHOT_BYTES - size;
        if (full) return false;
        writeFailed = file.write(bytes, length) != length;
        if (writeFailed) return false;
        size += length;
        return true;
      },
      [start] { return millis() - start >= 8000; });
  const bool closed = file.close();
  LOG_INF("HUB", "snapshot http=%d bytes=%u duration_ms=%lu", status, static_cast<unsigned>(size),
          static_cast<unsigned long>(millis() - start));
  FetchResult result = FetchResult::ConnectionError;
  if (writeFailed || !closed) {
    result = FetchResult::StorageError;
  } else if (status == 401 || status == 403) {
    result = FetchResult::Unauthorized;
  } else if (full || (status == 200 && http.responseComplete())) {
    result = FetchResult::InvalidData;
    if (!full) return commitSnapshot(snapshot, cacheSlot);
  }
  Storage.remove(TEMP_PATH);
  return result;
}

}  // namespace epaper_hub
