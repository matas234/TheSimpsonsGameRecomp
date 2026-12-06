#pragma once
// Native built-in Xbox 360 ISO extractor & ImGui first-run installer wizard.
// Eliminates the need for an external Python/Qt launcher or extract-xiso binary
// to extract game data and verify default.xex identity.

#include <filesystem>
#include <functional>
#include <string>

#include <rex/image_info.h>
#include <rex/rex_app.h>

namespace simpsons::iso_installer {

// Returns true if `<game_root>/default.xex` exists and matches the expected
// XEX identity (SHA-256 when provided in `expected`, plus non-empty file).
bool IsGameInstalled(const std::filesystem::path& game_root, const rex::PPCImageInfo& expected,
                     std::string* reason_out = nullptr);

// Windowless prepare mode (`--simpsons_prepare_iso=<iso>`): extracts the Xbox
// 360 disc image directly into `game_root` using rex::filesystem::ExtractDiscImage,
// printing `progress <0.00-1.00> <text>` lines on stdout for RecompLauncher, and
// validates the extracted default.xex SHA-256. Returns 0 on success, 1 on error.
int RunIsoPrepare(const std::filesystem::path& iso_path, const std::filesystem::path& game_root,
                  const rex::PPCImageInfo& expected);

// Shows a self-deleting ImGui first-run setup wizard that lets the player browse
// for or enter the path to their Xbox 360 ISO, extracts it on a background
// thread with live progress, verifies default.xex, and invokes `on_complete`.
void ShowIsoInstallWizard(rex::ui::ImGuiDrawer* drawer, rex::PathConfig runtime_paths,
                          rex::PPCImageInfo expected,
                          std::function<void(rex::PathConfig)> on_complete);

}  // namespace simpsons::iso_installer
