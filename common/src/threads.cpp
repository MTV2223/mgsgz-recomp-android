#include "threads.h"

#include <dirent.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/types.h>

namespace threads {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

/** The highest clock of each core in kHz. Empty when unknown. */
const std::vector<long>& CoreClocks() {
  static const std::vector<long> clocks = [] {
    std::vector<long> found;
#if defined(__ANDROID__)
    for (int core = 0; core < 16; ++core) {
      const std::string path =
          "/sys/devices/system/cpu/cpu" + std::to_string(core) + "/cpufreq/cpuinfo_max_freq";
      FILE* file = std::fopen(path.c_str(), "re");
      if (!file) {
        break;
      }
      long clock = 0;
      if (std::fscanf(file, "%ld", &clock) != 1) {
        clock = 0;
      }
      std::fclose(file);
      found.push_back(clock);
    }
#endif
    return found;
  }();
  return clocks;
}

/** Allows only the cores of the fastest kind, or all but those of the slowest kind. */
void Restrict(int thread, bool fastest_only) {
  const auto& clocks = CoreClocks();
  if (clocks.empty()) {
    return;
  }
  const auto [slowest, fastest] = std::ranges::minmax(clocks);
  if (slowest == fastest) {
    return;
  }
  cpu_set_t cores;
  CPU_ZERO(&cores);
  for (size_t core = 0; core < clocks.size(); ++core) {
    if (fastest_only ? clocks[core] == fastest : clocks[core] != slowest) {
      CPU_SET(core, &cores);
    }
  }
  sched_setaffinity(thread, sizeof(cores), &cores);
}

constexpr int kCommandThreadNice = -4;

// The engine's job threads, the main one among them, were ready to run without a core for 6 to 8 ms of
// each 25 ms frame on the RP6, with five fast cores 70% busy. With this priority for them and for the
// native renderer's record thread: 25.8 ms instead of 27.4, and 5% of the frames over 33 ms instead of
// 10%. A core of its own for each was worse (28.6 ms, 23%). Measured in turns of 4 s over 7 minutes.
constexpr int kFrameThreadNice = -7;  // also marks the threads that got it from here
std::mutex g_jobs_lock;
std::vector<int> g_jobs;  // in the order they first asked for work

int g_record = 0;  // the native renderer's

bool IsJob(int thread) {
  std::lock_guard lock(g_jobs_lock);
  return std::ranges::find(g_jobs, thread) != g_jobs.end();
}

// With "Furthest" on the RP6 (v0.34) each job thread still waited 5 to 6 ms of a 22 ms frame for a core: about
// 89 ms of work on five fast cores, and three slow ones with little to do. The record thread is a frame
// behind the game and has time left when the game is the slow part, and its two helpers only take chunks
// that it would record itself otherwise. Four ways to place these three take turns for a while, the best
// one stays, and every few minutes they are compared again.
enum Way { kAsBefore, kHelpersAnywhere, kRecordLater, kBoth, kWays };
constexpr const char* kWayNames[] = {"as before", "helpers on any core", "record thread later", "both"};
std::atomic<int> g_way{kAsBefore};
std::vector<int> g_helpers;  // the native renderer's mgsv-rec1, mgsv-rec2 (the background thread only)

bool IsFrameThread(int thread) { return thread == g_record || IsJob(thread); }

void RaiseFrameThreads() {
  std::vector<int> threads;
  {
    std::lock_guard lock(g_jobs_lock);
    threads = g_jobs;
  }
  for (const int thread : threads) setpriority(PRIO_PROCESS, static_cast<id_t>(thread), kFrameThreadNice);
}

void PlaceRenderer(int way) {
  const auto& clocks = CoreClocks();
  if (clocks.empty()) return;
  const long slowest = *std::ranges::min_element(clocks);
  const bool later = way == kRecordLater || way == kBoth, anywhere = way == kHelpersAnywhere || way == kBoth;
  if (g_record) setpriority(PRIO_PROCESS, static_cast<id_t>(g_record), later ? -2 : kFrameThreadNice);
  cpu_set_t cores;
  CPU_ZERO(&cores);
  for (size_t core = 0; core < clocks.size(); ++core)
    if (anywhere || clocks[core] != slowest) CPU_SET(core, &cores);
  for (const int helper : g_helpers) {
    setpriority(PRIO_PROCESS, static_cast<id_t>(helper), anywhere ? 4 : 0);
    sched_setaffinity(helper, sizeof(cores), &cores);
  }
}

/**
 * Threads that the command thread creates, such as those that build pipelines, inherit its core and
 * priority. All of them on that one core made loading slow. This gives them all
 * but the slow cores.
 */
void ReleaseHeirs(int command_thread) {
  const auto& clocks = CoreClocks();
  if (clocks.empty()) {
    return;
  }
  const auto [slowest, fastest] = std::ranges::minmax(clocks);
  // The picture waits for the pipelines they build, and a slow core takes 3 times as long.
  cpu_set_t others;
  CPU_ZERO(&others);
  for (size_t core = 0; core < clocks.size(); ++core) {
    if (clocks[core] != slowest) {
      CPU_SET(core, &others);
    }
  }
  DIR* folder = opendir("/proc/self/task");
  if (!folder || CPU_COUNT(&others) == 0) {
    if (folder) {
      closedir(folder);
    }
    return;
  }
  while (const dirent* entry = readdir(folder)) {
    const int thread = std::atoi(entry->d_name);
    cpu_set_t cores;
    CPU_ZERO(&cores);
    if (thread <= 0 || thread == command_thread || IsJob(thread) ||
        sched_getaffinity(thread, sizeof(cores), &cores) != 0) {
      continue;
    }
    const int nice = getpriority(PRIO_PROCESS, static_cast<id_t>(thread));
    if (nice == kFrameThreadNice && !IsFrameThread(thread)) {  // made by one of those threads
      setpriority(PRIO_PROCESS, static_cast<id_t>(thread), 0);
    }
    if (CPU_COUNT(&cores) == 1) {
      sched_setaffinity(thread, sizeof(others), &others);
    }
    bool only_fastest = true;
    for (size_t core = 0; core < clocks.size(); ++core) {
      only_fastest = only_fastest && (!CPU_ISSET(core, &cores) || clocks[core] == fastest);
    }
    if (only_fastest) {
      sched_setaffinity(thread, sizeof(others), &others);
      setpriority(PRIO_PROCESS, static_cast<id_t>(thread), 0);
    }
  }
  closedir(folder);
}

/** The id of the thread with this start of its name, or 0. */
int FindThread(const std::string& name) {
  DIR* folder = opendir("/proc/self/task");
  if (!folder) {
    return 0;
  }
  int found = 0;
  while (const dirent* entry = readdir(folder)) {
    char text[32] = {};
    if (FILE* file =
            std::fopen(("/proc/self/task/" + std::string(entry->d_name) + "/comm").c_str(), "re")) {
      if (std::fgets(text, sizeof(text), file) && std::string(text).starts_with(name)) {
        found = std::atoi(entry->d_name);
      }
      std::fclose(file);
    }
    if (found) {
      break;
    }
  }
  closedir(folder);
  return found;
}

}  // namespace

void UseFastCores() { Restrict(0, false); }

void FavorCommandThread() {
  std::thread([] {
    int thread = 0;
    for (int i = 0; i < 300 && !thread; ++i) {
      std::this_thread::sleep_for(200ms);
      thread = FindThread("GPU Commands");
    }
    if (!thread) {
      return;
    }
    setpriority(PRIO_PROCESS, static_cast<id_t>(thread), kCommandThreadNice);
    // Android may move threads when the app comes back to the front, so this repeats.
    int placed = -1;
    for (int i = 0;; ++i) {
      if (!g_record) {
        g_record = FindThread("mgsv-record");
      }
      if (g_record && g_helpers.size() < 2 && i % 4 == 0) {
        g_helpers.clear();
        for (const char* name : {"mgsv-rec1", "mgsv-rec2"})
          if (const int helper = FindThread(name)) g_helpers.push_back(helper);
      }
      if (i % 10 == 0) {
        Restrict(thread, true);
        RaiseFrameThreads();
      }
      if (const int way = g_way; i % 10 == 0 || way != placed) {
        PlaceRenderer(way);
        placed = way;
      }
      ReleaseHeirs(thread);
      std::this_thread::sleep_for(500ms);
    }
  }).detach();
}

void IdleWait() {
  thread_local Clock::time_point idle_since, last;
  thread_local bool placed = false;
  if (!placed) {
    placed = true;
    {
      std::lock_guard lock(g_jobs_lock);
      g_jobs.push_back(gettid());
    }
    prctl(PR_SET_TIMERSLACK, 5000);
    UseFastCores();
  }
  const auto now = Clock::now();
  if (now - last > 20us) {  // it did some work since the last call
    idle_since = now;
  }
  if (const auto idle = now - idle_since; idle < 30us) {
    std::this_thread::yield();
  } else {
    std::this_thread::sleep_for(idle < 2ms ? 80us : 250us);
  }
  last = Clock::now();
}

void FrameEnded() {
  // On the Retroid Pocket 6 none of the ways was better than the first: only to try another device.
  static const bool tune = std::getenv("MGS2_TUNE_THREADS") != nullptr;
  if (!tune) return;
  constexpr auto kTurn = 3000ms, kSettle = 700ms;  // (the other thread looks every 500 ms)
  constexpr auto kHold = 180s;
  constexpr int kRounds = 6;
  struct Result {
    u64 frames = 0, slow = 0;
    double ms = 0;
  };
  static Result results[kWays], turn_result;
  static Clock::time_point last{}, turn{}, held{};
  static int turns = 0, best = kAsBefore;
  static bool holding = false;
  const auto now = Clock::now();
  if (last == Clock::time_point{}) {
    last = turn = now;
    return;
  }
  const double ms = std::chrono::duration<double, std::milli>(now - last).count();
  last = now;
  if (holding) {
    if (now - held < kHold) return;
    holding = false, turns = 0, turn = now, turn_result = {};
    for (auto& result : results) result = {};
    g_way = kAsBefore;
    return;
  }
  if (now - turn > kSettle && ms < 100) {  // (not loading or a pause)
    ++turn_result.frames;
    turn_result.slow += ms > 33.4;
    turn_result.ms += ms;
  }
  if (now - turn < kTurn) return;
  turn = now;
  const bool first_of_round = turns % kWays == 0;
  static Result round[kWays];
  if (first_of_round)
    for (auto& result : round) result = {};
  round[g_way] = std::exchange(turn_result, {});
  ++turns;
  g_way = (g_way + 1) % kWays;
  if (turns % kWays) return;
  // (a round at the frame limit, in a menu or while loading says nothing)
  double slowest = 0;
  bool whole = true;
  for (const auto& result : round) {
    whole = whole && result.frames > 20;
    if (result.frames) slowest = std::max(slowest, result.ms / result.frames);
  }
  if (!whole || slowest < 17.5) {
    turns -= kWays;
    return;
  }
  for (int way = 0; way < kWays; ++way) {
    results[way].frames += round[way].frames, results[way].slow += round[way].slow, results[way].ms += round[way].ms;
  }
  if (turns < kRounds * kWays) return;
  std::string text;
  const auto mean = [&](int way) { return results[way].ms / results[way].frames; };
  best = kAsBefore;
  for (int way = 0; way < kWays; ++way) {
    char part[128];
    std::snprintf(part, sizeof(part), " | %s: %.2f ms (%.1f fps), %.1f%% over 33 ms", kWayNames[way], mean(way), 1000 / mean(way),
                  100.0 * results[way].slow / results[way].frames);
    text += part;
    if (mean(way) < mean(best) && mean(way) < 0.985 * mean(kAsBefore)) best = way;
  }
  REXLOG_INFO("Thread places{} -> {}", text, kWayNames[best]);
  g_way = best;
  holding = true, held = now;
}

}  // namespace threads
