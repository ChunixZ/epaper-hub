// Feed fragmented HTTP/1.0 streams directly to the firmware parser.
#include "HubPushFrame.h"
#include <cassert>
#include <iostream>

using epaper_hub::PushFrame;
using Result = PushFrame::Result;

static Result feed(PushFrame& frame, const std::string& bytes) {
  Result result = Result::Waiting;
  for (const char c : bytes) {
    result = frame.feed(c);
    if (result != Result::Waiting) return result;
  }
  return result;
}

int main(int argc, char**) {
  if (argc > 1) {
    PushFrame frame;
    char c;
    while (std::cin.get(c)) {
      const auto result = frame.feed(c);
      assert(result != Result::Error);
      if (result == Result::Complete) {
        std::cout << frame.payload;
        return 0;
      }
    }
    return 1;
  }
  PushFrame frame;
  const std::string head = "HTTP/1.0 200 OK\r\nContent-Type: text/event-stream\r\n\r\n";
  assert(feed(frame, head + ": connected\n\n: ping\n\nid: ABCD2\ndata: {") == Result::Waiting);
  assert(feed(frame, "}\n\n") == Result::Complete);
  assert(frame.payload == "{}" && frame.id == "ABCD2" && frame.statusCode == 200);
  frame.payload.clear();
  frame.id.clear();
  assert(feed(frame, "id: BCDE3\ndata: {\"value\":0}\n\n") == Result::Complete);
  assert(frame.payload == "{\"value\":0}" && frame.id == "BCDE3");
  // Case-insensitive Content-Type support (e.g. behind reverse proxies).
  PushFrame lower;
  assert(feed(lower, "HTTP/1.1 200 OK\r\ncontent-type: text/event-stream; charset=utf-8\r\n\r\nid: ABCD2\ndata: {}\n\n") ==
         Result::Complete);
  assert(lower.payload == "{}" && lower.statusCode == 200);
  // Auth/not-found status codes are exposed so HubPush halts reconnect loops.
  PushFrame denied;
  assert(feed(denied, "HTTP/1.0 401 Unauthorized\r\n") == Result::Error && denied.statusCode == 401);
  PushFrame forbidden;
  assert(feed(forbidden, "HTTP/1.1 403 Forbidden\r\n") == Result::Error && forbidden.statusCode == 403);
  PushFrame missing;
  assert(feed(missing, "HTTP/1.0 404 Not Found\r\n") == Result::Error && missing.statusCode == 404);
  for (auto input : {std::string("HTTP/1.0 200 OK\r\ntransfer-encoding: chunked\r\ncontent-type: text/event-stream\r\n\r\n"),
                     head + "id: invalid\n", head + "data: {}\n\n", head + "id: A\ndata: " + std::string(24577, 'x')}) {
    PushFrame invalid;
    assert(feed(invalid, input) == Result::Error);
  }
}
