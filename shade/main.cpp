// foxshade <container> <name> <spirv folder> [variant]: one of the game's shaders, as the game hands it
// to Direct3D, becomes SPIR-V for the native renderer. Runs on the player's device: the app has no
// shaders of the game, only this translator (XenosRecomp and DXC).
//
//   container -> HLSL (XenosRecomp) -> constants in uniform buffers -> SPIR-V (DXC)
//
// A vertex shader gets a second version, <name>_any, whose vertex fetches come from specialization
// constants: fetch_variant.h makes those that Direct3D patches for a vertex declaration from it. It is not
// made for such a variant itself. ps_D258EBE32001470C gets a second version with two lines changed.
#include "shader.h"
#include "shader_recompiler.h"
#include "adreno_shader_fix.h"
#include "common_header.h"

#include <array>
#include <dlfcn.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;
using std::string;

static const std::regex kRead(
    R"(\s*r(\d+)\.([xyzw]+) = (?:tfetchTexcoord\(g_SwappedTexcoords, )?(i(?:Position|Normal|Tangent|Binormal|TexCoord|Color|BlendWeight|BlendIndices)\d+)(?:, \d+\))?\.([xyzw]+);)");
static const std::regex kSet(R"(\s*r(\d+)\.([xyzw]) = ([01])\.0;)");

/** The vertex read block driven by constants 100 + register. One byte per component: location * 4 +
 *  component, F0 = 0.0, F1 = 1.0, FF = unchanged. Empty if the shader has no such block. */
static string AnyFetch(const string& s) {
  const size_t at = s.rfind("void main(");
  if (at == string::npos) return {};
  const string head = s.substr(0, at), body = s.substr(at);
  if (body.find("vfetchIndirect(") != string::npos) return {};
  std::vector<string> lines;
  for (size_t from = 0;;) {
    const size_t to = body.find('\n', from);
    lines.push_back(body.substr(from, to == string::npos ? to : to - from));
    if (to == string::npos) break;
    from = to + 1;
  }
  size_t first = string::npos, last = 0;
  for (size_t i = 0; i < lines.size(); ++i)
    if (lines[i].find(" = ") != string::npos && std::regex_match(lines[i], kRead)) {
      if (first == string::npos) first = i;
      last = i + 1;
    }
  if (first == string::npos) return {};
  while (last < lines.size() && std::regex_match(lines[last], kSet)) ++last;
  std::map<string, int> location;
  static const std::regex kLocation(R"(vk::location\((\d+)\)\]\] in float4 (i\w+))");
  for (std::sregex_iterator i(body.begin(), body.end(), kLocation), end; i != end; ++i) location[(*i)[2]] = std::stoi((*i)[1]);
  std::map<int, std::array<int, 4>> fetches;
  const auto put = [&](const string& r, char c, int value) {
    auto& f = fetches.try_emplace(std::stoi(r), std::array<int, 4>{255, 255, 255, 255}).first->second;
    f[string("xyzw").find(c)] = value;
  };
  for (size_t i = first; i < last; ++i) {
    std::smatch m;
    if (std::regex_match(lines[i], m, kRead)) {
      const string to = m[2], from = m[4];
      for (size_t k = 0; k < std::min(to.size(), from.size()); ++k)
        put(m[1], to[k], location[m[3]] * 4 + int(string("xyzw").find(from[k])));
    } else if (std::regex_match(lines[i], m, kSet)) {
      put(m[1], m[2].str()[0], 0xF0 + std::stoi(m[3]));
    } else {
      return {};
    }
  }
  std::vector<std::pair<int, string>> order;
  for (const auto& [name, l] : location) order.push_back({l, name});
  std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  string out = head;
  for (const auto& [r, f] : fetches)
    out += fmt::format("[[vk::constant_id({})]] const uint g_Fetch{} = {}u;\n", 100 + r, r,
                       uint32_t(f[0]) | uint32_t(f[1]) << 8 | uint32_t(f[2]) << 16 | uint32_t(f[3]) << 24);
  const auto line = [&](const string& text) { out += text + '\n'; };
  for (size_t i = 0; i < first; ++i) line(lines[i]);
  line("\t{");
  for (const auto& [l, name] : order)
    line(name.starts_with("iTexCoord")
             ? fmt::format("\tfloat4 f{} = tfetchTexcoord(g_SwappedTexcoords, {}, {});", l, name, name.substr(9))
             : fmt::format("\tfloat4 f{} = {};", l, name));
  for (const auto& [r, f] : fetches)
    for (int c = 0; c < 4; ++c) {
      const string e = fmt::format("r{}.{}", r, "xyzw"[c]), k = fmt::format("((g_Fetch{} >> {}) & 255)", r, 8 * c);
      string t = fmt::format("{} == 0xF0 ? 0.0 : {} == 0xF1 ? 1.0 : ", k, k);
      for (const auto& [l, name] : order) t += fmt::format("({} >> 2) == {} ? f{}[{} & 3] : ", k, l, l, k);
      line(fmt::format("\t{} = {}{};", e, t, e));
    }
  line("\t}");
  for (size_t i = last; i < lines.size(); ++i) out += lines[i] + (i + 1 < lines.size() ? "\n" : "");
  return out;
}

static IDxcCompiler3* g_dxc = nullptr;

static bool Compile(string hlsl, const string& name, bool pixel, const fs::path& folder) {
  string error;
  if (!mgsv::adreno::UboConstants(hlsl, &error)) {
    std::cerr << name << ": " << error << "\n";
    return false;
  }
  std::vector<const wchar_t*> args = {L"-T", pixel ? L"ps_6_0" : L"vs_6_0", L"-E", L"main", L"-HV", L"2021", L"-all-resources-bound",
                                      L"-spirv", L"-fspv-target-env=vulkan1.1", L"-fvk-use-dx-layout",
                                      L"-Wno-ignored-attributes", L"-Qstrip_debug"};
  if (!pixel) args.push_back(L"-fvk-invert-y");
  const DxcBuffer source{hlsl.data(), hlsl.size(), DXC_CP_UTF8};
  IDxcResult* result = nullptr;
  HRESULT status = E_FAIL;
  if (FAILED(g_dxc->Compile(&source, args.data(), uint32_t(args.size()), nullptr, IID_PPV_ARGS(&result))) || !result) return false;
  result->GetStatus(&status);
  IDxcBlob* object = nullptr;
  if (FAILED(status) || FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr)) || !object ||
      !object->GetBufferSize()) {
    IDxcBlobUtf8* errors = nullptr;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
    std::cerr << name << ": " << (errors ? errors->GetStringPointer() : "no output") << "\n";
    return false;
  }
  const fs::path part = folder / (name + ".spv.tmp");
  std::ofstream file(part, std::ios::binary);
  file.write(static_cast<const char*>(object->GetBufferPointer()), std::streamsize(object->GetBufferSize()));
  file.close();
  std::error_code ec;
  if (file) fs::rename(part, folder / (name + ".spv"), ec);
  if (!file || ec) fs::remove(part, ec);
  return bool(file) && !ec;
}

static bool ReplaceOnce(string& s, const string& a, const string& b) {
  const size_t at = s.find(a);
  if (at == string::npos || s.find(a, at + 1) != string::npos) return false;
  s.replace(at, a.size(), b);
  return true;
}

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  const string name = argv[2];
  const fs::path folder = argv[3];
  const bool pixel = name.starts_with("ps_"), variant = argc > 4;
  std::ifstream in(argv[1], std::ios::binary);
  std::vector<uint8_t> data{std::istreambuf_iterator<char>(in), {}};
  if (data.size() < sizeof(ShaderContainer)) return 3;
  ShaderRecompiler recompiler;
  recompiler.recompile(data.data(), std::string_view(kShaderCommon, sizeof(kShaderCommon) - 1));
  const string hlsl = recompiler.out;

  void* library = dlopen("libdxcompiler.so", RTLD_NOW);
  if (!library) return std::cerr << dlerror() << "\n", 4;
  const auto create = reinterpret_cast<DxcCreateInstanceProc>(dlsym(library, "DxcCreateInstance"));
  if (!create || FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&g_dxc)))) return 5;

  // The shader itself last: the renderer looks for the others once it is there.
  if (!pixel && hlsl.find("= vfetchIndirect(") != string::npos) std::ofstream(folder / (name + ".indirect"));
  if (!pixel && !variant)
    if (const string any = AnyFetch(hlsl); !any.empty() && !Compile(any, name + "_any", false, folder)) std::cerr << name << ": no _any\n";
  if (name == "ps_D258EBE32001470C") {  // see kVariants in shader_compiler.cpp
    string tiles = hlsl;
    if (ReplaceOnce(tiles, "r0.y = select(r0.y > 0.0, c255.x, c255.y);", "r0.y = c255.x;") &&
        ReplaceOnce(tiles, "oC0.z = select(r0.w > 0.0, r1.x, c255.z);", "oC0.z = select(r0.w > 0.0, max(r1.x, 0.0625), c255.z);"))
      Compile(tiles, name + "_tiles2", true, folder);
  }
  const bool ok = Compile(hlsl, name, pixel, folder);
  std::cout.flush(), std::cerr.flush();
  _exit(ok ? 0 : 1);  // (nothing of DXC has to be taken down)
}
