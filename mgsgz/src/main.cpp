// Ground Zeroes HD recomp. Runs from the player's own disc 2 image.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#include <rex/app/title_app.h>
#include <rex/logging/log_category.h>
#include <rex/settings_registry.h>
#include <rex/ui/dialog.h>
#include <rex/ui/ui_system.h>

#include "generated/mgsgz/mgsgz_init.h"
#include "blackbox.h"
#include "fox.h"
#include "perf.h"
#include "prompts.h"
#include "threads.h"

#if REX_PLATFORM_ANDROID
#include <dlfcn.h>

#include <cstdint>
#include <format>

#include <adrenotools/driver.h>

// Opens the GPU driver that the launcher chose and hands its loader to the renderer.
static std::string g_driver_note = "GPU driver: built in";
static void OpenChosenDriver() {
  const char* folder = std::getenv("MGS2_DRIVER_DIR");
  const char* library = std::getenv("MGS2_DRIVER_LIBRARY");
  const char* hooks = std::getenv("MGS2_HOOK_DIR");
  if (!folder || !library || !hooks) {
    return;
  }
  void* loader = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM,
                                            nullptr, hooks, folder, library, nullptr, nullptr);
  if (!loader) {
    g_driver_note = std::format("GPU driver {} did not open, using the built in one", library);
    return;
  }
  setenv("REXGLUE_VULKAN_LOADER_HANDLE",
         std::format("{:x}", reinterpret_cast<std::uintptr_t>(loader)).c_str(), 1);
  const char* name = std::getenv("MGS2_DRIVER_NAME");
  g_driver_note = std::format("GPU driver: {}", name ? name : library);
}
static std::string DriverNote() {
  return g_driver_note;
}
#else
static std::string DriverNote() {
  return "GPU driver: the one of this PC";
}
#endif

namespace fs = std::filesystem;

static bool IsRecording() {
  const char* level = std::getenv("MGS2_PERF");
  return level && std::atoi(level) > 0;
}

class MgsGzApp : public rex::app::TitleApp {
 public:
  MgsGzApp() : TitleApp("mgsgz", GetRecompiledModule()) {}

  /** MGS2_FPS=1 shows the frame rate. MGS2_PERF=1 records performance. */
  void StartPerf() {
    const auto level = [](const char* name) {
      const char* value = std::getenv(name);
      return value ? std::atoi(value) : 0;
    };
    perf::ShowFps(level("MGS2_FPS") > 0);
    perf::AddFpsOverlay(GetUI());
    if (const int record = level("MGS2_PERF"); record > 0) {
      // The app folder, where ReXGlue keeps its logs too.
      if (const char* data = std::getenv("XDG_DATA_HOME")) {
        perf::EndBeforeDeviceFreezes();
        perf::Start(fs::path(data) / "mgsgz" / "logs", false, DriverNote());
      }
    }
  }

  // Uses the remembered disc, then any .iso in the app's folder, then asks.
  bool FindDisc() {
    auto setting = REX_SETTINGS().Find("title.game_root");
    if (setting && !(*setting)->GetText().empty()) {
      return true;
    }
    fs::path disc = DiscInAppFolder();
    if (disc.empty()) {
      rex::ui::FileDialogConfig dialog;
      dialog.title = "Choose your Ground Zeroes (Xbox 360) ISO";
      auto chosen = GetUI().ShowFileDialog(dialog);
      if (!chosen || chosen->empty()) {
        ReportError("No disc image was chosen. Ground Zeroes needs your ISO.");
        return false;
      }
      disc = chosen->front();
    }
    if (!REX_SETTINGS().SetText("title.game_root", disc.string())) {
      ReportError("The disc image could not be selected.");
      return false;
    }
    if (!rex::app::SaveSettings()) {
      REXLOG_WARN("The disc choice was not saved, so the app will ask again");
    }
    return true;
  }

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    // Codec voices are only in the center channel, which a stereo device can drop from 5.1 output.
    if (auto stereo = settings.SetText(rex::SettingLayer::kTitle, "apu.force_stereo", "true");
        !stereo) {
      return stereo;
    }
    // The engine tiles streamed textures on the GPU and only the GPU reads them. Waiting for each
    // stopped both processors every other frame.
    for (const auto& [name, value] : {std::pair{"gpu.vulkan.late_memexport_readback", "true"},
                                      std::pair{"gpu.vulkan.draws_per_submission", "250"},
                                      std::pair{"gpu.xenos.msaa_rectangles_as_1x", "true"},
                                      std::pair{"gpu.vulkan.separate_signed_textures", "true"},
                                      std::pair{"gpu.xenos.rectangle_tile_ownership", "true"},
                                      std::pair{"gpu.vulkan.time_passes_seconds",
                                                IsRecording() ? "10" : "0"},
                                      std::pair{"gpu.vulkan.join_textures", "false"},
                                      std::pair{"gpu.xenos.fast_pixel_math", "true"},
                                      std::pair{"gpu.xenos.triangle_overwrites", "true"},
                                      std::pair{"gpu.vulkan.hold_frames_for_gbuffer", "false"},
                                      std::pair{"gpu.vulkan.primary_buffer_end_draws", "64"},
                                      std::pair{"gpu.vulkan.async_depth_only", "true"},
                                      std::pair{"gpu.vulkan.log_frames_slower_than", "45"},
                                      // Render target formats of the copies between its passes.
                                      std::pair{"gpu.vulkan.known_copies",
                                                "0000000400000000000000040000100000000004000030000000008400000010"
                                                "0000008400001010000000840002001000000084000800100000008400081010"
                                                "0000008400083010000000840009001001000008000100000100000800011000"
                                                "0100000800013000010000080001700001000008000300000100000800031000"
                                                "0100010800010010010001080001301001000108000170100100010800030010"
                                                "0100010800031010010003080001003001000308000130300100030800030030"
                                                "0100030800031030010007080001007001000708000170700100070800031070"},
                                      std::pair{"gpu.vulkan.max_held_frames", "5"},
                                      // The game puts the rain and other surroundings into the rear
                                      // channels, and leaves room for peaks that it never reaches.
                                      std::pair{"apu.stereo_surround", "1"},
                                      std::pair{"apu.stereo_scale", "1"},
                                      // A sound can never be this loud unless something is broken.
                                      std::pair{"apu.peak_limit", "8"}}) {
      if (auto set = settings.SetText(rex::SettingLayer::kTitle, name, value); !set) {
        return set;
      }
    }
    return rex::Ok();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime&) override {
    // The SDK has put its signal handlers in by now, and no game code ran yet.
    if (const char* folder = std::getenv("MGS2_BLACKBOX_DIR")) {
      blackbox::Install(folder, std::getenv("MGS2_BLACKBOX_WATCH") != nullptr);
    }
    threads::FavorCommandThread();
    return rex::Ok();
  }

 private:
  static fs::path DiscInAppFolder() {
    const char* folder = std::getenv("XDG_DATA_HOME");  // set by ReXActivity
    if (!folder) {
      return {};
    }
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      std::string extension = it->path().extension().string();
      std::ranges::transform(extension, extension.begin(),
                             [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (extension == ".iso") {
        return it->path();
      }
    }
    return {};
  }
};

static int MgsGzMain(MgsGzApp& app, const rex::CLIArgList& args) {
#if REX_PLATFORM_ANDROID
  OpenChosenDriver();
#endif
  if (const char* data = std::getenv("XDG_DATA_HOME"); data && fox::Requested()) {
    fox::Prepare(data);
  }
  const bool started = static_cast<bool>(app.Init(args));
#if REX_PLATFORM_ANDROID
  if (started) {
    REXLOG_INFO("{}", g_driver_note);
  }
#endif
  if (started) {
    prompts::SetUp(app.GetUI());
  }
  if (started && app.FindDisc() && app.LaunchTitle()) {
    app.StartPerf();
    app.Run();
  }
  perf::Stop();
  return app.Shutdown();
}
REX_TITLE_APP_MAIN(MgsGzApp, MgsGzMain)
