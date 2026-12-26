#pragma once

#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <string>

namespace epaper_hub {
// Deliberately small subset of SSE: one id and one compact JSON line.
// HTTP/1.0 keeps transfer coding out of the byte stream.
struct PushFrame {
  enum class Result { Waiting, Complete, Error };
  std::string id, payload;
  int statusCode = 0;

  static bool startsWithIgnoreCase(const std::string& s, const char* prefix) {
    size_t i = 0;
    for (; prefix[i]; ++i) {
      if (i >= s.size()) return false;
      if (std::tolower(static_cast<unsigned char>(s[i])) !=
          std::tolower(static_cast<unsigned char>(prefix[i]))) return false;
    }
    return true;
  }

  Result feed(char c) {
    if (c == '\r') return Result::Waiting;
    if (c != '\n') {
      if (!c || line.size() >= (headers ? 512u : 24u * 1024u + 6)) return Result::Error;
      line += c;
      return Result::Waiting;
    }
    if (headers) {
      if (!status) {
        if (line.size() < 12 || (line.rfind("HTTP/1.0 ", 0) && line.rfind("HTTP/1.1 ", 0))) return Result::Error;
        statusCode = std::atoi(line.c_str() + 9);
        if (statusCode != 200 || line[12] != ' ') return Result::Error;
        status = true;
      } else if (line.empty()) {
        if (!eventStream) return Result::Error;
        headers = false;
      } else if (startsWithIgnoreCase(line, "content-type:")) {
        size_t pos = 13;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
        if (startsWithIgnoreCase(line.substr(pos), "text/event-stream")) eventStream = true;
      } else if (startsWithIgnoreCase(line, "transfer-encoding:")) {
        return Result::Error;
      }
    } else if (line.empty()) {
      if (!id.empty() && !payload.empty()) return Result::Complete;
      if (!id.empty() || !payload.empty()) return Result::Error;
    } else if (!line.rfind("id: ", 0)) {
      id = line.substr(4);
      if (id.empty() || id.size() > 64 || id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567") != std::string::npos)
        return Result::Error;
    } else if (!line.rfind("data: ", 0)) {
      if (id.empty() || !payload.empty()) return Result::Error;
      line.erase(0, 6);
      line.swap(payload);
    } else if (line.front() != ':') return Result::Error;
    line.clear();
    return Result::Waiting;
  }
 private:
  bool headers = true, status = false, eventStream = false;
  std::string line;
};
}  // namespace epaper_hub
