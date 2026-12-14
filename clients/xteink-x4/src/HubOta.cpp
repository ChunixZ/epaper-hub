#include "HubOta.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

#include <array>
#include <string_view>
#include <utility>

#include "HubOtaBuild.h"

namespace epaper_hub {
namespace {
constexpr char CHANNEL[] = "epaper-hub/xteink-x4/v1";
constexpr char OTA_PATH[] = "/api/v1/ota/xteink-x4/";
constexpr size_t MAX_MANIFEST_SIZE = 768;
constexpr size_t MAX_FIRMWARE_SIZE = 0x640000;
constexpr char HEX_DIGITS[] = "0123456789abcdef";
[[gnu::used, gnu::retain]] const char firmwareRelease[] = "EPAPERHUB-X4-OTA-V1:" HUB_OTA_RELEASE_TEXT ";";

[[gnu::used, gnu::retain]] const char firmwareVersion[] = "EPAPERHUB-FW-V1:xteink-x4:" HUB_FW_VERSION ";";

int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool decodeHex(std::string_view text, uint8_t* output, size_t size) {
  if (text.size() != size * 2) return false;
  for (size_t i = 0; i < size; ++i) {
    const int high = nibble(text[i * 2]);
    const int low = nibble(text[i * 2 + 1]);
    if (high < 0 || low < 0) return false;
    output[i] = static_cast<uint8_t>((high << 4) | low);
  }
  return true;
}

bool signedRelease(const OtaRelease& release, std::string_view signature) {
  std::array<uint8_t, 72> der{};
  const size_t length = signature.size() / 2;
  if (length == 0 || length > der.size() || !decodeHex(signature, der.data(), length)) return false;

  const std::string payload = std::string(CHANNEL) + '\n' + std::to_string(release.release) + '\n' +
                              std::to_string(release.size) + '\n' + release.sha256 + '\n';
  std::array<uint8_t, 32> digest{};
  if (mbedtls_sha256(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), digest.data(), 0)) return false;

  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  const bool valid = mbedtls_pk_parse_public_key(&key, HUB_OTA_PUBLIC_KEY, sizeof(HUB_OTA_PUBLIC_KEY)) == 0 &&
                     mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest.data(), digest.size(), der.data(), length) == 0;
  mbedtls_pk_free(&key);
  return valid;
}

bool openRequest(freeink::SecureHttpClient& http, const Config& config, const std::string& path) {
  http.setTimeout(5000);
  if (!http.begin(config.gatewayUrl + OTA_PATH + path)) return false;
  if (!config.deviceId.empty()) http.addHeader("X-Device-Id", config.deviceId);
  if (!config.deviceToken.empty()) http.addHeader("X-Device-Token", config.deviceToken);
  return true;
}
}  // namespace

bool usesHubOta() { return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4; }

std::string currentVersion() { return HUB_FW_VERSION; }
unsigned currentRelease() { return HUB_OTA_RELEASE; }

OtaCheck checkRelease(OtaRelease& release) {
  release = {};
  auto config = loadConfig();
  if (config.gatewayUrl.empty()) return OtaCheck::Unconfigured;
  freeink::SecureHttpClient http;
  if (!openRequest(http, config, config.beta ? "beta" : "latest")) return OtaCheck::Unavailable;
  std::string body;
  bool tooLarge = false;
  const auto start = millis();
  const int status = http.GET([&](const uint8_t* bytes, size_t length) {
    if (http.getStatus() != 200) return false;
    tooLarge = length > MAX_MANIFEST_SIZE - body.size();
    if (tooLarge) return false;
    body.append(reinterpret_cast<const char*>(bytes), length);
    return true;
  }, [start] { return millis() - start >= 10000; });
  LOG_INF("HUB", "ota channel=%s http=%d bytes=%u", config.beta ? "beta" : "latest", status,
          static_cast<unsigned>(body.size()));
  if (status == 404) {
    release.config.beta = config.beta;
    return OtaCheck::Missing;
  }
  if (status == 401 || status == 403) return OtaCheck::Unauthorized;
  if (tooLarge) return OtaCheck::InvalidManifest;
  if (status != 200 || !http.responseComplete()) return OtaCheck::Unavailable;

  JsonDocument json;
  if (deserializeJson(json, body) || std::string_view(json["channel"] | "") != CHANNEL ||
      !json["release"].is<unsigned>() || !json["size"].is<size_t>()) return OtaCheck::InvalidManifest;
  OtaRelease candidate{std::move(config), json["release"].as<unsigned>(), json["size"].as<size_t>(), json["sha256"] | ""};
  if (candidate.release == 0 || candidate.size < 65536 || candidate.size > MAX_FIRMWARE_SIZE ||
      candidate.sha256.size() != 64 || candidate.sha256.find_first_not_of(HEX_DIGITS) != std::string::npos ||
      !signedRelease(candidate, json["signature"] | "")) return OtaCheck::InvalidManifest;
  candidate.version = json["version"] | "";
  if (candidate.version.empty() || candidate.version.size() > 20 ||
      candidate.version.find_first_not_of("v0123456789.") != std::string::npos)
    candidate.version = "r" + std::to_string(candidate.release);
  release = std::move(candidate);
  LOG_INF("HUB", "ota installed=%u offered=%u", currentRelease(), release.release);
  if (release.release < currentRelease()) return OtaCheck::Ahead;
  if (release.release == currentRelease()) return OtaCheck::Current;
  return OtaCheck::Ready;
}

bool downloadRelease(const OtaRelease& release, const std::function<bool(const uint8_t*, size_t)>& onData,
                     bool& integrityError) {
  integrityError = false;
  freeink::SecureHttpClient http;
  if (!openRequest(http, release.config, release.sha256 + ".bin")) return false;

  size_t received = 0;
  std::array<uint8_t, 32> digest{}, expected{};
  if (!decodeHex(release.sha256, expected.data(), expected.size())) return false;
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  const auto start = millis();
  const bool hashed = mbedtls_sha256_starts(&hash, 0) == 0 && http.GET([&](const uint8_t* data, size_t size) {
    if (http.getStatus() != 200) return false;
    if (size > release.size - received) {
      integrityError = true;
      return false;
    }
    if (mbedtls_sha256_update(&hash, data, size) != 0 || !onData(data, size)) return false;
    received += size;
    return true;
  }, [start] { return millis() - start >= 180000; }) == 200 && http.responseComplete() &&
      !http.callbackAborted() && mbedtls_sha256_finish(&hash, digest.data()) == 0;
  mbedtls_sha256_free(&hash);
  if (!hashed) return false;
  integrityError = received != release.size || digest != expected;
  return !integrityError;
}

}  // namespace epaper_hub
