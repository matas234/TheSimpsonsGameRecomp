/**
 * @file        tests/unit/system/xex_verification_test.cpp
 * @brief       Unit tests for boot-time XEX identity & truncation validation
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/user_module.h>

using rex::X_STATUS;

namespace {

constexpr const char* kSimpsonsSha256 =
    "71d99dad06be1b512fc3058123b84fdad71339205a7e9249058ac5e34a82a231";
constexpr uint32_t kSimpsonsTitleId = 0x45410809u;
constexpr uint32_t kSimpsonsImageBase = 0x82000000u;
constexpr uint32_t kSimpsonsImageSize = 0x00EC0000u;
constexpr uint32_t kSimpsonsEntryPoint = 0x82432280u;

rex::PPCImageInfo MakeExpectedSimpsonsInfo() {
  return rex::PPCImageInfo{
      .code_base = 0x82230000u,
      .code_size = 0x00A93CE4u,
      .image_base = kSimpsonsImageBase,
      .image_size = kSimpsonsImageSize,
      .func_mappings = nullptr,
      .rexcrt_heap = false,
      .register_modules = nullptr,
      .xex_sha256 = kSimpsonsSha256,
      .expected_title_id = kSimpsonsTitleId,
      .expected_entry_point = kSimpsonsEntryPoint,
  };
}

rex::Runtime::XexValidationInfo MakeMatchingActual() {
  return rex::Runtime::XexValidationInfo{
      .image_base = kSimpsonsImageBase,
      .image_size = kSimpsonsImageSize,
      .title_id = kSimpsonsTitleId,
      .entry_point = kSimpsonsEntryPoint,
      .sha256 = kSimpsonsSha256,
  };
}

}  // namespace

TEST_CASE("XEX verification: accepts exact USA retail identity (case-insensitive SHA-256)",
          "[runtime][xex]") {
  const auto expected = MakeExpectedSimpsonsInfo();
  auto actual = MakeMatchingActual();
  std::string err;

  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_SUCCESS);
  CHECK(err.empty());

  // Uppercase SHA-256 hex should also match cleanly.
  actual.sha256 = "71D99DAD06BE1B512FC3058123B84FDAD71339205A7E9249058AC5E34A82A231";
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_SUCCESS);
}

TEST_CASE("XEX verification: rejects modified XEX (SHA-256 mismatch)", "[runtime][xex]") {
  const auto expected = MakeExpectedSimpsonsInfo();
  auto actual = MakeMatchingActual();
  // Flip one hex digit to simulate a 1-bit modified default.xex.
  actual.sha256[0] = '8';

  std::string err;
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_INVALID_IMAGE_FORMAT);
  CHECK(err.find("SHA-256") != std::string::npos);
}

TEST_CASE("XEX verification: rejects EU / wrong-region build with same Title ID",
          "[runtime][xex]") {
  const auto expected = MakeExpectedSimpsonsInfo();
  auto actual = MakeMatchingActual();
  actual.image_size = 0x00EE0000u;  // Different loaded image size (e.g. PAL/EU build)
  actual.sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

  std::string err;
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_INVALID_IMAGE_FORMAT);
  CHECK(err.find("image_size") != std::string::npos);

  // Same image_size but different entry point.
  actual.image_size = kSimpsonsImageSize;
  actual.entry_point = 0x82432300u;
  err.clear();
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_INVALID_IMAGE_FORMAT);
  CHECK(err.find("entry_point") != std::string::npos);
}

TEST_CASE("XEX verification: rejects wrong Title ID and wrong image_base", "[runtime][xex]") {
  const auto expected = MakeExpectedSimpsonsInfo();
  auto actual = MakeMatchingActual();
  actual.title_id = 0x4D5307E6u;  // Different Xbox 360 title

  std::string err;
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_INVALID_IMAGE_FORMAT);
  CHECK(err.find("Title ID") != std::string::npos);

  actual = MakeMatchingActual();
  actual.image_base = 0x82010000u;
  err.clear();
  CHECK(rex::Runtime::VerifyXexIdentity(expected, actual, &err) == X_STATUS_INVALID_IMAGE_FORMAT);
  CHECK(err.find("image_base") != std::string::npos);
}

TEST_CASE("XEX verification: optional fields allow legacy PPCImageInfo without SHA-256",
          "[runtime][xex]") {
  rex::PPCImageInfo legacy{};
  legacy.image_base = kSimpsonsImageBase;
  legacy.image_size = kSimpsonsImageSize;

  auto actual = MakeMatchingActual();
  actual.sha256 = "0000000000000000000000000000000000000000000000000000000000000000";
  std::string err;
  CHECK(rex::Runtime::VerifyXexIdentity(legacy, actual, &err) == X_STATUS_SUCCESS);
}

TEST_CASE("XEX verification: UserModule::LoadFromMemory safely rejects truncated/corrupt XEX",
          "[runtime][xex]") {
  rex::InitLogging();
  rex::Runtime runtime({}, {}, {}, {});
  rex::RuntimeConfig cfg{};
  cfg.tool_mode = true;
  REQUIRE(runtime.Setup(std::move(cfg)) == X_STATUS_SUCCESS);

  // 1. Empty buffer.
  {
    auto mod = rex::system::object_ref<rex::system::UserModule>(
        new rex::system::UserModule(runtime.kernel_state()));
    CHECK(mod->LoadFromMemory(nullptr, 0) == X_STATUS_INVALID_IMAGE_FORMAT);
  }

  // 2. 2-byte truncated buffer.
  {
    const uint8_t tiny[2] = {'X', 'E'};
    auto mod = rex::system::object_ref<rex::system::UserModule>(
        new rex::system::UserModule(runtime.kernel_state()));
    CHECK(mod->LoadFromMemory(tiny, sizeof(tiny)) == X_STATUS_INVALID_IMAGE_FORMAT);
  }

  // 3. Garbage magic.
  {
    const uint8_t garbage[64] = {'N', 'O', 'P', 'E'};
    auto mod = rex::system::object_ref<rex::system::UserModule>(
        new rex::system::UserModule(runtime.kernel_state()));
    CHECK(XFAILED(mod->LoadFromMemory(garbage, sizeof(garbage))));
  }

  // 4. Truncated XEX2 header claiming header_size = 0x3000 inside a 32-byte buffer.
  {
    std::array<uint8_t, 32> trunc{};
    trunc[0] = 'X';
    trunc[1] = 'E';
    trunc[2] = 'X';
    trunc[3] = '2';
    // header_size (offset 8, big-endian) = 0x00003000
    trunc[10] = 0x30;
    // security_offset (offset 16, big-endian) = 0x00000098
    trunc[19] = 0x98;
    // header_count (offset 20, big-endian) = 16
    trunc[23] = 0x10;
    auto mod = rex::system::object_ref<rex::system::UserModule>(
        new rex::system::UserModule(runtime.kernel_state()));
    CHECK(XFAILED(mod->LoadFromMemory(trunc.data(), trunc.size())));
  }

  runtime.Shutdown();
}
