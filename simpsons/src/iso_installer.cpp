#include "iso_installer.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include <imgui.h>

#include <rex/crypto/sha256.h>
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/filesystem/disc_extract.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

REXCVAR_DEFINE_STRING(simpsons_prepare_iso, "", "Installer",
                      "Headless ISO extraction path for RecompLauncher: extracts the Xbox 360 "
                      "ISO into game_data_root, verifies default.xex, and exits")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace simpsons::iso_installer {

namespace {

constexpr const char* kExpectedUsaXexSha256 =
    "71d99dad06be1b512fc3058123b84fdad71339205a7e9249058ac5e34a82a231";

std::string ToLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    out.push_back(static_cast<char>(std::tolower(c)));
  }
  return out;
}

std::string ExpectedSha256(const rex::PPCImageInfo& expected) {
  if (expected.xex_sha256 && expected.xex_sha256[0] != '\0') {
    return ToLowerAscii(expected.xex_sha256);
  }
  return kExpectedUsaXexSha256;
}

std::string BrowseForIsoFile() {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH * 4] = {};
  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = L"Xbox 360 Disc Images (*.iso)\0*.iso\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = buf;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
  ofn.lpstrTitle = L"Select The Simpsons Game (USA) Xbox 360 ISO";
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (GetOpenFileNameW(&ofn)) {
    std::filesystem::path p(buf);
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
  }
#endif
  return {};
}

class IsoInstallWizardDialog final : public rex::ui::ImGuiDialog {
 public:
  IsoInstallWizardDialog(rex::ui::ImGuiDrawer* drawer, rex::PathConfig paths,
                         rex::PPCImageInfo expected,
                         std::function<void(rex::PathConfig)> on_complete)
      : rex::ui::ImGuiDialog(drawer),
        paths_(std::move(paths)),
        expected_(expected),
        on_complete_(std::move(on_complete)) {
    if (paths_.game_data_root.empty()) {
      paths_.game_data_root = rex::filesystem::GetExecutableFolder() / "extracted";
    }
    if (const char* env_iso = std::getenv("SIMPSONS_INSTALL_ISO"); env_iso && env_iso[0] != '\0') {
      std::snprintf(iso_path_buf_, sizeof(iso_path_buf_), "%s", env_iso);
    }
  }

  ~IsoInstallWizardDialog() {
    cancel_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
      worker_.join();
    }
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (finished_ok_.exchange(false, std::memory_order_acq_rel)) {
      if (worker_.joinable()) {
        worker_.join();
      }
      auto cb = std::move(on_complete_);
      auto resolved = paths_;
      Close();
      if (cb) {
        cb(std::move(resolved));
      }
      return;
    }

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(620.0f, 0.0f), ImGuiCond_Always);
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    if (!ImGui::Begin("The Simpsons Game - First-Time Game Data Setup", nullptr, flags)) {
      ImGui::End();
      return;
    }

    ImGui::TextWrapped(
        "No verified retail game files were found in:\n  %s\n\n"
        "Select your legally obtained Xbox 360 ISO of The Simpsons Game (USA) to extract "
        "game assets directly (no external launcher or extract-xiso required).",
        paths_.game_data_root.string().c_str());
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const bool busy = running_.load(std::memory_order_acquire);
    ImGui::BeginDisabled(busy);
    ImGui::SetNextItemWidth(-120.0f);
    ImGui::InputText("##iso_path", iso_path_buf_, sizeof(iso_path_buf_));
#if defined(_WIN32)
    ImGui::SameLine();
    if (ImGui::Button("Browse ISO...", ImVec2(110.0f, 0.0f))) {
      std::string chosen = BrowseForIsoFile();
      if (!chosen.empty()) {
        std::snprintf(iso_path_buf_, sizeof(iso_path_buf_), "%s", chosen.c_str());
      }
    }
#endif
    ImGui::Spacing();
    if (ImGui::Button("Extract & Start Game", ImVec2(200.0f, 0.0f))) {
      StartExtraction();
    }
    ImGui::EndDisabled();

    if (busy) {
      ImGui::SameLine();
      if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
        cancel_.store(true, std::memory_order_release);
      }
      ImGui::Spacing();
      float frac = progress_.load(std::memory_order_acquire);
      std::string status;
      {
        std::lock_guard<std::mutex> lock(status_mutex_);
        status = status_text_;
      }
      ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f));
      ImGui::TextWrapped("%s", status.c_str());
    } else {
      std::string err;
      {
        std::lock_guard<std::mutex> lock(status_mutex_);
        err = error_text_;
      }
      if (!err.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", err.c_str());
      }
    }

    ImGui::End();
  }

 private:
  void StartExtraction() {
    if (running_.load(std::memory_order_acquire)) {
      return;
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    const std::filesystem::path iso = rex::to_path(iso_path_buf_);
    if (iso.empty()) {
      std::lock_guard<std::mutex> lock(status_mutex_);
      error_text_ = "Please select or enter the path to your Xbox 360 .iso file.";
      return;
    }

    cancel_.store(false, std::memory_order_release);
    progress_.store(0.0f, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(status_mutex_);
      error_text_.clear();
      status_text_ = "Starting extraction...";
    }
    running_.store(true, std::memory_order_release);

    const auto out_dir = paths_.game_data_root;
    const auto expected = expected_;
    worker_ = std::thread([this, iso, out_dir, expected]() {
      auto res = rex::filesystem::ExtractDiscImage(
          iso, out_dir,
          [this](double frac, std::string_view rel) {
            progress_.store(static_cast<float>(frac), std::memory_order_release);
            std::lock_guard<std::mutex> lock(status_mutex_);
            status_text_ = std::string("Extracting: ") + std::string(rel);
          },
          &cancel_);
      if (!res.ok) {
        std::lock_guard<std::mutex> lock(status_mutex_);
        error_text_ = res.error;
        running_.store(false, std::memory_order_release);
        return;
      }
      std::string verify_err;
      if (!IsGameInstalled(out_dir, expected, &verify_err)) {
        std::lock_guard<std::mutex> lock(status_mutex_);
        error_text_ = "Extracted ISO failed default.xex verification: " + verify_err;
        running_.store(false, std::memory_order_release);
        return;
      }
      progress_.store(1.0f, std::memory_order_release);
      running_.store(false, std::memory_order_release);
      finished_ok_.store(true, std::memory_order_release);
    });
  }

  rex::PathConfig paths_;
  rex::PPCImageInfo expected_;
  std::function<void(rex::PathConfig)> on_complete_;
  char iso_path_buf_[1024] = {};
  std::atomic<bool> running_{false};
  std::atomic<bool> cancel_{false};
  std::atomic<bool> finished_ok_{false};
  std::atomic<float> progress_{0.0f};
  std::mutex status_mutex_;
  std::string status_text_;
  std::string error_text_;
  std::thread worker_;
};

}  // namespace

bool IsGameInstalled(const std::filesystem::path& game_root, const rex::PPCImageInfo& expected,
                     std::string* reason_out) {
  auto fail = [&](std::string msg) {
    if (reason_out) {
      *reason_out = std::move(msg);
    }
    return false;
  };
  if (game_root.empty()) {
    return fail("game_data_root is empty");
  }
  const auto xex_path = game_root / "default.xex";
  std::error_code ec;
  if (!std::filesystem::is_regular_file(xex_path, ec)) {
    return fail("missing default.xex in " + game_root.string());
  }
  const auto actual_sha = ToLowerAscii(rex::crypto::sha256_file(xex_path));
  const auto want_sha = ExpectedSha256(expected);
  if (actual_sha.empty()) {
    return fail("could not read default.xex for SHA-256 verification");
  }
  if (!want_sha.empty() && actual_sha != want_sha) {
    return fail("default.xex SHA-256 mismatch (got " + actual_sha + ", expected " + want_sha + ")");
  }
  return true;
}

int RunIsoPrepare(const std::filesystem::path& iso_path, const std::filesystem::path& game_root,
                  const rex::PPCImageInfo& expected) {
  double last_reported = -1.0;
  auto emit_progress = [&](double frac, std::string_view label) {
    const double clamped = std::clamp(frac, 0.0, 1.0);
    if (clamped < 1.0 && last_reported >= 0.0 && (clamped - last_reported) < 0.01) {
      return;
    }
    last_reported = clamped;
    std::fprintf(stdout, "progress %.4f %.*s\n", clamped, static_cast<int>(label.size()),
                 label.data());
    std::fflush(stdout);
  };

  auto res = rex::filesystem::ExtractDiscImage(iso_path, game_root, emit_progress, nullptr);
  if (!res.ok) {
    std::fprintf(stderr, "error: %s\n", res.error.c_str());
    std::fflush(stderr);
    return 1;
  }

  std::string verify_err;
  if (!IsGameInstalled(game_root, expected, &verify_err)) {
    std::fprintf(stderr, "error: %s\n", verify_err.c_str());
    std::fflush(stderr);
    return 1;
  }

  emit_progress(1.0, "Verified default.xex");
  return 0;
}

void ShowIsoInstallWizard(rex::ui::ImGuiDrawer* drawer, rex::PathConfig runtime_paths,
                          rex::PPCImageInfo expected,
                          std::function<void(rex::PathConfig)> on_complete) {
  if (!drawer) {
    REXLOG_ERROR("ShowIsoInstallWizard called without an ImGuiDrawer");
    return;
  }
  // ImGuiDialog owns itself and deletes itself on Close().
  new IsoInstallWizardDialog(drawer, std::move(runtime_paths), expected, std::move(on_complete));
}

}  // namespace simpsons::iso_installer
