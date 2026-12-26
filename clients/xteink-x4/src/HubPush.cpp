#include "HubPush.h"

#include <Arduino.h>
#include <Logging.h>
#include <SecureHttpClient.h>

#include <cstdlib>

namespace epaper_hub {
void HubPush::stop() {
  socket.stop();
  active = false;
  halted = false;
  nextTry = 0;
  backoffMs = 15000;
  pos = length = 0;
  frame = {};
}

void HubPush::retry() {
  const uint32_t delay = backoffMs;
  const uint32_t nextBackoff = delay < 300000u ? (delay * 2u > 300000u ? 300000u : delay * 2u) : 300000u;
  stop();
  backoffMs = nextBackoff;
  nextTry = millis() + delay;
}

bool HubPush::open(const Config& config) {
  // loadConfig already excludes paths, user info and control characters.
  if (config.gatewayUrl.rfind("http://", 0) != 0) return false;
  const auto authority = config.gatewayUrl.substr(7);
  const auto colon = authority.rfind(':');
  auto host = authority;
  long port = 80;
  if (colon != std::string::npos && authority.back() != ']') {
    host = authority.substr(0, colon);
    char* end = nullptr;
    port = std::strtol(authority.c_str() + colon + 1, &end, 10);
    if (*end || port <= 0 || port > 65535) return false;
  }
  if (host.size() > 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
  if (host.empty() || !socket.connect(host.c_str(), port, 1200)) return false;
  std::string request = "GET /api/v1/x4/stream HTTP/1.0\r\nHost: " + authority +
                        "\r\nAccept: text/event-stream\r\n";
  if (!config.deviceToken.empty()) request += "X-Device-Token: " + config.deviceToken + "\r\n";
  if (!config.deviceId.empty()) request += "X-Device-Id: " + config.deviceId + "\r\n";
  request += "\r\n";
  lastRead = millis();
  return socket.print(request.c_str()) == request.size();
}

bool HubPush::poll(const Config& config) {
  if (halted) return false;
  if (!active) {
    if (nextTry && static_cast<int32_t>(millis() - nextTry) < 0) return false;
    active = open(config);
    if (!active) retry();
    return false;
  }
  // Read at most one buffer per loop so navigation stays responsive.
  if (pos >= length) {
    if (!socket.available()) {
      if (!socket.connected() || millis() - lastRead > 45000) retry();
      return false;
    }
    length = socket.read(buffer, sizeof(buffer));
    pos = 0;
    if (length <= 0) return false;
    lastRead = millis();
  }
  while (pos < length) {
    const auto result = frame.feed(buffer[pos++]);
    if (result == PushFrame::Result::Complete) {
      backoffMs = 15000;
      return true;
    }
    if (result == PushFrame::Result::Error) {
      const int code = frame.statusCode;
      if (code == 401 || code == 403 || code == 404) {
        stop();
        halted = true;
      } else {
        retry();
      }
      return false;
    }
  }
  return false;
}

void HubPush::acknowledge(const Config& config, FetchResult result) {
  const char* state = result == FetchResult::Success ? "applied" :
                      result == FetchResult::Uncached ? "uncached" : "failed";
  freeink::SecureHttpClient http;
  http.setTimeout(1800);
  int code = -1;
  if (http.begin(config.gatewayUrl + "/api/v1/x4/ack")) {
    if (!config.deviceToken.empty()) http.addHeader("X-Device-Token", config.deviceToken);
    if (!config.deviceId.empty()) http.addHeader("X-Device-Id", config.deviceId);
    http.addHeader("Content-Type", "application/json");
    code = http.POST("{\"id\":\"" + frame.id + "\",\"result\":\"" + state + "\"}");
  }
  LOG_INF("HUB", "push result=%s ack=%d", state, code);
  frame.id.clear();
  frame.payload.clear();
  if (code != 200 && code != 409) retry();
}
}  // namespace epaper_hub
