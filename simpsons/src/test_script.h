#pragma once

#include <cstdint>

struct PPCContext;
namespace rex {
class Runtime;
}

// Scripted test runs and test location authoring (test_script.cpp,
// docs/ssim-testing.md).
namespace test_script {

void Init(rex::Runtime* runtime);
// Game thread, at the start of a frame.
void Tick(PPCContext& ctx, uint8_t* base);

}  // namespace test_script
