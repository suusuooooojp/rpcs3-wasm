#pragma once

#include <cstddef>
#include <cstdint>

namespace rpcs3_wasm {

// DualShock 3 button bitmasks matching PS3 cellPad
struct PadState {
    bool connected = false;
    bool rumble_supported = false;
    uint32_t buttons = 0;
    uint8_t lx = 128;
    uint8_t ly = 128;
    uint8_t rx = 128;
    uint8_t ry = 128;
    uint8_t l2 = 0;
    uint8_t r2 = 0;
};

class InputBridge {
public:
    static constexpr size_t kMaxPads = 7; // PS3 supports up to 7 DualShock 3 controllers

    void UpdatePad(uint32_t index, const PadState& state);
    PadState GetPad(uint32_t index) const;
    void DisconnectAll();

private:
    PadState pads_[kMaxPads] = {};
};

} // namespace rpcs3_wasm
