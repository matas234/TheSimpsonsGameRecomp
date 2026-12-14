// Scripted test runs, for the SSIM suite (tools/bench/ssim_suite.py). The game
// reads test_script_file at startup and runs its commands in order, one at a
// time, on the game thread. Each finished command appends a line to
// <file>.status ("ok LINE COMMAND" or "error LINE MESSAGE"); after the last one
// it appends "done".
//
//   level                          wait until a level runs with a camera
//   wait N                         N frames
//   settle S                       until the game has read no file for S seconds
//   freeze on|off                  the photo mode's pause: the world stops
//   camera x y z pitch yaw roll fov   free camera pose, degrees
//   teleport x y z                 the family to a spot
//   renderer native|emulated
//   snapsave PATH, snapload PATH   exact save of the game (chunks beside it)
//   shot PATH                      the presented frame, as PPM
//   pose                           camera pose and family position to the status
//
// bind_test_location (F11) records a test location: it freezes the world,
// saves a snapshot and appends an entry to <test_location_dir>/locations.toml.

#include "test_script.h"

#include "console_mode.h"
#include "freecam.h"
#include "modkit_game.h"
#include "game_ui.h"
#include "players.h"
#include "snapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/native_guest_renderer.h>
#include <rex/kernel/xboxkrnl/file_activity.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/presenter.h>

REXCVAR_DEFINE_STRING(test_script_file, "", "Game",
                      "Development: test commands run in order once the game starts "
                      "(test_script.cpp)");
REXCVAR_DEFINE_STRING(test_location_dir, "", "Game",
                      "Development: where F11 records test locations (default: user "
                      "data/test_locations)");
REXCVAR_DECLARE(std::string, quick_launch_level);

namespace test_script {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Command {
  int line = 0;
  std::vector<std::string> args;
};

enum class State { kPending, kOk, kError };
struct Outcome {
  State state = State::kPending;
  std::string message;
};

rex::Runtime* g_runtime = nullptr;
std::mutex g_mutex;
std::deque<Command> g_queue;
bool g_report_done = false;
int g_frames = 0;
Clock::time_point g_started;
std::atomic<bool> g_shot_done{false};
std::atomic<bool> g_shot_ok{false};
// What the last freeze command asked for. A snapshot load can stop the free
// camera (its camera manager moves), and with it the photo mode's pause.
bool g_freeze_wanted = false;

Outcome Ok() {
  return {State::kOk, {}};
}

Outcome Error(std::string message) {
  return {State::kError, std::move(message)};
}

Outcome Pending() {
  return {};
}

std::vector<std::string> SplitWords(const std::string& line) {
  std::istringstream stream(line);
  std::vector<std::string> words;
  for (std::string word; stream >> word;)
    words.push_back(word);
  return words;
}

void WriteStatus(const std::string& text) {
  const auto& script = REXCVAR_GET(test_script_file);
  if (script.empty()) {
    REXLOG_INFO("[test-script] {}", text);
    return;
  }
  std::ofstream status(script + ".status", std::ios::app);
  status << text << '\n';
}

void LoadScript(const std::string& path) {
  std::ifstream file(path);
  if (!file) {
    REXLOG_WARN("[test-script] cannot read {}", path);
    return;
  }
  std::error_code error;
  fs::remove(path + ".status", error);
  int line_number = 0;
  for (std::string line; std::getline(file, line);) {
    ++line_number;
    auto words = SplitWords(line);
    if (!words.empty() && words[0][0] != '#')
      g_queue.push_back({line_number, std::move(words)});
  }
  g_report_done = true;
}

std::optional<std::vector<float>> Numbers(const Command& command, size_t count) {
  if (command.args.size() != count + 1)
    return std::nullopt;
  std::vector<float> values;
  for (size_t i = 1; i <= count; ++i)
    values.push_back(std::strtof(command.args[i].c_str(), nullptr));
  return values;
}

bool LevelRunning(const uint8_t* base) {
  return !players::List(base).empty() && ReadCameraPose().has_value();
}

// A quick launch runs a stand-in world for a few seconds before the level
// loads; the level counts once it has run this long with no world change.
constexpr auto kLevelSettle = std::chrono::seconds(2);

Outcome RunLevel(const uint8_t* base) {
  static uint64_t world = 0;
  static Clock::time_point since;
  const uint64_t now_world = modkit_game::WorldChanges();
  if (!LevelRunning(base) || g_frames == 0 || now_world != world) {
    world = now_world;
    since = Clock::now();
    return Pending();
  }
  return Clock::now() - since >= kLevelSettle ? Ok() : Pending();
}

Outcome RunWait(const Command& command) {
  const auto frames = Numbers(command, 1);
  if (!frames)
    return Error("wait N");
  return g_frames >= int((*frames)[0]) ? Ok() : Pending();
}

// Music and dialogue stream from audiostreams the whole time a level runs.
bool CountsAsLoading(std::string_view path) {
  std::string lower(path);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  return lower.find("audiostreams") == std::string::npos;
}

// A level, or a snapshot under the frozen game, streams its scenery in after it
// starts; a shot taken before that misses the ground and the buildings.
Outcome RunSettle(const Command& command) {
  const auto seconds = Numbers(command, 1);
  if (!seconds)
    return Error("settle SECONDS");
  static uint64_t activity = 0;
  static Clock::time_point since;
  const uint64_t now = rex::kernel::xboxkrnl::FileActivityCount();
  if (g_frames == 0 || now != activity) {
    activity = now;
    since = Clock::now();
    return Pending();
  }
  const std::chrono::duration<float> quiet = Clock::now() - since;
  return quiet.count() >= (*seconds)[0] ? Ok() : Pending();
}

Outcome RunFreeze(const Command& command) {
  if (command.args.size() != 2)
    return Error("freeze on|off");
  const bool on = command.args[1] == "on";
  g_freeze_wanted = on;
  if (FreecamWorldFrozen() == on)
    return Ok();
  if (g_frames == 0) {
    auto request = ReadFreecamRequests();
    request.free = request.free || on;
    request.photo = on;
    ApplyFreecamRequests(request);
  }
  return Pending();
}

float AngleDelta(float a, float b) {
  return std::abs(std::remainder(a - b, 360.0f));
}

bool PoseMatches(const simpsons::modkit::CameraPose& want) {
  const auto view = ReadCameraPose();
  if (!view)
    return false;
  float distance = 0;
  for (size_t i = 0; i < 3; ++i)
    distance = std::max(distance, std::abs(view->position[i] - want.position[i]));
  return distance < 0.01f && AngleDelta(view->yaw, want.yaw) < 0.01f &&
         AngleDelta(view->pitch, want.pitch) < 0.01f;
}

Outcome RunCamera(const Command& command) {
  const auto values = Numbers(command, 7);
  if (!values)
    return Error("camera x y z pitch yaw roll fov");
  const auto& v = *values;
  simpsons::modkit::CameraPose pose{{v[0], v[1], v[2]}, v[3], v[4], v[5], v[6]};
  if (g_frames == 0)
    ApplyFreecamRequests({true, g_freeze_wanted, pose});
  return PoseMatches(pose) ? Ok() : Pending();
}

Outcome RunTeleport(PPCContext& ctx, uint8_t* base, const Command& command) {
  const auto values = Numbers(command, 3);
  if (!values)
    return Error("teleport x y z");
  std::array<float, 3> position{(*values)[0], (*values)[1], (*values)[2]};
  float offset = 0;
  for (const auto& player : players::List(base)) {
    auto at = position;
    at[0] += offset;
    players::MoveTo(ctx, base, player, at);
    offset += 1.5f;
  }
  return Ok();
}

Outcome RunRenderer(const Command& command) {
  if (command.args.size() != 2)
    return Error("renderer native|emulated");
  const bool native = command.args[1] == "native";
  rex::cvar::SetFlagByName("native_guest_renderer", native ? "true" : "false");
  rex::graphics::SetNativeRenderEnabled(native);
  return Ok();
}

Outcome RunSnapSave(PPCContext& ctx, const fs::path& path) {
  if (!snapshot::Ready())
    return Pending();
  const auto image = snapshot::Take(ctx);
  if (!image)
    return Error("could not freeze the game for a snapshot");
  fs::create_directories(path.parent_path());
  if (!snapshot::Write(*image, path, path.parent_path() / "chunks"))
    return Error("could not write " + path.string());
  return Ok();
}

Outcome RunSnapLoad(PPCContext& ctx, const fs::path& path) {
  if (!snapshot::Ready())
    return Pending();
  const auto image = snapshot::Read(path, path.parent_path() / "chunks");
  if (!image || !snapshot::Fits(*image)) {
    snapshot::Release();
    return Error("snapshot missing or made by another build layout: " + path.string());
  }
  if (!snapshot::Put(ctx, *image)) {
    snapshot::Release();
    return Error("snapshot does not match the running game: " + path.string());
  }
  return Ok();
}

bool WritePpm(const rex::ui::RawImage& image, const std::string& path) {
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file)
    return false;
  std::fprintf(file, "P6\n%u %u\n255\n", image.width, image.height);
  std::vector<uint8_t> row(size_t(image.width) * 3);
  for (uint32_t y = 0; y < image.height; ++y) {
    const uint8_t* source = image.data.data() + image.stride * y;
    for (uint32_t x = 0; x < image.width * 3; ++x)
      row[x] = source[(x / 3) * 4 + x % 3];
    std::fwrite(row.data(), 1, row.size(), file);
  }
  return std::fclose(file) == 0;
}

void CaptureShot(std::string path) {
  auto* graphics =
      dynamic_cast<rex::graphics::GraphicsSystem*>(g_runtime->graphics_system());
  rex::ui::RawImage image;
  const bool captured = graphics && graphics->presenter() &&
                        graphics->presenter()->CaptureGuestOutput(image);
  g_shot_ok = captured && WritePpm(image, path);
  g_shot_done = true;
}

Outcome RunShot(const Command& command) {
  if (command.args.size() != 2)
    return Error("shot PATH");
  if (g_freeze_wanted && !FreecamWorldFrozen())
    return Error("world not frozen at " + command.args[1]);
  if (g_frames == 0) {
    g_shot_done = false;
    // Off the game thread: reading the frame back waits on the GPU.
    std::thread(CaptureShot, command.args[1]).detach();
    return Pending();
  }
  if (!g_shot_done)
    return Pending();
  return g_shot_ok ? Ok() : Error("could not capture " + command.args[1]);
}

std::array<float, 3> FamilyPosition(const uint8_t* base) {
  const auto family = players::List(base);
  return family.empty() ? std::array<float, 3>{} : family.front().position;
}

std::string PoseText(const uint8_t* base) {
  const auto pose = ReadCameraPose().value_or(simpsons::modkit::CameraPose{});
  const auto family = FamilyPosition(base);
  return fmt::format(
      "camera = [{:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}]\n"
      "family = [{:.3f}, {:.3f}, {:.3f}]",
      pose.position[0], pose.position[1], pose.position[2], pose.pitch, pose.yaw,
      pose.roll, pose.fov_degrees, family[0], family[1], family[2]);
}

fs::path LocationDir() {
  const auto& dir = REXCVAR_GET(test_location_dir);
  return dir.empty() ? g_runtime->user_data_root() / "test_locations" : fs::path(dir);
}

std::string NextLocationName(const fs::path& dir, const std::string& level) {
  for (int n = 1;; ++n) {
    auto name = fmt::format("{}_{}", level, n);
    if (!fs::exists(dir / (name + ".snap")))
      return name;
  }
}

Outcome RunRecord(PPCContext& ctx, uint8_t* base) {
  const auto dir = LocationDir();
  const auto& launched = REXCVAR_GET(quick_launch_level);
  const std::string level = launched.empty() ? "UNKNOWN_LEVEL" : launched;
  const auto name = NextLocationName(dir, level);
  const auto saved = RunSnapSave(ctx, dir / (name + ".snap"));
  if (saved.state != State::kOk)
    return saved;
  std::ofstream locations(dir / "locations.toml", std::ios::app);
  locations << fmt::format("\n[[location]]\nname = \"{}\"\nlevel = \"{}\"\n"
                           "snapshot = \"{}.snap\"\n{}\n",
                           name, level, name, PoseText(base));
  game_ui::Notify("Test location " + name + " saved");
  REXLOG_INFO("[test-script] recorded {} in {}", name, dir.string());
  return Ok();
}

Outcome Run(PPCContext& ctx, uint8_t* base, const Command& command) {
  const auto& op = command.args[0];
  if (op == "level") return RunLevel(base);
  if (op == "wait") return RunWait(command);
  if (op == "settle") return RunSettle(command);
  if (op == "freeze") return RunFreeze(command);
  if (op == "camera") return RunCamera(command);
  if (op == "teleport") return RunTeleport(ctx, base, command);
  if (op == "renderer") return RunRenderer(command);
  if (op == "shot") return RunShot(command);
  if (op == "record") return RunRecord(ctx, base);
  if (op == "pose") {
    WriteStatus(PoseText(base));
    return Ok();
  }
  if (command.args.size() != 2)
    return Error("unknown command or missing argument: " + op);
  if (op == "snapsave") return RunSnapSave(ctx, command.args[1]);
  if (op == "snapload") return RunSnapLoad(ctx, command.args[1]);
  return Error("unknown command: " + op);
}

int TimeoutSeconds(const Command& command) {
  const auto& op = command.args[0];
  if (op == "level" || op == "settle")
    return 300;
  return op == "wait" ? 600 : 60;
}

void Finish(const Command& command, const Outcome& outcome) {
  if (outcome.state == State::kOk)
    WriteStatus(fmt::format("ok {} {}", command.line, command.args[0]));
  else
    WriteStatus(fmt::format("error {} {}", command.line, outcome.message));
  g_queue.pop_front();
  g_frames = 0;
}

void RecordLocation() {
  std::lock_guard lock(g_mutex);
  g_queue.push_back({0, {"freeze", "on"}});
  g_queue.push_back({0, {"record"}});
}

}  // namespace

void Init(rex::Runtime* runtime) {
  g_runtime = runtime;
  rex::kernel::xboxkrnl::SetFileActivityFilter(CountsAsLoading);
  rex::ui::RegisterBind("bind_test_location", "F11",
                        "Record a test location (freeze, snapshot, camera pose)",
                        RecordLocation);
  const auto& script = REXCVAR_GET(test_script_file);
  if (script.empty())
    return;
  std::lock_guard lock(g_mutex);
  LoadScript(script);
}

void Tick(PPCContext& ctx, uint8_t* base) {
  if (simpsons::ConsoleAccurateMode())
    return;
  std::lock_guard lock(g_mutex);
  if (g_queue.empty()) {
    if (g_report_done)
      WriteStatus("done");
    g_report_done = false;
    return;
  }
  const Command& command = g_queue.front();
  if (g_frames == 0)
    g_started = Clock::now();
  const Outcome outcome = Run(ctx, base, command);
  ++g_frames;
  if (outcome.state != State::kPending) {
    Finish(command, outcome);
    return;
  }
  if (Clock::now() - g_started > std::chrono::seconds(TimeoutSeconds(command)))
    Finish(command, Error("timed out: " + command.args[0]));
}

}  // namespace test_script
