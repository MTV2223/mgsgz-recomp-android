// Host-side fixes for Ground Zeroes (Xbox 360, title 4B4E085C, version 0.0.0.15).
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <cerrno>
#include <sys/mman.h>
#include <unistd.h>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "generated/mgsgz/mgsgz_funcs.h"
#include "fox.h"
#include "gyro.h"
#include "pad.h"
#include "pause.h"
#include "threads.h"

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// XInputGetState. Adds the touch controls, and holds the game while the quick menu is open.
REX_EXTERN(__imp__sub_82E149C8);
REX_HOOK_RAW(sub_82E149C8) {
  const u32 user = ctx.r3.u32, state = ctx.r4.u32;
  if (user == 0) {
    game_pause::Wait();
    static int applied = -1, shading = 0;
    if (const int level = game_pause::Shading(); level != shading) {
      shading = level;
      REXLOG_INFO("Shading: {}", level);
      fox::SetCoarseShading(level);
    }
    if (game_pause::TakeGpuTest()) fox::StartGpuTest();
    // The engine is made for at most 60.
    if (const int choice = game_pause::FrameLimit(), limit = choice > 0 ? choice : 60; limit != applied) {
      applied = limit;
      REXLOG_INFO("Frame rate limit: {}", limit);
      fox::SetFrameLimit(limit);
      // The native renderer's own limiter paces the frames. With the console's 60 Hz vertical blank
      // the game waits for every second one: never above 30, and 50 ms for a frame of 34.
      if (fox::Requested() && !std::getenv("FOX_TEST_VSYNC") && !REX_SETTINGS().SetText("gpu.vsync", "false")) {
        REXLOG_WARN("The vertical blank could not be set free");
      }
      if (!REX_SETTINGS().SetText("gpu.vulkan.frame_rate_limit", std::to_string(limit))) {
        REXLOG_WARN("The frame rate limit could not be set");
      }
    }
  }
  __imp__sub_82E149C8(ctx, base);
  if (user == 0 && ctx.r3.u32 == 0) {
    pad::Apply(base + state, 0, 0xFFFF, true, true);
  }
}

// The time step of a frame in the engine's variable mode (Ground Zeroes always uses it, set to 60 FPS).
// The original measures in vertical blanks. With those set free (above) the game ran 7 to 13% too
// fast, so this gives the time that has passed, evened out, with nothing lost in the sum.
REX_EXTERN(__imp__sub_82204698);
REX_HOOK_RAW(sub_82204698) {
  __imp__sub_82204698(ctx, base);
  static const bool real_time = fox::Requested() && !std::getenv("FOX_TEST_VSYNC");
  if (!real_time) return;
  static Clock::time_point last{};
  static double average = 0, owed = 0;
  const auto now = Clock::now();
  if (last == Clock::time_point{}) {
    last = now;
    return;
  }
  const double passed = std::clamp(std::chrono::duration<double>(now - last).count(), 0.001, 0.25);
  last = now;
  average = std::abs(passed - average) > average / 2 ? passed : average * 0.8 + passed * 0.2;
  const double step = std::max(average + owed * 0.1, average / 2);
  owed += passed - step;
  ctx.f1.f64 = static_cast<float>(step);
}

// The end of a frame in the engine: it sleeps until the next multiple of its period (16.68 ms, at +0 of
// the state that r3 + 12 points to, in clock ticks), like a display's. Frames of 17 to 20 ms then took
// 16.7 and 33.4 in turn: exactly 40 FPS in the menu, whatever the limit. With a period of about a
// millisecond the frame ends when its work does, and our limiter paces it. The step comes from above.
REX_EXTERN(__imp__sub_82204D68);
REX_HOOK_RAW(sub_82204D68) {
  static const bool fine = fox::Requested() && !std::getenv("FOX_TEST_VSYNC") && !std::getenv("FOX_TEST_ENGINE_GRID");
  const u32 state = REX_LOAD_U32(ctx.r3.u32 + 12);
  const u64 period = fine && state ? REX_LOAD_U64(state) : 0;
  if (period < 100000) {  // (not the 50 MHz period that this expects)
    __imp__sub_82204D68(ctx, base);
    return;
  }
  REX_STORE_U64(state, period / 16);
  __imp__sub_82204D68(ctx, base);
  REX_STORE_U64(state, period);
  REX_STORE_U64(state + 48, period);
}

// The engine's frame timer, once a frame on the main thread. r3: the timer. +0x5C its mode (1: a fixed
// time step), +0x60 the seconds per frame, +0x74 the step of this frame.
REX_EXTERN(__imp__sub_82205100);
REX_HOOK_RAW(sub_82205100) {
  const u32 timer = ctx.r3.u32;
  __imp__sub_82205100(ctx, base);
  threads::FrameEnded();
  static Clock::time_point since = Clock::now();
  static int frames = 0;
  static double stepped = 0;
  const auto word = [&](u32 at) {
    const uint8_t* p = base + at;
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
  };
  const auto f32_at = [&](u32 at) { return std::bit_cast<float>(word(at)); };
  stepped += f32_at(timer + 0x74);
  if (++frames == 300) {
    const double real = std::chrono::duration<double>(Clock::now() - since).count();
    REXLOG_INFO("Engine timer: mode {}, {:.2f} ms a frame set, 300 frames took {:.2f} s, the game went on by {:.2f} s",
                word(timer + 0x5C), f32_at(timer + 0x60) * 1000, real, stepped);
    since = Clock::now(), frames = 0, stepped = 0;
  }
}

// "Draw distance" in the pause menu. Every kind of thing (ModelDescription's drawRejectionLevel, at +0x1A9
// of its render data) has a step n, and sub_830AC230 drops it beyond 2^n times about 8.6 m: small bushes,
// grass and signs have n = 2 and appeared, complete, at 34 m. The powers of two come from a table that
// nothing else reads. Steps 0 to 2, 3 and 4 get longer; the rest would double the number of draws and is
// far away as it is. Draws at the start of the mission: +12%, +25%, +45% (at all steps x2: +100%).
constexpr u32 kRejectionTable = 0x8212AC70;
constexpr float kNearSteps[] = {1, 1.6f, 2.2f, 3}, kStep3[] = {1, 1.3f, 1.6f, 2}, kStep4[] = {1, 1.1f, 1.25f, 1.5f};
// The camera's sizes on the screen that the engine compares with its detail levels.
constexpr float kModelDetail[] = {1, 1, 1.1f, 1.25f}, kSmallDistance[] = {1, 1.5f, 2, 3};
static int DistanceLevel() {
  static const char* const test = std::getenv("FOX_TEST_DISTANCE");
  if (!test) return std::clamp(game_pause::DrawDistance(), 0, 3);
  static std::atomic<int> calls{0}, level{0};  // the number in that file
  if (calls++ % 50 == 0) {
    if (FILE* file = std::fopen(test, "r")) {
      int value = 0;
      if (std::fscanf(file, "%d", &value) == 1) level = std::clamp(value, 0, 3);
      std::fclose(file);
    }
  }
  return level;
}

static void SetRejectionTable(u8* base, int level) {
  static bool failed = false;
  if (failed) return;
  // The game's constants are read-only.
  const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE)), first = reinterpret_cast<uintptr_t>(base + kRejectionTable),
                  from = first & ~(page - 1), to = (first + 5 * 4 + page - 1) & ~(page - 1);
  if (mprotect(reinterpret_cast<void*>(from), to - from, PROT_READ | PROT_WRITE) != 0) {
    REXLOG_ERROR("Draw distance: the table stays as it is ({})", std::strerror(errno));
    failed = true;
    return;
  }
  for (u32 n = 0; n < 5; n++) {
    const float by = n < 3 ? kNearSteps[level] : n == 3 ? kStep3[level] : kStep4[level];
    REX_STORE_U32(kRejectionTable + 4 * n, std::bit_cast<u32>(float(1 << n) * by));
  }
}

// At +0x534 the size of models for their detail, at +0x530 and +0x53C those of decals and other small
// things, and at +0x538 one that only a helper reads.
REX_EXTERN(__imp__sub_8301B320);
REX_HOOK_RAW(sub_8301B320) {
  const u32 camera = ctx.r3.u32;
  __imp__sub_8301B320(ctx, base);
  const int level = DistanceLevel();
  static std::atomic<int> logged{-1};
  if (logged.exchange(level) != level) {
    REXLOG_INFO("Draw distance: {}", level);
    SetRejectionTable(base, level);
  }
  if (!level) return;
  const auto scale = [&](u32 at, float by) {
    REX_STORE_U32(at, std::bit_cast<u32>(std::bit_cast<float>(u32(REX_LOAD_U32(at))) * by));
  };
  scale(camera + 0x530, kSmallDistance[level]);
  scale(camera + 0x534, kModelDetail[level]);
  scale(camera + 0x538, kSmallDistance[level]);
  scale(camera + 0x53C, kSmallDistance[level]);
}

// The engine's five job threads (the main one too) ask for work without a pause while they have
// none, through this wrapper of NtYieldExecution. It returns whether another thread ran.
REX_EXTERN(__imp__sub_82E13128);
REX_HOOK_RAW(sub_82E13128) {
  __imp__sub_82E13128(ctx, base);
  // Holding only the thread that reads the pad and the sound let the game run on unseen.
  game_pause::Wait();
  threads::IdleWait();
}

// XAudio's render callback, the same as Peace Walker's. The console asks for a block every 5.33 ms.
// Android asks for several at once, and then the sound decoder has no time in between: the game
// drops sounds that are not decoded yet, and shots are made of clips of a tenth of a second.
static std::mutex g_audio_lock;
static std::unordered_map<u32, Clock::time_point> g_audio_due;

REX_EXTERN(__imp__sub_8241D478);
REX_HOOK_RAW(sub_8241D478) {
  const u32 client = ctx.r3.u32;
  game_pause::Wait();
  Clock::time_point due;
  {
    std::lock_guard guard(g_audio_lock);
    auto& next = g_audio_due[client];
    next = std::max(next + 5ms, Clock::now() - 5ms);
    due = next;
  }
  std::this_thread::sleep_until(due);
  __imp__sub_8241D478(ctx, base);
}


// Gyro aiming: the stick's step of the player's cameras. Those that aim, over the shoulder, in first
// person and with the binoculars, have flag 2 at +1844, the one that follows the player has not.
// Pitch (down is positive) is at +1656 and yaw at +1660, in radians. The limits of the pose come
// after the stick within this step, so the gyro goes in before it.
REX_EXTERN(__imp__sub_8298E9F8);
REX_HOOK_RAW(sub_8298E9F8) {
  const u32 camera = ctx.r3.u32;
  const auto load = [&](u32 offset) {
    return std::bit_cast<float>(REX_LOAD_U32(camera + offset));
  };
  const auto store = [&](u32 offset, float value) {
    REX_STORE_U32(camera + offset, std::bit_cast<u32>(value));
  };
  constexpr u32 kAims = 2;
  // The iDroid is held up in front of the same camera as the binoculars. Each pose adds the name of
  // its settings to a hash table in the camera, searched here as the game does in sub_82261FB0.
  constexpr u32 kIDroid = 0x834BF1B8;  // the name "SubjectiveCameraMBTerminalAdjust"
  const auto shows_idroid = [&] {
    const u32 table = camera + 1232, slots = 2 * REX_LOAD_U32(table + 4);
    if (slots == 0) {
      return false;
    }
    const u64 name = REX_LOAD_U64(kIDroid);
    const u32 nodes = REX_LOAD_U32(table + 32);
    i32 node = REX_LOAD_U32(REX_LOAD_U32(table + 24) + 4 * u32(name % slots));
    for (u32 steps = 0; node >= 0 && steps < slots; ++steps) {
      const u32 at = nodes + 32 * u32(node);
      if (((REX_LOAD_U64(at) ^ name) << 16) == 0) {  // a name is 48 bits
        return true;
      }
      node = REX_LOAD_U32(at + 24);
    }
    return false;
  };
  const bool aims = (REX_LOAD_U32(camera + 1844) & kAims) && !shows_idroid();
  const gyro::Turn turn = aims ? gyro::Take() : gyro::Turn{};
  if (turn.yaw != 0 || turn.pitch != 0) {
    // The stick's top speed, a quarter turn a second, which the game divides by the zoom.
    constexpr float kTopSpeed = 1.5707964f;
    // At most an eighth of a turn at once, so that a jerk cannot wrap around the limits.
    constexpr float kMost = 0.7853982f;
    const float speed = load(1112);
    const float scale = speed > 0 && speed < kTopSpeed ? speed / kTopSpeed : 1;
    store(1656, load(1656) - std::clamp(turn.pitch * scale, -kMost, kMost));
    store(1660, load(1660) + std::clamp(turn.yaw * scale, -kMost, kMost));
  }
  __imp__sub_8298E9F8(ctx, base);
}
