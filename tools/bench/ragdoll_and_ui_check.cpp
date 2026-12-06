// Standalone regression checks for:
//   1. Native ragdoll Havok collision filter (preventing the AI partner
//      Interactable Sensor phantom freeze in sub_829FB058 / sub_82A00280).
//   2. Game canvas UTF-8 -> Latin-1 transliteration & invalid-UTF-8 rejection.
//   3. Widescreen camera framing (16 stock bit-exact cases, 10 changed-aspect
//      cases, and bypass / console-accurate mode cases).

#include "canvas_text.h"
#include "console_mode.h"
#include "native_ragdoll_filter.h"
#include "widescreen_math.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool cond, const char* msg) {
  ++g_checks;
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s\n", msg);
  }
}

void TestRagdollCollisionFilter() {
  using namespace native_ragdoll;

  // AI partner's Interactable Sensor phantom constructed in sub_829FA840:
  // layer = 26, layer_mask = 1 << 25 (0x02000000), sub_mask = UINT32_MAX.
  const CollisionFilterRecord ai_interactable_sensor{
      kInteractableSensorLayer, 42u, uint32_t(1) << kInteractableLayer, UINT32_MAX};

  // Previous buggy ragdoll filter (layer 0 wildcard, mask1 = UINT32_MAX):
  // MUST demonstrate why the bug occurred (matches layer-26 sensor phantom!).
  const CollisionFilterRecord old_buggy_ragdoll{0u, 77u, UINT32_MAX, UINT32_MAX};
  Check(FilterAllowsPair(old_buggy_ragdoll, ai_interactable_sensor),
        "old layer=0/UINT32_MAX filter falsely matched AI partner Interactable Sensor phantom");

  // Fixed ragdoll filter (layer 4, interactable/sensor bits 25 & 26 cleared):
  const CollisionFilterRecord fixed_ragdoll{
      kRagdollCollisionLayer, 77u, kRagdollCollisionLayerMask, kRagdollCollisionSubMask};
  Check(!FilterAllowsPair(fixed_ragdoll, ai_interactable_sensor),
        "fixed ragdoll filter must NOT match AI partner Interactable Sensor phantom");

  // Same-group limbs of the same ragdoll must NOT collide with each other.
  const CollisionFilterRecord sibling_limb = fixed_ragdoll;
  Check(!FilterAllowsPair(fixed_ragdoll, sibling_limb),
        "same-group ragdoll limbs must exclude self-collision");

  // Two different ragdolls (different actor groups) CAN collide with each other.
  const CollisionFilterRecord other_ragdoll{
      kRagdollCollisionLayer, 88u, kRagdollCollisionLayerMask, kRagdollCollisionSubMask};
  Check(FilterAllowsPair(fixed_ragdoll, other_ragdoll),
        "different-group ragdolls should collide");

  // World geometry (layer 2 with character bit 4 enabled, and layer 1 static world) MUST collide.
  const CollisionFilterRecord static_world{
      2u, 0u, (uint32_t(1) << 1) | (uint32_t(1) << 2) | (uint32_t(1) << 4), UINT32_MAX};
  Check(FilterAllowsPair(fixed_ragdoll, static_world),
        "ragdoll must collide with static world geometry");

  // Another character body (layer 4, mask1 = 18 = (1<<1)|(1<<4)) MUST collide.
  const CollisionFilterRecord other_character{4u, 99u, 18u, UINT32_MAX};
  Check(FilterAllowsPair(fixed_ragdoll, other_character),
        "ragdoll must collide with other characters' physics bodies");

  // Interactable trigger volume on layer 25 must NOT collect ragdoll limbs.
  const CollisionFilterRecord interactable_volume{kInteractableLayer, 55u, UINT32_MAX, UINT32_MAX};
  Check(!FilterAllowsPair(fixed_ragdoll, interactable_volume),
        "ragdoll must not collide with layer-25 interactable triggers");

  // Word-0 encoding preserves subsystem bits (992), layer (4), and group (77).
  const uint32_t word0 = EncodeFilterWord0(kRagdollCollisionLayer, 77u);
  Check((word0 & 0xF000FFFFu) == (kRagdollSubsystemBits | kRagdollCollisionLayer),
        "EncodeFilterWord0 low/high bits match sub_827A4D28");
  Check(((word0 >> 16) & 0xFFFu) == 77u, "EncodeFilterWord0 preserves 12-bit group");
}

void TestCanvasUtf8Transliteration() {
  using canvas::Utf8ToLatin1;

  Check(Utf8ToLatin1("Hello, Springfield!") == "Hello, Springfield!", "plain ASCII preserved");

  // Valid Latin-1 Supplement characters (é = 0xE9, ñ = 0xF1, × = 0xD7, ü = 0xFC)
  const std::string latin1 = Utf8ToLatin1("Caf\xC3\xA9 \xC3\xB1 16\xC3\x97" "9 \xC3\xBC");
  Check(latin1 == std::string("Caf\xE9 \xF1 16\xD7" "9 \xFC"), "Latin-1 glyphs preserved");

  // Non-breaking space -> ordinary ASCII space.
  Check(Utf8ToLatin1("A\xC2\xA0" "B") == "A B", "NBSP converted to ASCII space");

  // Common Unicode punctuation & symbols transliterated cleanly (not '?').
  Check(Utf8ToLatin1("Bart \xE2\x80\x94 Homer \xE2\x80\x93 1\xE2\x88\x92" "2") ==
            "Bart - Homer - 1-2",
        "dashes and minus transliterated");
  Check(Utf8ToLatin1("\xE2\x80\x98" "D\xE2\x80\x99oh!\xE2\x80\x9C" "Hi\xE2\x80\x9D") ==
            "'D'oh!\"Hi\"",
        "curly quotes transliterated");
  Check(Utf8ToLatin1("Debug\xE2\x86\x92Menu\xE2\x80\xA6 \xE2\x82\xAC" "5\xE2\x84\xA2") ==
            "Debug->Menu... EUR5TM",
        "arrow, ellipsis, euro, trademark transliterated");

  // Latin Extended-A transliteration (Polish, Czech, French ligature) while preserving Latin-1 (ó=0xF3, ý=0xFD).
  Check(Utf8ToLatin1("\xC5\x81\xC3\xB3" "d\xC5\xBA \xC4\x8C" "esk\xC3\xBD \xC5\x92uvre") ==
            std::string("L\xF3" "dz Cesk\xFD OEuvre"),
        "Latin Extended-A transliterated cleanly");

  // Non-Latin scripts fall back to '?' per codepoint.
  Check(Utf8ToLatin1("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E") == "???",
        "CJK codepoints fall back to '?'");

  // Malformed / overlong / surrogate UTF-8 rejected safely without garbage.
  Check(Utf8ToLatin1("A\xC0\xAF" "B") == "AB", "overlong 2-byte '/' rejected");
  Check(Utf8ToLatin1("A\xED\xA0\x80" "B") == "AB", "UTF-16 surrogate rejected");
  Check(Utf8ToLatin1("A\x80\xBF" "B") == "AB", "stray continuation bytes dropped");
  Check(Utf8ToLatin1("A\xE2\x80") == "A", "truncated sequence dropped safely");
  Check(Utf8ToLatin1("A\xC2\x85" "B") == "A?B", "C1 control mapped to '?'");
}

void TestWidescreenCameraMath() {
  using namespace simpsons::widescreen;

  const float tan_fov = std::tan(0.6f);

  // 16 stock cases: 16:9 (1280x720, 1280x360 interlaced) and 4:3 (640x480, 640x240 interlaced),
  // across both wide flags and both vertical_fov flags -> MUST be bit-for-bit identical!
  struct StockMode {
    int32_t w;
    int32_t h;
    bool interlaced;
  };
  const StockMode stock_modes[] = {
      {1280, 720, false},
      {1280, 360, true},
      {640, 480, false},
      {640, 240, true},
  };
  for (const auto& m : stock_modes) {
    for (bool wide : {false, true}) {
      for (bool vfov : {false, true}) {
        const auto orig = ComputeOriginalViewWindow(m.w, m.h, m.interlaced, wide, vfov, tan_fov);
        const float factor = wide ? 0.5625f : 0.75f;
        const auto adj = AdjustViewWindowForAspect(orig, m.w, m.h, wide, vfov, factor, true, true);
        Check(std::bit_cast<uint32_t>(adj.x) == std::bit_cast<uint32_t>(orig.x) &&
                  std::bit_cast<uint32_t>(adj.y) == std::bit_cast<uint32_t>(orig.y),
              "stock 16:9 / 4:3 framing must be bit-identical");
      }
    }
  }

  // 10 changed-aspect cases: 16:10, 21:9 (2560x1080, 3440x1440), Pixel landscape (2400x1080), 32:9.
  struct AspectMode {
    int32_t w;
    int32_t h;
  };
  const AspectMode aspect_modes[] = {
      {1280, 800},   // 16:10 (taller than 16:9 -> expands Y)
      {2560, 1080},  // 21:9 (wider -> expands X)
      {3440, 1440},  // 21:9 UWQHD
      {2400, 1080},  // Pixel landscape 20:9
      {3840, 1080},  // 32:9 super-ultrawide
  };
  const auto ref16x9 = ComputeOriginalViewWindow(1280, 720, false, true, false, tan_fov);
  for (const auto& m : aspect_modes) {
    const float aspect = float(m.w) / float(m.h);
    for (bool vfov : {false, true}) {
      const auto orig = ComputeOriginalViewWindow(m.w, m.h, false, true, vfov, tan_fov);
      const auto adj = AdjustViewWindowForAspect(orig, m.w, m.h, true, vfov, 0.5625f, true, true);
      Check(std::abs((adj.x / adj.y) - aspect) < 1e-4f,
            "adjusted view window matches exact raster aspect ratio");
      Check(adj.x + 1e-5f >= ref16x9.x && adj.y + 1e-5f >= ref16x9.y,
            "adjusted framing never crops either axis relative to 16:9 reference");
    }
  }

  // Bypass cases: disabled, split-screen/aux camera, 4:3 director flag, original_console_mode=true.
  const auto uw_orig = ComputeOriginalViewWindow(2560, 1080, false, true, false, tan_fov);
  const auto by_disabled =
      AdjustViewWindowForAspect(uw_orig, 2560, 1080, true, false, 0.5625f, false, true);
  Check(by_disabled.x == uw_orig.x && by_disabled.y == uw_orig.y, "disabled option bypasses");

  const auto by_split =
      AdjustViewWindowForAspect(uw_orig, 2560, 1080, true, false, 0.5625f, true, false);
  Check(by_split.x == uw_orig.x && by_split.y == uw_orig.y, "split-screen/aux camera bypasses");

  const auto by_43 =
      AdjustViewWindowForAspect(uw_orig, 2560, 1080, false, false, 0.75f, true, true);
  Check(by_43.x == uw_orig.x && by_43.y == uw_orig.y, "4:3 director convention bypasses");

  simpsons::SetConsoleAccurateMode(true);
  const bool enabled_in_console = !simpsons::ConsoleAccurateMode();
  const auto by_console = AdjustViewWindowForAspect(uw_orig, 2560, 1080, true, false, 0.5625f,
                                                    enabled_in_console, true);
  Check(by_console.x == uw_orig.x && by_console.y == uw_orig.y,
        "original_console_mode=true bypasses widescreen framing");
  simpsons::SetConsoleAccurateMode(false);
}

}  // namespace

int main() {
  TestRagdollCollisionFilter();
  TestCanvasUtf8Transliteration();
  TestWidescreenCameraMath();

  if (g_failures > 0) {
    std::fprintf(stderr, "ragdoll_and_ui_check: %d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
  }
  std::printf("ragdoll_and_ui_check: %d/%d checks PASSED\n", g_checks, g_checks);
  return 0;
}
