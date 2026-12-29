// Host-side fixes for Ground Zeroes (Xbox 360, title 4B4E085C, version 0.0.0.15).
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "generated/mgsgz/mgsgz_funcs.h"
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
    static int applied = 0;
    if (const int limit = game_pause::FrameLimit(); limit != applied) {
      applied = limit;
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
  const gyro::Turn turn = REX_LOAD_U32(camera + 1844) & kAims ? gyro::Take() : gyro::Turn{};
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
