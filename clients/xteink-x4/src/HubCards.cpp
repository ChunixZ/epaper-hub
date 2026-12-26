#include "HubCards.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <GfxRenderer.h>
#include <SecureHttpClient.h>
#include <mbedtls/sha256.h>
#include <new>

namespace epaper_hub {
namespace {
constexpr auto temp = "/.crosspoint/epaper-hub-cards.part";
const char* name(Section kind) {
  return kind == Section::Words ? "words" : kind == Section::Photos ? "photos" : "mijia";
}
std::string path(Section kind) {
  return std::string("/.crosspoint/epaper-hub-") + name(kind) + ".pack";
}
bool open(freeink::SecureHttpClient& http, const Config& config, const std::string& route) {
  http.setTimeout(route.rfind("frame?", 0) == 0 ? 15000 : 5000);
  if (!http.begin(config.gatewayUrl + "/api/v1/x4/" + route)) return false;
  if (!config.deviceToken.empty()) http.addHeader("X-Device-Token", config.deviceToken);
  if (!config.deviceId.empty()) http.addHeader("X-Device-Id", config.deviceId);
  return true;
}
bool verifyDigest(HalFile& file, size_t length) {
  uint8_t block[1024], expected[32], actual[32];
  if (!file.seek(0)) return false;
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  bool valid = !mbedtls_sha256_starts(&hash, 0);
  for (size_t left = length; valid && left;) {
    const auto n = std::min(left, sizeof(block));
    valid = file.read(block, n) == int(n) && !mbedtls_sha256_update(&hash, block, n);
    left -= n;
  }
  valid = valid && !mbedtls_sha256_finish(&hash, actual) && file.read(expected, 32) == 32 &&
          !std::memcmp(expected, actual, 32);
  mbedtls_sha256_free(&hash);
  return valid;
}
bool header(HalFile& file, Section kind, Pack& info) {
  uint8_t bytes[Pack::header];
  if (file.read(bytes, sizeof(bytes)) != int(sizeof(bytes)) || !info.parse(kind, bytes, file.size())) return false;
  if (info.frame) {
    uint8_t settings[2];
    if (file.read(settings, 2) != 2 || !Frame::interval(settings[0]) || settings[1] > 1) return false;
    info.minutes = settings[0];
    info.wallpaper = settings[1] == 1;
  }
  return true;
}

bool verify(HalFile& file, Section kind, Pack& info) {
  return header(file, kind, info) && verifyDigest(file, file.size() - Pack::digest) &&
         (!info.frame || verifyDigest(file, Frame::prefix - Pack::digest));
}

bool paint(HalFile& file, GfxRenderer& renderer, size_t pos) {
  if (!file.seek(pos)) return false;
  renderer.clearScreen();
  return Frame::draw(renderer.getScreenWidth(), renderer.getScreenHeight(),
                     [&](uint8_t* buffer, size_t n) { return file.read(buffer, n) == int(n); },
                     [&](int x, int y) { renderer.drawPixel(x, y, true); });
}
}  // namespace

namespace {
constexpr auto lockPath = "/.crosspoint/epaper-lock.bin";
constexpr auto lockTemp = "/.crosspoint/epaper-lock.part";

LockMode readLock(HalFile& file, const char* path) {
  if (!Storage.exists(path) || !Storage.openFileForRead("HUB", path, file)) return LockMode::Invalid;
  const int value = file.read();
  if (value < 0 || value >= int(LockMode::Invalid)) return LockMode::Invalid;
  const auto mode = static_cast<LockMode>(value);
  const size_t length = 1 + (mode == LockMode::Photo ? Frame::image : 0);
  return file.size() == length + 32 && verifyDigest(file, length) ? mode : LockMode::Invalid;
}
}  // namespace

LockMode lockMode() {
  HalFile file;
  const auto mode = readLock(file, lockPath);
  return mode == LockMode::Invalid ? LockMode::Shared : mode;
}

int photoCount() {
  HalFile file;
  Pack info;
  return Storage.exists(Frame::path) && Storage.openFileForRead("HUB", Frame::path, file) &&
         verify(file, Section::Photos, info) && info.frame ? info.count : 0;
}

bool saveLock(LockMode mode, unsigned index) {
  if (mode >= LockMode::Invalid) return false;
  HalFile source, target;
  if (mode == LockMode::Photo) {
    Pack info;
    if (!Storage.openFileForRead("HUB", Frame::path, source) || !verify(source, Section::Photos, info) ||
        !info.frame || index >= info.count || !source.seek(Frame::start(index, false))) return false;
  }
  if (!Storage.ensureDirectoryExists("/.crosspoint") || !Storage.openFileForWrite("HUB", lockTemp, target)) return false;
  const uint8_t value = static_cast<uint8_t>(mode);
  uint8_t block[600], digest[32];
  mbedtls_sha256_context hash;
  mbedtls_sha256_init(&hash);
  bool ok = target.write(value) == 1 && !mbedtls_sha256_starts(&hash, 0) && !mbedtls_sha256_update(&hash, &value, 1);
  if (mode == LockMode::Photo) {
    for (size_t pos = 0; ok && pos < Frame::image; pos += sizeof(block)) {
      ok = source.read(block, sizeof(block)) == int(sizeof(block)) &&
           target.write(block, sizeof(block)) == sizeof(block) && !mbedtls_sha256_update(&hash, block, sizeof(block));
    }
  }
  ok = ok && !mbedtls_sha256_finish(&hash, digest) && target.write(digest, 32) == 32;
  mbedtls_sha256_free(&hash);
  target.close();
  HalFile check;
  if (!ok || readLock(check, lockTemp) != mode) return false;
  check.close();
  return Storage.replaceFile(lockTemp, lockPath);
}

bool drawPinned(GfxRenderer& renderer) {
  HalFile file;
  if (readLock(file, lockPath) != LockMode::Photo) return false;
  const auto orientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  if (paint(file, renderer, 1)) return true;
  renderer.setOrientation(orientation);
  return false;
}

bool drawFrame(GfxRenderer& renderer, unsigned page) {
  HalFile file;
  Pack info;
  return Storage.openFileForRead("HUB", Frame::path, file) && header(file, Section::Photos, info) &&
         info.frame && page < info.count && paint(file, renderer, Frame::start(page, renderer.getScreenWidth() == 800));
}

bool drawWallpaper(GfxRenderer& renderer) {
  if (!Storage.exists(Frame::path)) return false;
  HalFile file;
  Pack info;
  if (!Storage.openFileForRead("HUB", Frame::path, file) || !header(file, Section::Photos, info) ||
      !info.frame || !info.wallpaper || !verifyDigest(file, Frame::prefix - Pack::digest)) return false;
  const auto orientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const bool ready = paint(file, renderer, 20);
  if (!ready) renderer.setOrientation(orientation);
  return ready;
}

bool Cards::load(Section kind, bool fresh, const std::string& reviewScope) {
  if (kind == Section::Words && !fresh) reviews.restore(reviewScope);
  const auto target = path(kind);
  HalFile file;
  Pack next;
  if (!Storage.openFileForRead("HUB", fresh ? temp : target.c_str(), file) || !verify(file, kind, next)) {
    status = fresh ? "数据校验失败" : "按确认同步";
    return false;
  }
  file.close();
  if (next.count && !bitmap) bitmap.reset(new (std::nothrow) uint8_t[next.pixels]);
  if ((next.count && !bitmap) || (fresh && !Storage.replaceFile(temp, target.c_str()))) {
    status = "无法保存";
    return false;
  }
  pack = next;
  live = fresh;
  index = 0;
  status = fresh ? "已同步" : "本地缓存";
  if (kind == Section::Words && !reviews.healthy) status = "学习记录损坏";
  if (!pack.count) {
    word.clear();
    return true;
  }
  if (!readPage(kind, 0)) return false;
  if (kind == Section::Words && !fresh && reviews.count()) {
    for (uint8_t i = 1; i < pack.count && reviews.grade(word); ++i)
      if (!readPage(kind, i)) return false;
  }
  return true;
}

bool Cards::readPage(Section kind, uint8_t page) {
  HalFile file;
  uint8_t meta[Pack::meta]{};
  confirming = answer = false;
  word.clear();
  action = 0;
  if (!bitmap || page >= pack.count || !Storage.openFileForRead("HUB", path(kind), file) ||
      !file.seek(pack.frame ? Frame::preview(page) : Pack::header + page * (Pack::meta + pack.pixels)) ||
      (!pack.frame && file.read(meta, sizeof(meta)) != int(sizeof(meta))) ||
      file.read(bitmap.get(), pack.pixels) != int(pack.pixels)) {
    disarm();
    pack = {};
    status = "请检查存储卡";
    return false;
  }
  index = page;
  if (kind == Section::Words && meta[0] == 3) {
    word.assign(reinterpret_cast<const char*>(meta + 1), 32);
    if (word.find_first_not_of("0123456789abcdef") != std::string::npos) word.clear();
  }
  if (live && kind == Section::Mijia && (meta[0] == 1 || meta[0] == 2)) {
    std::memcpy(ticket, meta + 1, 32);
    if (std::strspn(ticket, "0123456789abcdef") == 32) action = meta[0];
  }
  return true;
}

void Cards::mark(bool known) {
  if (!grading()) return;
  if (!reviews.save(reviews.entries + word + (known ? '1' : '0'))) {
    status = "保存失败,请重试";
    return;
  }
  status = "已保存";
  if (reviews.count() >= pack.count) return;
  for (uint8_t i = 0; i < pack.count; ++i) {
    if (!readPage(Section::Words, (index + 1) % pack.count) || !reviews.grade(word)) break;
  }
}

bool Cards::upload(const Config& config, bool& stale) {
  freeink::SecureHttpClient http;
  status = "上传失败,已保留";
  if (!open(http, config, "reviews")) return false;
  http.addHeader("Content-Type", "application/json");
  const int code = http.POST(reviews.payload());
  if (code == 401 || code == 403) status = "请检查设备令牌";
  if (code == 409) status = "请核对网关与设备";
  if (code != 200 || !http.responseComplete()) return false;
  stale = http.getString() == "X4R1 stale";
  return stale || http.getString() == "X4R1 ok";
}

void Cards::sync(Section kind, const Config& config, uint32_t offset) {
  disarm();
  const bool study = kind == Section::Words;
  const auto scope = configScope(config);
  if (study && reviews.scope != scope) reviews.restore(scope);
  bool stale = false;
  if (study && !reviews.healthy) {
    // Recover corrupted offline review slots so vocabulary sync is never permanently deadlocked.
    reviews.reset();
  }
  // Once a grade changes scheduling, offsets in the old ordering are invalid.
  const bool pending = study && reviews.count();
  if (pending) {
    if (!upload(config, stale)) return;
    offset = 0;
  }
  freeink::SecureHttpClient http;
  const bool album = kind == Section::Photos;
  const auto route = (album ? "frame" : std::string("cards/") + name(kind)) + "?offset=" + std::to_string(offset);
  if (!open(http, config, study ? route + "&study=1" : route)) {
    status = "网关未连接";
    return;
  }
  HalFile file;
  if (!Storage.ensureDirectoryExists("/.crosspoint") || !Storage.openFileForWrite("HUB", temp, file)) {
    status = "请检查存储卡";
    return;
  }
  size_t left = album ? Frame::maximum : Pack::header + 16 * (Pack::meta + 16000) + Pack::digest;
  const auto start = millis();
  const int code = http.GET([&](const uint8_t* bytes, size_t n) {
    if (http.getStatus() != 200 || n > left) return false;
    left -= n;
    return file.write(bytes, n) == n;
  }, [start, album] { return millis() - start >= (album ? 90000u : 25000u); });
  file.close();
  if (code == 200 && http.responseComplete() && !http.callbackAborted()) {
    // Clear uploaded reviews before swapping in the new lesson so a power drop never
    // binds old grades to the newly downloaded batch (re-fetching is always safe).
    if (pending && !reviews.save("")) {
      Storage.remove(temp);
      status = "请检查存储卡";
      return;
    }
    if (load(kind, true, scope)) {
      if (stale) status = "已跳过旧记录";
      return;
    }
  } else {
    status = (code == 401 || code == 403) ? "请检查设备令牌"
           : (code == 409 && kind == Section::Mijia) ? "米家未登录"
           : "同步失败";
  }
  Storage.remove(temp);
}

void Cards::command(const Config& config) {
  if (!live || !confirming || !action) return;
  std::string payload = std::string("{\"ticket\":\"") + ticket + "\",\"power\":" +
                        (action == 2 ? "true}" : "false}");
  disarm();
  freeink::SecureHttpClient http;
  status = "结果未确认";
  if (!open(http, config, "power")) return;
  http.addHeader("Content-Type", "application/json");
  const int code = http.POST(payload);
  if (code == 202) status = "已发送,请稍后刷新";
  else if (code == 409) status = "已失效,请刷新";
  else if (code == 401 || code == 403) status = "没有控制权限";
}
}  // namespace epaper_hub
