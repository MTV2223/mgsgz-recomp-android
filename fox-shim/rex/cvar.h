// The settings of the Fox renderer, with the names of ReXGlue 0.10's cvars, on their own registry.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
namespace rex::cvar {
enum class Lifecycle { kHotReload, kInitOnly, kRequiresRestart };
struct Flag {
  std::function<bool(std::string_view)> set;
  std::function<std::string()> get;
};
struct FlagRegistrar {
  FlagRegistrar(const char* name, Flag flag);
  template <class A, class B> FlagRegistrar& range(A, B) { return *this; }
  FlagRegistrar& lifecycle(Lifecycle) { return *this; }
  template <class T> FlagRegistrar& allowed(T&&) { return *this; }
};
std::string GetFlagByName(std::string_view name);
bool SetFlagByName(std::string_view name, std::string_view value);
// Lines of name=value. Also reads the environment variables FOX_<name>.
void LoadFlags(const std::string& path);
template <class T> bool Parse(std::string_view v, T& out) {
  const std::string s(v);
  if constexpr (std::is_same_v<T, bool>) { out = s == "true" || s == "1"; return out || s == "false" || s == "0"; }
  else if constexpr (std::is_same_v<T, std::string>) { out = s; return true; }
  else {
    char* e = nullptr;
    if constexpr (std::is_floating_point_v<T>) { const double d = std::strtod(s.c_str(), &e); if (e == s.c_str()) return false; out = T(d); }
    else { const long long d = std::strtoll(s.c_str(), &e, 0); if (e == s.c_str()) return false; out = T(d); }
    return true;
  }
}
template <class T> std::string Print(const T& v) {
  if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
  else if constexpr (std::is_same_v<T, std::string>) return v;
  else return std::to_string(v);
}
}  // namespace rex::cvar
#define REXCVAR_DECLARE(type, name) type& FLAGS_##name##_storage_()
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#define REXCVAR_SET(name, value) (FLAGS_##name##_storage_() = (value))
#define FOX_CVAR_DEFINE(type, name, value)                                                       \
  type& FLAGS_##name##_storage_() { static type v = value; return v; }                           \
  [[maybe_unused]] static ::rex::cvar::FlagRegistrar fox_cvar_##name = ::rex::cvar::FlagRegistrar(#name, {                        \
      [](std::string_view s) { return ::rex::cvar::Parse<type>(s, FLAGS_##name##_storage_()); }, \
      [] { return ::rex::cvar::Print<type>(FLAGS_##name##_storage_()); }})
#define REXCVAR_DEFINE_BOOL(name, value, category, ...) FOX_CVAR_DEFINE(bool, name, value)
#define REXCVAR_DEFINE_INT32(name, value, category, ...) FOX_CVAR_DEFINE(int32_t, name, value)
#define REXCVAR_DEFINE_DOUBLE(name, value, category, ...) FOX_CVAR_DEFINE(double, name, value)
#define REXCVAR_DEFINE_STRING(name, value, category, ...) FOX_CVAR_DEFINE(std::string, name, value)
