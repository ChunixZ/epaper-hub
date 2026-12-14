#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "HubDashboardData.h"

namespace epaper_hub {

enum class OtaCheck { Ready, Current, Ahead, Missing, Unauthorized, Unconfigured, Unavailable, InvalidManifest };

struct OtaRelease {
  Config config;
  unsigned release = 0;
  size_t size = 0;
  std::string sha256;
  std::string version;
};

bool usesHubOta();
unsigned currentRelease();
std::string currentVersion();
OtaCheck checkRelease(OtaRelease& release);
bool downloadRelease(const OtaRelease& release, const std::function<bool(const uint8_t*, size_t)>& onData,
                     bool& integrityError);

}  // namespace epaper_hub
