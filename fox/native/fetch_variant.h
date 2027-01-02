// Direct3D rewrites a vertex shader's fetch instructions for each vertex declaration. vs_<hash>_any.spv
// is the game's shader with that block driven by specialization constants (id 100 + register, a byte
// per component: input location * 4 + component, F0 = 0, F1 = 1, FF = unchanged; tools/gen_any.py).
// Writing a variant's values as the constants' defaults makes the variant's SPIR-V without a compiler.
#pragma once
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

namespace mgsv::native::fetch_variant {

struct Fetch { uint32_t address, location; };  // in the order the shader runs them

// `word(i)`: microcode dword i in host order. False when a fetch is not of the plain kind.
template <class W>
bool Constants(const std::vector<Fetch>& fetches, uint32_t words, W word, std::map<uint32_t, uint32_t>* out) {
  for (const auto& f : fetches) {
    if (3 * f.address + 2 >= words) return false;
    const uint32_t w0 = word(3 * f.address), w1 = word(3 * f.address + 1);
    const uint32_t dst = (w0 >> 12) & 63;
    if (w1 >> 31) return false;  // predicated
    for (uint32_t c = 0; c < 4; c++) {
      const uint32_t s = (w1 >> (3 * c)) & 7;
      if (s == 7) continue;  // keeps the register's component
      uint32_t v;
      if (s < 4) {
        if (f.location > 58) return false;
        v = f.location * 4 + s;
      } else if (s == 4 || s == 5) {
        v = 0xF0 + (s - 4);
      } else {
        continue;
      }
      auto& k = out->try_emplace(dst, ~0u).first->second;
      k = (k & ~(0xFFu << (8 * c))) | (v << (8 * c));
    }
  }
  return true;
}

// Sets the constants in the module. False when it lacks one of them (or is not such a module).
inline bool Patch(std::vector<uint8_t>& spirv, const std::map<uint32_t, uint32_t>& constants) {
  if (spirv.size() < 20 || spirv.size() % 4) return false;
  auto* w = reinterpret_cast<uint32_t*>(spirv.data());
  const size_t n = spirv.size() / 4;
  std::unordered_map<uint32_t, uint32_t> registers;  // id -> register
  size_t found = 0;
  for (size_t i = 5; i < n;) {
    const uint32_t count = w[i] >> 16, op = w[i] & 0xFFFF;
    if (!count || i + count > n || op == 54) break;                             // OpFunction
    if (op == 71 && count == 4 && w[i + 2] == 1 && w[i + 3] >= 100 && w[i + 3] < 164)  // OpDecorate SpecId
      registers[w[i + 1]] = w[i + 3] - 100;
    if (op == 50 && count == 4) {                                               // OpSpecConstant
      if (auto r = registers.find(w[i + 2]); r != registers.end()) {
        auto k = constants.find(r->second);
        w[i + 3] = k == constants.end() ? ~0u : k->second;
        found += k != constants.end();
      }
    }
    i += count;
  }
  return !registers.empty() && found == constants.size();
}

}  // namespace mgsv::native::fetch_variant
