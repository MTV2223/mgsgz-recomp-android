// What the Fox renderer needs from its surroundings: settings, guest memory, and empty versions of
// the desktop menu and heads-up display. The app has its own quick menu and frame counter.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <fstream>
#include <map>
#include <mutex>
#include <rex/cvar.h>
#include <rex/kernel.h>
#include <rex/kernel/thread_state.h>
#include "native/hud.h"
#include "native/menu.h"
#include "fox.h"
#include <rex/gpu/title_renderer.h>
#include <rex/logging.h>

extern "C" {
void rex_ring_buffer_initialized(uint32_t, uint32_t);
void rex_skip_rendering_ib(uint32_t, uint32_t, const uint32_t*);
void rex_skip_rendering_draw(uint32_t, const uint32_t*, uint64_t, uint64_t, const uint32_t*, uint32_t);
void rex_skip_rendering_draw_info(uint32_t, uint32_t, uint32_t);
uint32_t rex_skip_rendering_fence(uint32_t, uint32_t, uint32_t);
void rex_skip_rendering_idle();
void rex_skip_rendering_swap(uint64_t);
void rex_memexport_queued(uint32_t, uint32_t);
void rex_memexport_written(uint32_t, uint32_t);
void rex_memory_copy_begin(uint32_t, uint32_t);
void rex_memory_copy_end(uint32_t, uint32_t);

// A shader's constants and textures, found by the SDK. Everything, until it is ready.
bool rex_shader_float_constant_bitmap(bool pixel, const uint32_t* ucode, uint32_t dwords, uint64_t out[4]) {
  if (auto find = rex::gpu::GetTitleRenderer().float_constants) return find(pixel, ucode, dwords, out);
  for (int i = 0; i < 4; ++i) out[i] = ~uint64_t(0);
  return false;
}
uint32_t rex_shader_texture_fetch_mask(bool pixel, const uint32_t* ucode, uint32_t dwords) {
  auto find = rex::gpu::GetTitleRenderer().texture_fetches;
  return find ? find(pixel, ucode, dwords) : ~0u;
}
}

REXCVAR_DECLARE(std::string, mgsv_native);
REXCVAR_DECLARE(int32_t, mgsv_native_coarse_shading);
REXCVAR_DEFINE_INT32(mgsv_fps_limit, 0, "");

namespace rex::cvar {
namespace {
std::map<std::string, Flag, std::less<>>& Flags() { static std::map<std::string, Flag, std::less<>> flags; return flags; }
}
FlagRegistrar::FlagRegistrar(const char* name, Flag flag) {
  if (const char* value = std::getenv((std::string("FOX_") + name).c_str())) flag.set(value);
  Flags().emplace(name, std::move(flag));
}
std::string GetFlagByName(std::string_view name) { auto it = Flags().find(name); return it == Flags().end() ? "" : it->second.get(); }
bool SetFlagByName(std::string_view name, std::string_view value) { auto it = Flags().find(name); return it != Flags().end() && it->second.set(value); }
void LoadFlags(const std::string& path) {
  std::ifstream in(path);
  for (std::string line; std::getline(in, line);)
    if (const auto at = line.find('='); at != std::string::npos && line[0] != '#') SetFlagByName(line.substr(0, at), line.substr(at + 1));
}
}  // namespace rex::cvar

namespace mgsv::native {
uint64_t* WrittenConstants();  // capture.cpp
void StartGpuTest();           // renderer.cpp
}
namespace fox {
static std::atomic<rex::kernel::GuestAddressSpace*> g_memory{nullptr};
rex::kernel::GuestAddressSpace* Memory() {
  if (auto* memory = g_memory.load(std::memory_order_acquire)) return memory;
  // The first call is on a thread of the title, as it makes its first shader.
  if (auto* thread = rex::kernel::ThreadState::Get()) {
    g_memory.store(thread->GetAddressSpace(), std::memory_order_release);
    return thread->GetAddressSpace();
  }
  return nullptr;
}
bool Requested() {
  const char* value = std::getenv("FOX_RENDERER");
  return value && *value == '1';
}
void SetFrameLimit(int frames) { REXCVAR_SET(mgsv_fps_limit, frames); }
void StartGpuTest() { mgsv::native::StartGpuTest(); }
void SetCoarseShading(int level) { REXCVAR_SET(mgsv_native_coarse_shading, level); }
void Prepare(const std::string& data) {
  const std::filesystem::path folder = std::filesystem::path(data) / "native";
  std::error_code error;
  std::filesystem::create_directories(folder / "logs", error);
  // Plume writes its errors to stderr, which Android drops.
  std::freopen((folder / "logs/plume.txt").c_str(), "w", stderr);
  std::setvbuf(stderr, nullptr, _IOLBF, 0);
  rex::cvar::LoadFlags((folder / "fox.ini").string());
  REXCVAR_SET(mgsv_native, "on");
  auto& t = rex::gpu::GetTitleRenderer();
  t.ring_buffer = &rex_ring_buffer_initialized;
  t.indirect_buffer = &rex_skip_rendering_ib;
  t.draw = [](uint32_t address, const uint32_t* registers, rex::u64 ps, rex::u64 vs, const uint32_t* ucode, uint32_t dwords) {
    rex_skip_rendering_draw(address, registers, ps, vs, ucode, dwords);
  };
  t.draw_info = &rex_skip_rendering_draw_info;
  t.fence = &rex_skip_rendering_fence;
  t.idle = &rex_skip_rendering_idle;
  t.swap = [](rex::u64 index) { rex_skip_rendering_swap(index); };
  t.memexport_queued = &rex_memexport_queued;
  t.memexport_written = &rex_memexport_written;
  t.memory_copy_begin = &rex_memory_copy_begin;
  t.memory_copy_end = &rex_memory_copy_end;
  t.written_constants = reinterpret_cast<rex::u64*>(mgsv::native::WrittenConstants());
  t.active = true;
}
}  // namespace fox

namespace mgsv::native::menu {
void OnEscape() {}
bool IsOpen() { return false; }
void OnMouseMove(float, float) {}
void OnMouseButton(int, bool) {}
void OnMouseWheel(float) {}
void OnKey(Key, bool) {}
void SetNotice(const std::string&, double) {}
void ToggleFullscreen() {}
void LoadSettings() {}
void TestSet(const std::string& name, const std::string& value) { rex::cvar::SetFlagByName(name, value); }
ImDrawData* Frame(uint32_t, uint32_t, uint32_t, double, uint32_t) { return nullptr; }
bool TakeFontAtlas(const uint8_t**, int*, int*) { return false; }
void SetFontTexture(uint32_t) {}
}  // namespace mgsv::native::menu
namespace mgsv::native::hud {
int Mode() { return 0; }
void OnFrame(double, double, uint32_t, uint32_t, uint32_t) {}
void OnGpuFrame(double) {}
void SetCaches(uint64_t, uint64_t, uint64_t, uint64_t, uint32_t) {}
void SetFenceCopies(uint64_t, uint32_t) {}
void Draw(ImDrawList*, float, float, float, bool) {}
}  // namespace mgsv::native::hud

namespace mgsv {
// Holds the title's swap for the frame rate limit of the quick menu.
void PaceSwap() {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next{};
  const int32_t limit = REXCVAR_GET(mgsv_fps_limit);
  if (limit <= 0) return;
  const auto period = std::chrono::nanoseconds(1000000000LL / limit);
  const auto now = Clock::now();
  if (now - next > period) { next = now + period; return; }
  std::this_thread::sleep_until(next);
  next += period;
}
}  // namespace mgsv

#if defined(__ANDROID__)
#include <jni.h>
#include "native/shader_compiler.h"
/** How many of the game's shaders are still to be translated. */
extern "C" JNIEXPORT jint JNICALL Java_com_mgshd_recomp_GameActivity_nativeShadersLeft(JNIEnv*, jclass) {
  return jint(mgsv::native::PendingShaders());
}
#endif
