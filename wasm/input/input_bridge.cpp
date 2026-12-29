#include "input/input_bridge.h"

namespace rpcs3_wasm {

void InputBridge::UpdatePad(uint32_t index, const PadState& state) {
    if (index < kMaxPads) {
        prev_buttons_[index] = pads_[index].buttons;
        pads_[index] = state;
    }
}

PadState InputBridge::GetPad(uint32_t index) const {
    if (index < kMaxPads) {
        return pads_[index];
    }
    return PadState{};
}

uint32_t InputBridge::ConnectedCount() const {
    uint32_t count = 0;
    for (const auto& p : pads_) {
        if (p.connected) count++;
    }
    return count;
}

uint32_t InputBridge::GetPressedEdges(uint32_t index) const {
    if (index >= kMaxPads) return 0u;
    return pads_[index].buttons & ~prev_buttons_[index];
}

uint32_t InputBridge::GetReleasedEdges(uint32_t index) const {
    if (index >= kMaxPads) return 0u;
    return ~pads_[index].buttons & prev_buttons_[index];
}

void InputBridge::SetRumble(uint32_t index, uint8_t small_motor, uint8_t large_motor) {
    if (index < kMaxPads) {
        rumble_small_[index] = small_motor;
        rumble_large_[index] = large_motor;
    }
}

uint8_t InputBridge::GetRumbleSmall(uint32_t index) const {
    return (index < kMaxPads) ? rumble_small_[index] : 0u;
}

uint8_t InputBridge::GetRumbleLarge(uint32_t index) const {
    return (index < kMaxPads) ? rumble_large_[index] : 0u;
}

void InputBridge::DisconnectAll() {
    for (size_t i = 0; i < kMaxPads; ++i) {
        pads_[i] = PadState{};
        prev_buttons_[i] = 0u;
        rumble_small_[i] = 0u;
        rumble_large_[i] = 0u;
    }
}

} // namespace rpcs3_wasm
