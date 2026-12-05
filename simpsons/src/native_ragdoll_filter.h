#pragma once

#include <cstdint>

namespace native_ragdoll {

// Havok collision filter parameters for native ragdoll limbs, derived directly
// from the game's pair filter (sub_827A4D50) and layer-mask reader (sub_827A4C48).
//
// In sub_827A4C48, bit 0 (layer 0) is unconditionally ORed into every filter's
// layer mask (`ori r3, r11, 1`). Placing ragdoll bodies on layer 0 with
// mask1 = UINT32_MAX caused them to match the AI partner's Interactable Sensor
// phantom (sub_829FA840: layer = 26, layerMask = 1 << 25). Because ragdoll
// bodies do not carry Havok entity property 8192, sub_829FB058 passed r31 = 0
// into sub_82A00280(NULL, partner), dereferencing guest address 0x00000014.
//
// Placing ragdoll bodies on the character/dynamic layer (layer 4) with
// interactable (25) and interactable-sensor (26) bits cleared prevents sensor
// phantoms from collecting unowned ragdoll limbs while preserving full world,
// prop, and character collision (and same-group self-collision exclusion).
inline constexpr uint32_t kRagdollSubsystemBits = 992u;  // 0x3E0 (subsystem 31)
inline constexpr uint32_t kInteractableLayer = 25u;
inline constexpr uint32_t kInteractableSensorLayer = 26u;
inline constexpr uint32_t kRagdollCollisionLayer = 4u;
inline constexpr uint32_t kRagdollCollisionLayerMask =
    ~(uint32_t(1) << kInteractableLayer) & ~(uint32_t(1) << kInteractableSensorLayer);
inline constexpr uint32_t kRagdollCollisionSubMask = UINT32_MAX;

struct CollisionFilterRecord {
  uint32_t layer = 0;      // 0..31
  uint32_t group = 0;      // 0..4095
  uint32_t layer_mask = 0; // +4 in 20-byte filter struct
  uint32_t sub_mask = 0;   // +8 in 20-byte filter struct
};

inline constexpr uint32_t EncodeFilterWord0(uint32_t layer, uint32_t group) noexcept {
  return ((group & 0xFFFu) << 16) | kRagdollSubsystemBits | (layer & 0x1Fu);
}

// Mirrors sub_827A4D50's symmetric layer-mask and same-group checks (including
// sub_827A4C48's unconditional `| 1` on every filter's layer mask).
inline constexpr bool FilterAllowsPair(const CollisionFilterRecord& a,
                                       const CollisionFilterRecord& b) noexcept {
  const uint32_t mask_a = a.layer_mask | 1u;
  const uint32_t mask_b = b.layer_mask | 1u;
  if (((uint32_t(1) << (b.layer & 0x1Fu)) & mask_a) == 0) {
    return false;
  }
  if (((uint32_t(1) << (a.layer & 0x1Fu)) & mask_b) == 0) {
    return false;
  }
  if ((a.sub_mask & b.sub_mask) == 0) {
    return false;
  }
  if (a.group != 0 && a.group == b.group) {
    return false;
  }
  return true;
}

}  // namespace native_ragdoll
