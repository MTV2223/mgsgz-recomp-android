// mgsv - translates the game's shaders, in the background.
//
// The app has none of them. The game hands all to Direct3D as it starts: each is written to
// <data>/shader_cache/<name>.bin and translated by foxshade (shade/main.cpp: XenosRecomp -> HLSL -> DXC
// -> SPIR-V), a program of its own that FOX_SHADE names. The result stays in the SPIR-V folder, so only
// the first start takes longer. The backend retries missing shaders whenever CompileGeneration() moves.

#include "shader_compiler.h"
#include "backend.h"

#include "paths.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

REXCVAR_DEFINE_BOOL(mgsv_native_compile, std::getenv("FOX_SHADE") != nullptr, "MGSV",
                    "Translate shaders that have no SPIR-V yet in the background");
REXCVAR_DEFINE_BOOL(mgsv_native_save_missing_shaders, false, "MGSV",
                    "Without --mgsv_native_compile: still save shaders that have no SPIR-V to shader_cache/");
REXCVAR_DECLARE(std::string, mgsv_native_spirv_dir);

namespace mgsv::native {
namespace fs = std::filesystem;

namespace {

std::atomic<uint64_t> g_generation{0};
std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<std::string> g_queue;  // shader names ("ps_<HASH>")
std::unordered_set<std::string> g_seen;
std::unordered_set<std::string> g_present;  // .spv on disk: found at intake or compiled since
std::unordered_set<std::string> g_failed_names;
std::condition_variable g_done_cv;  // a compile finished (WaitForShader)
std::atomic<uint32_t> g_pending{0};  // in intake, queued or compiling
std::atomic<uint32_t> g_ok{0}, g_failed{0};
bool g_started = false;
// New shaders arrive on game threads (the D3D create hooks). The disk checks and the container
// write happen on an intake thread: on the busy USB disk each exists() / fopen took ~50 ms, on
// the game thread, while streaming in a new area created dozens of shaders.
struct Intake {
  std::string name;
  std::vector<uint8_t> container;
};
std::deque<Intake> g_intake;
std::condition_variable g_intake_cv;
bool g_intake_started = false;

fs::path SpirvDirPath() {
  const std::string& dir = REXCVAR_GET(mgsv_native_spirv_dir);
  return dir.empty() ? fs::path(DefaultSpirvDir()) : fs::path(dir);
}
// Next to the SPIR-V dir.
fs::path CacheDir() { return SpirvDirPath().parent_path() / "shader_cache"; }

// Versions of a shader that foxshade makes with it (see there): a folder of an older app may lack them.
// Tile classification (--mgsv_native_tile_penumbra_all, Backend::TileOverride). The game adds 64 (the
// penumbra flag) only when the 2x2 shadow-mask alphas differ; a 1/255 filtering difference from the
// Xbox flips it and the 16x16 tile takes the cheap lit/shadowed variant (blocky shadows). The variant
// always sets the flag, so every non-sky tile takes the full per-pixel path. The per-pixel sun draw also
// skips tiles whose largest sun visibility (oC0.z) is 0.05 or less, so it stays above that.
struct Variant {
  const char* shader;
  const char* suffix;
};
constexpr Variant kVariants[] = {{"ps_D258EBE32001470C", "_tiles2"}};

bool VariantsOnDisk(const std::string& name) {
  std::error_code ec;
  for (const Variant& v : kVariants) {
    if (name == v.shader && !fs::exists(SpirvDirPath() / (name + v.suffix + ".spv"), ec)) return false;
  }
  return true;
}

bool Compile(const std::string& name) {
  const std::string tool = std::getenv("FOX_SHADE");
  const fs::path cache = CacheDir(), bin = cache / (name + ".bin"), log = cache / (name + ".log");
  const std::string command = fmt::format("LD_LIBRARY_PATH='{}' nice -n 5 '{}' '{}' {} '{}' >'{}' 2>&1", fs::path(tool).parent_path().string(),
                                          tool, bin.string(), name, SpirvDirPath().string(), log.string());
  const int result = std::system(command.c_str());
  std::error_code ec;
  if (result == 0) {
    fs::remove(bin, ec), fs::remove(log, ec);
    return true;
  }
  std::ifstream file(log);
  std::string text(400, 0);
  file.read(text.data(), std::streamsize(text.size()));
  text.resize(size_t(file.gcount()));
  REXLOG_WARN("[native] foxshade ended with {:#x}: {}", result, text);
  return false;
}

void Worker() {
  for (;;) {
    std::string name;
    {
      std::unique_lock lock(g_mutex);
      g_cv.wait(lock, [] { return !g_queue.empty(); });
      name = std::move(g_queue.front());
      g_queue.pop_front();
    }
    const bool ok = Compile(name);
    // (before who waits goes on: KnownMissing must not answer from the folder as it was)
    if (ok) g_generation.fetch_add(1, std::memory_order_release);
    {
      std::lock_guard lock(g_mutex);
      (ok ? g_present : g_failed_names).insert(name);
      g_pending.fetch_sub(1, std::memory_order_relaxed);
    }
    g_done_cv.notify_all();
    if (ok) {
      uint32_t n = g_ok.fetch_add(1) + 1;
      if (n <= 5 || n % 50 == 0) REXLOG_INFO("[native] compiled {} new shaders (latest {})", n, name);
    } else {
      uint32_t n = g_failed.fetch_add(1) + 1;
      REXLOG_WARN("[native] shader {} failed to compile ({} failures); its draws stay skipped", name, n);
    }
  }
}

void Enqueue(const std::string& name) {
  std::lock_guard lock(g_mutex);
  if (!g_started) {
    g_started = true;
    // The first start translates all that the game has while draws wait for them: half the cores.
    int workers = std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 4);
    for (int i = 0; i < workers; i++) std::thread(Worker).detach();
  }
  g_queue.push_back(name);
  g_cv.notify_one();
}

}  // namespace

bool SpirvExists(const std::string& name) {
  std::error_code ec;
  return fs::exists(SpirvDirPath() / (name + ".spv"), ec);
}
bool ReadSpirv(const std::string& name, std::vector<uint8_t>* data) {
  std::ifstream f(SpirvDirPath() / (name + ".spv"), std::ios::binary);
  if (!f) return false;
  data->assign(std::istreambuf_iterator<char>(f), {});
  return !data->empty();
}
bool AddSpirv(const std::string& name, const std::vector<uint8_t>& data) {
  const fs::path out = SpirvDirPath() / (name + ".spv"), tmp = SpirvDirPath() / (name + ".spv.tmp");
  std::ofstream f(tmp, std::ios::binary);
  f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  f.close();
  std::error_code ec;
  if (!f) { fs::remove(tmp, ec); return false; }
  fs::rename(tmp, out, ec);
  if (ec) return false;
  Backend::SpirvAdded(name + ".spv", data);
  return true;
}

uint64_t CompileGeneration() { return g_generation.load(std::memory_order_acquire); }

uint32_t PendingShaders() { return g_pending.load(std::memory_order_relaxed); }

namespace {
std::unordered_set<std::string> g_missing_at_draw;  // g_mutex
}

void NoteMissingAtDraw(const std::string& name) {
  std::lock_guard lock(g_mutex);
  if (!g_present.count(name)) g_missing_at_draw.insert(name);
}

ShaderStats GetShaderStats() {
  ShaderStats s;
  std::lock_guard lock(g_mutex);
  s.created = uint32_t(g_seen.size());
  for (const auto& name : g_seen)
    if (g_present.count(name)) s.ready++;
  s.compiled_this_run = g_ok.load();
  s.pending = g_pending.load();
  std::error_code ec;
  s.can_compile = REXCVAR_GET(mgsv_native_compile);
  s.failed.assign(g_failed_names.begin(), g_failed_names.end());
  for (const auto& name : g_missing_at_draw)
    if (!g_present.count(name)) s.missing_at_draw.push_back(name);
  std::sort(s.failed.begin(), s.failed.end());
  std::sort(s.missing_at_draw.begin(), s.missing_at_draw.end());
  return s;
}

bool WaitForShader(const std::string& name, int timeout_ms) {
  std::unique_lock lock(g_mutex);
  if (g_present.count(name)) return true;
  if (!g_seen.count(name) || g_failed_names.count(name)) return false;
  // Queued behind others: compile it next.
  if (auto it = std::find(g_queue.begin(), g_queue.end(), name); it != g_queue.end() && it != g_queue.begin()) {
    g_queue.erase(it);
    g_queue.push_front(name);
  }
  const auto start = std::chrono::steady_clock::now();
  const bool done = g_done_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
    return g_present.count(name) || g_failed_names.count(name);
  });
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  static uint32_t logged = 0;
  if (ms > 50 && logged++ < 20) REXLOG_INFO("[native] waited {:.0f} ms for shader {} to compile", ms, name);
  return done && g_present.count(name);
}

bool ShaderOnDisk(const std::string& name) {
  std::lock_guard lock(g_mutex);
  return g_present.count(name) != 0;
}

static void IntakeWorker() {
  for (;;) {
    Intake item;
    {
      std::unique_lock lock(g_mutex);
      g_intake_cv.wait(lock, [] { return !g_intake.empty(); });
      item = std::move(g_intake.front());
      g_intake.pop_front();
    }
    std::error_code ec;
    // A fresh install starts with an empty (or no) SPIR-V dir: every shader is compiled here.
    fs::create_directories(SpirvDirPath(), ec);
    if (fs::exists(SpirvDirPath() / (item.name + ".spv"), ec) && VariantsOnDisk(item.name)) {
      {
        std::lock_guard lock(g_mutex);
        g_present.insert(item.name);
        g_pending.fetch_sub(1, std::memory_order_relaxed);
      }
      g_done_cv.notify_all();
      continue;
    }
    fs::create_directories(CacheDir(), ec);
    fs::path bin = CacheDir() / (item.name + ".bin");
    if (!fs::exists(bin, ec)) {
      if (FILE* f = std::fopen(bin.string().c_str(), "wb")) {
        std::fwrite(item.container.data(), 1, item.container.size(), f);
        std::fclose(f);
      }
    }
    if (REXCVAR_GET(mgsv_native_compile)) {
      Enqueue(item.name);
    } else {
      {
        std::lock_guard lock(g_mutex);
        g_failed_names.insert(item.name);  // saved for later, nothing to wait for
        g_pending.fetch_sub(1, std::memory_order_relaxed);
      }
      g_done_cv.notify_all();
    }
  }
}

void OnShaderCreated(const uint8_t* container, size_t size, uint64_t hash, bool pixel) {
  if (!REXCVAR_GET(mgsv_native_compile) && !REXCVAR_GET(mgsv_native_save_missing_shaders)) return;
  std::string name = fmt::format("{}_{:016X}", pixel ? "ps" : "vs", hash);
  std::lock_guard lock(g_mutex);
  if (!g_seen.insert(name).second) return;
  g_pending.fetch_add(1, std::memory_order_relaxed);
  if (!g_intake_started) {
    g_intake_started = true;
    std::thread(IntakeWorker).detach();
  }
  g_intake.push_back({std::move(name), std::vector<uint8_t>(container, container + size)});
  g_intake_cv.notify_one();
}

}  // namespace mgsv::native
