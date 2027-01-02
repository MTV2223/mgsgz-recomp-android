// PC test only (FOX_TEST_PROFILE=1): samples a thread each millisecond of its own CPU time.
#pragma once
#if defined(__linux__) && !defined(__ANDROID__)
#include <execinfo.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
namespace mgsv::native::profiler {
inline constexpr int kDepth = 14, kSamples = 60000;
inline void* g_stack[kSamples][kDepth];
inline std::atomic<int> g_count{0};
inline void OnTimer(int, siginfo_t*, void*) {
  const int i = g_count.fetch_add(1);
  if (i < kSamples) backtrace(g_stack[i], kDepth);
}
inline void Start() {
  static const bool on = std::getenv("FOX_TEST_PROFILE") != nullptr;
  thread_local bool started = false;
  if (!on || started) return;
  started = true;
  void* prime[4];
  backtrace(prime, 4);
  struct sigaction a {};
  a.sa_sigaction = OnTimer, a.sa_flags = SA_SIGINFO | SA_RESTART;
  sigaction(SIGPROF, &a, nullptr);
  sigevent e{};
  e.sigev_notify = SIGEV_THREAD_ID, e.sigev_signo = SIGPROF;
  e._sigev_un._tid = pid_t(syscall(SYS_gettid));
  timer_t t;
  if (timer_create(CLOCK_THREAD_CPUTIME_ID, &e, &t) == 0) {
    itimerspec s{{0, 1000000}, {0, 1000000}};
    timer_settime(t, 0, &s, nullptr);
  }
}
}  // namespace mgsv::native::profiler
#else
namespace mgsv::native::profiler {
inline void Start() {}
}
#endif
