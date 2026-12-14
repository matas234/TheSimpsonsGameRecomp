// simpsons - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once


#include <cstdlib>
#include <rex/filesystem.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/ui/window.h>
#include "achievements.h"
#include "console_mode.h"
#include "game_menu.h"
#include "game_prompts.h"
#include "game_canvas.h"
#include "game_thread.h"
#include "host_memory.h"
#include "iso_installer.h"
#include "native/simpsons_native_renderer.h"
#include "debug_menu.h"
#include "saves.h"
#include "snapshot.h"
#include "test_script.h"
#include "game_ui.h"
#include "overlay.h"
#include "pause_menu.h"
#include "spawner.h"
#include "modkit_game.h"
#include "cutscene_skip.h"

namespace rex::memory {
class Memory;
}

// ink_outlines.cpp: patches the ink outline constants into the loaded image.
void ApplyInkOutlineOptions(rex::memory::Memory* memory);

namespace rex::ui {
class Window;
}

// freecam.cpp: the free camera's key binds and keyboard listener.
void InitFreecam(rex::ui::Window* window);
void ShutdownFreecam(rex::ui::Window* window);

// eye_shading.cpp: patches the characters' eye shading into the loaded image.
void ApplyEyeShadingOptions(rex::memory::Memory* memory);

// physics_step.cpp: sets the Havok step threshold in the loaded image.
void ApplyPhysicsStepOptions(rex::memory::Memory* memory);

// frame_pacing.cpp: master pure console-accurate 30 FPS toggle & Auto-VRR cap.
REXCVAR_DECLARE(bool, original_console_mode);
void ConfigureAutoVrrFrameCap(double display_refresh_hz, double auto_cap_hz);
REXCVAR_DECLARE(std::string, simpsons_prepare_iso);
REXCVAR_DECLARE(std::string, game_data_root);

class SimpsonsApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<SimpsonsApp>(new SimpsonsApp(ctx, "simpsons",
        PPCImageConfig));
  }

  std::optional<rex::PathConfig> OnFinalizePaths(
      const rex::PathConfig& defaults,
      std::function<void(rex::PathConfig)> resume) override {
    rex::PathConfig resolved = defaults;
    if (resolved.game_data_root.empty()) {
      resolved.game_data_root = rex::filesystem::GetExecutableFolder() / "extracted";
    }
    if (!simpsons::iso_installer::IsGameInstalled(resolved.game_data_root, PPCImageConfig) &&
        imgui_drawer()) {
      REXLOG_INFO("No verified default.xex in '{}' - opening native ISO setup wizard",
                  resolved.game_data_root.string());
      simpsons::iso_installer::ShowIsoInstallWizard(imgui_drawer(), resolved, PPCImageConfig,
                                                    std::move(resume));
      return std::nullopt;
    }
    return resolved;
  }

  void OnConfigurePaths(rex::PathConfig& paths) override {
    if (paths.game_data_root.empty() ||
        !simpsons::iso_installer::IsGameInstalled(paths.game_data_root, PPCImageConfig)) {
      const std::filesystem::path exe_dir = rex::filesystem::GetExecutableFolder();
      // Auto-discover an existing verified extracted/ folder near the executable or repo root
      // before falling back to <exe_dir>/extracted for the first-time ISO setup wizard.
      std::filesystem::path probe = exe_dir;
      bool found = false;
      for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
        for (const char* sub : {"extracted", "assets"}) {
          const std::filesystem::path cand = probe / sub;
          if (simpsons::iso_installer::IsGameInstalled(cand, PPCImageConfig)) {
            paths.game_data_root = cand;
            found = true;
            break;
          }
        }
        if (found) break;
        const std::filesystem::path parent = probe.parent_path();
        if (parent == probe) break;
        probe = parent;
      }
      if (!found && paths.game_data_root.empty()) {
        paths.game_data_root = exe_dir / "extracted";
      }
    }
    const std::string prepare_iso = REXCVAR_GET(simpsons_prepare_iso);
    if (!prepare_iso.empty()) {
      const std::filesystem::path target_root =
          paths.game_data_root.empty()
              ? (rex::filesystem::GetExecutableFolder() / "extracted")
              : paths.game_data_root;
      const int rc = simpsons::iso_installer::RunIsoPrepare(
          rex::to_path(prepare_iso), target_root, PPCImageConfig);
      std::exit(rc);
    }
    const std::string quick = rex::cvar::GetFlagByName("quick_launch_level");
    const std::string preview = rex::cvar::GetFlagByName("mods_editor_preview");
    if (!quick.empty() && preview != "true") {
      if (paths.cache_root.empty() && !paths.user_data_root.empty())
        paths.cache_root = paths.user_data_root / "cache";
      paths.user_data_root = paths.user_data_root / "quick-launch";
      std::error_code ec;
      std::filesystem::remove_all(paths.user_data_root, ec);
      std::filesystem::create_directories(paths.user_data_root, ec);
      rex::cvar::SetFlagByName("saves_screen", "false");
    }
  }
  void OnPreSetup(rex::RuntimeConfig& config) override {
    (void)config;
    simpsons::SetConsoleAccurateMode(REXCVAR_GET(original_console_mode));
  }
  void OnPostLoadXexImage() override {
    simpsons::SetConsoleAccurateMode(REXCVAR_GET(original_console_mode));
    if (simpsons::ConsoleAccurateMode()) {
      REXLOG_INFO("original_console_mode enabled: skipping image constant patches");
      return;
    }
    ApplyInkOutlineOptions(runtime()->memory());
    ApplyEyeShadingOptions(runtime()->memory());
    ApplyPhysicsStepOptions(runtime()->memory());
  }
  void OnLoadXexImage(std::string& image) override {
    simpsons::SetConsoleAccurateMode(REXCVAR_GET(original_console_mode));
    if (!simpsons::ConsoleAccurateMode()) {
      modkit_game::Prepare(runtime());
    }
  }
  void OnPostSetup() override {
    if (simpsons::ConsoleAccurateMode()) {
      REXLOG_INFO("original_console_mode enabled: skipping enhancement, modkit, and UI hooks");
      return;
    }
    if (window()) {
      const double refresh_hz = window()->GetDisplayRefreshRateHz();
      ConfigureAutoVrrFrameCap(refresh_hz, rex::ui::Window::AutoFrameCapHz(refresh_hz));
    }
    // Before anything takes guest memory for itself.
    host_memory::Init(runtime()->memory());
    modkit_game::InitText(runtime());
    InitFreecam(window());
    InitGamePrompts(runtime());
    InitGameMenu(runtime(), window(), config_path());
    InitGameThread(runtime());
    achievements::Init(runtime());
    InitPauseMenu(runtime());
    spawner::Init(runtime());
    snapshot::Init(runtime());
    test_script::Init(runtime());
    saves::Init(runtime());
    canvas::Init(host_memory::Alloc(16), host_memory::Alloc(4096 * 28), 4096,
                 host_memory::AllocPhysical(canvas::kPictureMemory));
    debug_menu::Init(config_path());
    game_ui::Init(runtime(), window());
    InitCutsceneSkip(runtime(), window());
    simpsons::native::Init(runtime(), window(), imgui_drawer());
  }
  void OnShutdown() override {
    if (simpsons::ConsoleAccurateMode()) {
      return;
    }
    simpsons::native::Shutdown();
    ShutdownCutsceneSkip();
    spawner::Shutdown();
    modkit_game::Shutdown();
    saves::Shutdown();
    game_ui::Shutdown();
    overlay::Shutdown();
    achievements::Shutdown();
    ShutdownGameMenu();
    ShutdownGamePrompts();
    ShutdownFreecam(window());
  }
  void OnConfigureFonts(ImFontAtlas* atlas) override { overlay::ConfigureFonts(atlas); }
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    if (simpsons::ConsoleAccurateMode()) {
      return;
    }
    overlay::Init(window(), drawer, immediate_drawer());
  }

  // Override virtual hooks for customization:
  // void OnPostInitLogging() override {}
  // void OnPreSetup(rex::RuntimeConfig& config) override {}
  // void OnLoadXexImage(std::string& xex_image) override {}
  // void OnPostSetup() override {}
  // void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {}
  // void OnShutdown() override {}
  // void OnConfigurePaths(rex::PathConfig& paths) override {}
};
