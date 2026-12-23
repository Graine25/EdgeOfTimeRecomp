// platform/updater.cpp
// Copyright Rien Gupta <rgupta9@scu.edu>
// BSD 3-Clause

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "platform/updater.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include <rex/cvar.h>

#include "core/build_info.h"
#include "core/export.h"
#include "core/logging.h"
#include "platform/process.h"
#include "platform/update_api.h"

REXCVAR_DEFINE_BOOL(eot_update_check, true, "EdgeOfTime/Config", "Check for new versions");

REXCVAR_DEFINE_STRING(eot_update_url, "", "EdgeOfTime/Config", "Where updates come from");

namespace eot::platform {
namespace {

namespace fs = std::filesystem;

constexpr const char *kReleases = "https://github.com/Graine25/EdgeOfTimeRecomp/releases/";
constexpr const char *kManifestName = "content.txt";
constexpr const char *kWorkFolder = "update";

class Sha256 {
public:
  void Update(const uint8_t *data, size_t size) {
    total_ += size;
    while (size) {
      const size_t take = std::min(size, block_.size() - fill_);
      std::memcpy(block_.data() + fill_, data, take);
      fill_ += take;
      data += take;
      size -= take;
      if (fill_ == block_.size()) {
        Compress();
        fill_ = 0;
      }
    }
  }

  std::string Finish() {
    const uint64_t bits = total_ * 8;
    const uint8_t one = 0x80, zero = 0;
    Update(&one, 1);
    while (fill_ != 56)
      Update(&zero, 1);
    for (int i = 7; i >= 0; --i) {
      const uint8_t b = static_cast<uint8_t>(bits >> (i * 8));
      Update(&b, 1);
    }
    std::string hex;
    for (uint32_t word : state_)
      for (int i = 28; i >= 0; i -= 4)
        hex.push_back("0123456789abcdef"[(word >> i) & 0xF]);
    return hex;
  }

private:
  static uint32_t Rotate(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

  void Compress() {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
      w[i] = (uint32_t(block_[i * 4]) << 24) | (uint32_t(block_[i * 4 + 1]) << 16) |
             (uint32_t(block_[i * 4 + 2]) << 8) | uint32_t(block_[i * 4 + 3]);
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = Rotate(w[i - 15], 7) ^ Rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = Rotate(w[i - 2], 17) ^ Rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::array<uint32_t, 8> v = state_;
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = Rotate(v[4], 6) ^ Rotate(v[4], 11) ^ Rotate(v[4], 25);
      const uint32_t choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
      const uint32_t t1 = v[7] + s1 + choose + k[i] + w[i];
      const uint32_t s0 = Rotate(v[0], 2) ^ Rotate(v[0], 13) ^ Rotate(v[0], 22);
      const uint32_t major = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
      for (int j = 7; j > 0; --j)
        v[j] = v[j - 1];
      v[4] += t1;
      v[0] = t1 + s0 + major;
    }
    for (int i = 0; i < 8; ++i)
      state_[i] += v[i];
  }

  std::array<uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::array<uint8_t, 64> block_{};
  size_t fill_ = 0;
  uint64_t total_ = 0;
};

std::string HashFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  Sha256 sha;
  std::vector<uint8_t> buffer(256 * 1024);
  while (in) {
    in.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
    sha.Update(buffer.data(), static_cast<size_t>(in.gcount()));
  }
  return sha.Finish();
}

struct Item {
  std::string key;
  std::string asset;
  uint64_t size = 0;
  std::string sha;
  bool app = false;
};

struct Release {
  std::string tag;
  std::string version;
  uint64_t built = 0;
  std::vector<Item> items;
};

std::mutex g_mutex;
std::vector<Item> g_wanted;
std::string g_tag;
fs::path g_root;
fs::path g_game;
std::atomic<int> g_state{EOT_UPDATE_IDLE};
std::atomic<int> g_flags{0};
std::atomic<int> g_percent{0};
std::atomic<int> g_megabytes{0};

uint64_t Number(std::string_view text) {
  uint64_t v = 0;
  std::from_chars(text.data(), text.data() + text.size(), v);
  return v;
}

std::vector<std::string> Split(const std::string &line) {
  std::vector<std::string> fields;
  size_t from = 0;
  for (;;) {
    const size_t to = line.find('\t', from);
    fields.push_back(line.substr(from, to == std::string::npos ? to : to - from));
    if (to == std::string::npos)
      return fields;
    from = to + 1;
  }
}

bool PlainName(std::string_view name) {
  return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string_view::npos;
}

// Downloads may only land among the port's packages or the mods.
bool SafeContentKey(std::string_view key) {
  if (!key.starts_with("Data/custom/") && !key.starts_with("mods/"))
    return false;
  size_t from = 0;
  for (;;) {
    const size_t to = key.find('/', from);
    if (!PlainName(key.substr(from, to == std::string_view::npos ? to : to - from)))
      return false;
    if (to == std::string_view::npos)
      return true;
    from = to + 1;
  }
}

bool ReadRelease(const fs::path &path, Release &out) {
  std::ifstream in(path);
  std::string line;
  if (!std::getline(in, line) || !line.starts_with("reeot-content\t1"))
    return false;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::vector<std::string> f = Split(line);
    if (f.size() == 2 && f[0] == "tag")
      out.tag = f[1];
    else if (f.size() == 2 && f[0] == "version")
      out.version = f[1];
    else if (f.size() == 2 && f[0] == "built")
      out.built = Number(f[1]);
    else if (f.size() == 5 && (f[0] == "app" || f[0] == "content")) {
      Item item{f[1], f[2], Number(f[3]), f[4], f[0] == "app"};
      if (!PlainName(item.asset) || item.sha.size() != 64 || (!item.app && !SafeContentKey(item.key)))
        return false;
      out.items.push_back(std::move(item));
    }
  }
  return PlainName(out.tag) && !out.version.empty();
}

std::array<uint64_t, 4> VersionParts(std::string_view text) {
  std::array<uint64_t, 4> parts{};
  size_t from = 0;
  for (size_t i = 0; i < parts.size() && from < text.size(); ++i) {
    size_t to = text.find('.', from);
    if (to == std::string_view::npos)
      to = text.size();
    parts[i] = Number(text.substr(from, to - from));
    from = to + 1;
  }
  return parts;
}

bool Newer(const Release &release) {
  const auto theirs = VersionParts(release.version);
  const auto ours = VersionParts(REEOT_VERSION_STRING);
  if (theirs != ours)
    return theirs > ours;
  return release.built > REEOT_COMMIT_TIME;
}

fs::path ContentPath(const std::string &key) {
  return (key.starts_with("mods/") ? g_root : g_game) / fs::path(key);
}

// The system's curl and archive tool carry their own certificates and formats.
bool Run(const std::vector<std::string> &args, const fs::path &watch = {}, uint64_t done = 0, uint64_t total = 0) {
  std::vector<const char *> argv;
  for (const std::string &a : args)
    argv.push_back(a.c_str());
  argv.push_back(nullptr);
  const SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char **>(argv.data()));
#if defined(_WIN32)
  SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
  SDL_Process *process = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  if (!process) {
    EOT_WARN("[update] could not start {}: {}", args.front(), SDL_GetError());
    return false;
  }
  int code = -1;
  while (!SDL_WaitProcess(process, false, &code)) {
    if (total) {
      std::error_code ec;
      const uint64_t have = fs::file_size(watch, ec);
      g_percent = static_cast<int>(std::min<uint64_t>(99, (done + (ec ? 0 : have)) * 100 / total));
    }
    SDL_Delay(100);
  }
  SDL_DestroyProcess(process);
  if (code != 0)
    EOT_WARN("[update] {} ended with {}", args.front(), code);
  return code == 0;
}

std::string Utf8(const fs::path &path) {
  const std::u8string u = path.u8string();
  return std::string(u.begin(), u.end());
}

std::string Base(const std::string &tail) {
  std::string base = REXCVAR_GET(eot_update_url);
  if (base.empty())
    return kReleases + tail;
  if (base.back() != '/')
    base += '/';
  return base;
}

bool Fetch(const std::string &url, const fs::path &to, int seconds, uint64_t done = 0, uint64_t total = 0) {
  std::vector<std::string> args{"curl", "-fsSL", "--connect-timeout", "5"};
  if (seconds) {
    args.push_back("--max-time");
    args.push_back(std::to_string(seconds));
  } else {
    args.insert(args.end(), {"--speed-limit", "1024", "--speed-time", "30"});
  }
  args.insert(args.end(), {"-o", Utf8(to), url});
  return Run(args, to, done, total);
}

void Check() {
  std::error_code ec;
  const fs::path work = g_root / kWorkFolder;
  fs::remove_all(work, ec);
  fs::create_directories(work, ec);
  const fs::path manifest = work / kManifestName;
  Release release;
  if (!Fetch(Base("latest/download/") + kManifestName, manifest, 15) || !ReadRelease(manifest, release)) {
    EOT_INFO("[update] no release list; carrying on");
    g_state = EOT_UPDATE_CURRENT;
    return;
  }
  std::vector<Item> wanted;
  int flags = 0;
  uint64_t bytes = 0;
  const bool newer = Newer(release);
  for (const Item &item : release.items) {
    if (item.app) {
      if (!newer || item.key != REEOT_BUILD_PLATFORM)
        continue;
      flags |= EOT_UPDATE_APP;
    } else {
      const fs::path have = ContentPath(item.key);
      if (fs::is_regular_file(have, ec) && fs::file_size(have, ec) == item.size && HashFile(have) == item.sha)
        continue;
      flags |= EOT_UPDATE_CONTENT;
    }
    bytes += item.size;
    wanted.push_back(item);
  }
  EOT_INFO("[update] release {} (v{}): {} file(s) to fetch", release.tag, release.version, wanted.size());
  if (wanted.empty()) {
    g_state = EOT_UPDATE_CURRENT;
    return;
  }
  {
    std::lock_guard lock(g_mutex);
    g_wanted = std::move(wanted);
    g_tag = release.tag;
  }
  g_flags = flags;
  g_megabytes = static_cast<int>((bytes + (1u << 20) - 1) >> 20);
  g_state = EOT_UPDATE_AVAILABLE;
}

#if defined(__APPLE__)
bool InstallApp(const fs::path &archive, const fs::path &) {
  if (!InAppBundle()) {
    EOT_WARN("[update] this copy is not an app bundle; not replacing it");
    return false;
  }
  const fs::path bundle = ProgramDir().parent_path().parent_path();
  if (bundle.string().find("/AppTranslocation/") != std::string::npos) {
    EOT_WARN("[update] macOS is running a translocated copy; move the app to Applications first");
    return false;
  }
  std::error_code ec;
  const fs::path stage = bundle.parent_path() / ".eot-update";
  fs::remove_all(stage, ec);
  if (!fs::create_directories(stage, ec) || !Run({"ditto", "-x", "-k", Utf8(archive), Utf8(stage)}))
    return false;
  fs::path fresh;
  for (const auto &entry : fs::directory_iterator(stage, ec))
    if (entry.path().extension() == ".app")
      fresh = entry.path();
  if (fresh.empty() || !Run({"codesign", "--verify", "--deep", "--strict", Utf8(fresh)}))
    return false;
  const fs::path old = stage / "old.app";
  fs::rename(bundle, old, ec);
  if (ec) {
    EOT_WARN("[update] could not move {} aside: {}", bundle.string(), ec.message());
    return false;
  }
  fs::rename(fresh, bundle, ec);
  if (ec) {
    fs::rename(old, bundle, ec);
    return false;
  }
  return true;
}
#elif defined(_WIN32)
bool InstallApp(const fs::path &archive, const fs::path &work) {
  std::error_code ec;
  const fs::path stage = work / "app";
  if (!fs::create_directories(stage, ec) || !Run({"tar", "-xf", Utf8(archive), "-C", Utf8(stage)}))
    return false;
  fs::path from;
  for (const auto &entry : fs::recursive_directory_iterator(stage, ec))
    if (entry.path().filename() == kExecutableFileName)
      from = entry.path().parent_path();
  if (from.empty())
    return false;
  const fs::path to = ProgramDir();
  std::vector<fs::path> moved;
  bool ok = true;
  for (const auto &entry : fs::directory_iterator(from, ec)) {
    if (!entry.is_regular_file() || entry.path().extension() == ".pdb")
      continue;
    const fs::path dst = to / entry.path().filename();
    fs::path aside = dst;
    aside += ".old";
    if (fs::exists(dst, ec)) {
      fs::remove(aside, ec);
      fs::rename(dst, aside, ec);
      if (ec) {
        ok = false;
        break;
      }
      moved.push_back(dst);
    }
    if (!fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec)) {
      ok = false;
      break;
    }
  }
  if (ok)
    return true;
  for (const fs::path &dst : moved) {
    fs::path aside = dst;
    aside += ".old";
    fs::remove(dst, ec);
    fs::rename(aside, dst, ec);
  }
  return false;
}
#else
bool InstallApp(const fs::path &archive, const fs::path &) {
  const char *appimage = std::getenv("APPIMAGE");
  if (!appimage || !*appimage) {
    EOT_WARN("[update] this copy is not an AppImage; not replacing it");
    return false;
  }
  std::error_code ec;
  fs::path fresh = appimage;
  fresh += ".new";
  fs::copy_file(archive, fresh, fs::copy_options::overwrite_existing, ec);
  if (ec)
    return false;
  fs::permissions(fresh, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                  fs::perm_options::add, ec);
  fs::rename(fresh, appimage, ec);
  return !ec;
}
#endif

void Download() {
  std::vector<Item> items;
  std::string tag;
  {
    std::lock_guard lock(g_mutex);
    items = g_wanted;
    tag = g_tag;
  }
  std::error_code ec;
  const fs::path work = g_root / kWorkFolder;
  uint64_t total = 0, done = 0;
  for (const Item &item : items)
    total += item.size;
  const std::string base = Base("download/" + tag + "/");
  // Everything is fetched and checked before anything is put in place.
  for (const Item &item : items) {
    const fs::path part = work / item.asset;
    if (!Fetch(base + item.asset, part, 0, done, total) || HashFile(part) != item.sha) {
      EOT_WARN("[update] {} did not arrive whole", item.asset);
      g_state = EOT_UPDATE_FAILED;
      return;
    }
    done += item.size;
  }
  for (const Item &item : items) {
    const fs::path part = work / item.asset;
    bool ok;
    if (item.app) {
      ok = InstallApp(part, work);
    } else {
      const fs::path dst = ContentPath(item.key);
      fs::create_directories(dst.parent_path(), ec);
      fs::rename(part, dst, ec);
      if (ec)
        fs::copy_file(part, dst, fs::copy_options::overwrite_existing, ec);
      ok = !ec;
    }
    if (!ok) {
      EOT_WARN("[update] could not install {}", item.asset);
      g_state = EOT_UPDATE_FAILED;
      return;
    }
    EOT_INFO("[update] installed {}", item.asset);
  }
  g_percent = 100;
  g_state = EOT_UPDATE_READY;
}

}

void StartUpdateCheck(const fs::path &install_root, const fs::path &game) {
  int expected = EOT_UPDATE_IDLE;
  if (!g_state.compare_exchange_strong(expected, EOT_UPDATE_CHECKING))
    return;
  g_game = game;
  g_root = install_root.empty() ? game.parent_path() : install_root;
#if defined(_WIN32)
  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(ProgramDir(), ec))
    if (entry.path().extension() == ".old")
      fs::remove(entry.path(), ec);
#elif defined(__APPLE__)
  // The app the last update replaced.
  if (InAppBundle()) {
    std::error_code ec;
    fs::remove_all(ProgramDir().parent_path().parent_path().parent_path() / ".eot-update", ec);
  }
#endif
  if (!REXCVAR_GET(eot_update_check)) {
    g_state = EOT_UPDATE_CURRENT;
    return;
  }
  std::thread(Check).detach();
}

bool ContentPresent(std::string_view relative) {
  std::error_code ec;
  return fs::is_regular_file(g_game / fs::path(relative), ec);
}

}

extern "C" EOT_EXPORT void eot_update_poll(eot_update_info *out) {
  using namespace eot::platform;
  out->state = g_state.load();
  out->flags = g_flags.load();
  out->percent = g_percent.load();
  out->megabytes = g_megabytes.load();
}

extern "C" EOT_EXPORT void eot_update_accept() {
  using namespace eot::platform;
  int expected = EOT_UPDATE_AVAILABLE;
  if (g_state.compare_exchange_strong(expected, EOT_UPDATE_DOWNLOADING))
    std::thread(Download).detach();
}
