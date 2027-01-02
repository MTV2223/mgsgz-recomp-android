// Empty versions of what only exists on Apple's Metal: ray tracing, MetalFX, HDR and Plume's Metal
// backend. The renderer asks before it uses them.
#include <atomic>
#include <mutex>
#include <vector>
#include "native/display_hdr.h"
#include "native/metal_shaders.h"
#include "native/metalfx.h"
#include "native/raytrace.h"
namespace plume {
std::atomic<uint32_t> g_refusedTextureViews{0};
thread_local uint32_t g_failedRenderPipelines = 0;
std::mutex g_presentedMutex;
std::vector<double> g_presentedTimes, g_readyTimes;
std::atomic<bool> g_presentedLog{false};
std::unique_ptr<RenderInterface> CreateMetalInterface() { return nullptr; }
}  // namespace plume
namespace mgsv::native {
bool g_metal = false;
std::unique_ptr<plume::RenderShader> CreateShader(plume::RenderDevice* device, const void* spirv, size_t size, const char* entry) {
  return device->createShader(spirv, size, entry, plume::RenderShaderFormat::SPIRV);
}
namespace display_hdr {
bool ConfigureLayer(void*, bool) { return false; }
float Headroom() { return 1.0f; }
}
namespace metalfx {
bool SupportsBC() { return true; }
bool SpatialUpscale(plume::RenderCommandList*, plume::RenderTexture*, uint32_t, uint32_t, plume::RenderTexture*, bool) { return false; }
bool TemporalScale(plume::RenderCommandList*, const TemporalInputs&) { return false; }
bool Interpolate(plume::RenderCommandList*, const InterpolateInputs&) { return false; }
}
namespace raytrace {
bool Available() { return false; }
bool Hybrid() { return false; }
void AddInstance(uint64_t, const float*, const Material*, const FillFn&) {}
void SetCaster(bool) {}
void AddDynamic(uint64_t, const float*, const Material*, const std::vector<float>&, const std::vector<uint32_t>&, const std::vector<float>*) {}
bool ApplySunShadows(plume::RenderCommandList*, const ShadowInputs&) { return false; }
bool BeginSunShadows(plume::RenderCommandList*, const ShadowInputs&) { return false; }
void FinishSunShadows(plume::RenderCommandList*) {}
bool AcceptLight(const LightInputs&) { return false; }
bool ShadowLight(plume::RenderCommandList*, const LightInputs&) { return false; }
void AddLight(const float*, float, const float*, int, const float*, float) {}
void EndLights(plume::RenderCommandList*) {}
bool AmbientOcclusion(plume::RenderCommandList*, const AoInputs&) { return false; }
void KeepDepth(plume::RenderCommandList*, plume::RenderTexture*, uint64_t) {}
void KeepSpecular(plume::RenderCommandList*, plume::RenderTexture*, uint64_t, const uint32_t*, const uint32_t*, uint32_t, uint32_t) {}
bool Indirect(plume::RenderCommandList*, const IndirectInputs&) { return false; }
void EndFrame() {}
}
}  // namespace mgsv::native
