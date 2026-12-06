// Handwritten mid-function native GPU overrides extracted from generated
// translation units so simpsons/generated/default/ stays 100% pure codegen.
#pragma once

#include <cstdint>

struct PPCContext;

namespace simpsons::native_gpu_overrides {

void Run_sub_8244C450(PPCContext& ctx, uint8_t* base);
void Run_sub_8244C970(PPCContext& ctx, uint8_t* base);
void Run_sub_8244CF78(PPCContext& ctx, uint8_t* base);
void Run_sub_8244D360(PPCContext& ctx, uint8_t* base);
void Run_sub_8244D7B8(PPCContext& ctx, uint8_t* base);
void Run_sub_8244DC30(PPCContext& ctx, uint8_t* base);
void Run_sub_824529C0(PPCContext& ctx, uint8_t* base);
void Run_sub_82455570(PPCContext& ctx, uint8_t* base);
void Run_sub_82463E60(PPCContext& ctx, uint8_t* base);
void Run_sub_8246AEF0(PPCContext& ctx, uint8_t* base);
void Run_sub_8246AF58(PPCContext& ctx, uint8_t* base);
void Run_sub_8246C750(PPCContext& ctx, uint8_t* base);
void Run_sub_8245F6B0(PPCContext& ctx, uint8_t* base);
void Run_sub_8245F810(PPCContext& ctx, uint8_t* base);
void Run_sub_8245FA00(PPCContext& ctx, uint8_t* base);

}  // namespace simpsons::native_gpu_overrides
