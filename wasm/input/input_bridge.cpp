#include "input/input_bridge.h"

namespace rpcs3_wasm {

void InputBridge::UpdatePad(uint32_t index, const PadState& state) {
    if (index < kMaxPads) {
        pads_[index] = state;
    }
}

PadState InputBridge::GetPad(uint32_t index) const {
    if (index < kMaxPads) {
        return pads_[index];
    }
    return PadState{};
}

void InputBridge::DisconnectAll() {
    for (auto& p : pads_) {
        p = PadState{};
    }
}

} // namespace rpcs3_wasm
