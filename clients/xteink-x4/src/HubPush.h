#pragma once

#include <WiFiClient.h>

#include "HubDashboardData.h"
#include "HubPushFrame.h"

namespace epaper_hub {
class HubPush {
 public:
  void stop();
  bool poll(const Config& config);
  const std::string& data() const { return frame.payload; }
  void acknowledge(const Config& config, FetchResult result);

 private:
  bool open(const Config& config);
  void retry();
  WiFiClient socket;
  PushFrame frame;
  uint32_t lastRead = 0, nextTry = 0, backoffMs = 15000;
  bool active = false, halted = false;
  uint8_t buffer[768];
  int pos = 0, length = 0;
};
}  // namespace epaper_hub
