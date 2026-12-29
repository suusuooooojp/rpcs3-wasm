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
    uint32_t ConnectedCount() const;
    uint32_t GetPressedEdges(uint32_t index) const;
    uint32_t GetReleasedEdges(uint32_t index) const;
    void SetRumble(uint32_t index, uint8_t small_motor, uint8_t large_motor);
    uint8_t GetRumbleSmall(uint32_t index) const;
    uint8_t GetRumbleLarge(uint32_t index) const;
    void DisconnectAll();

private:
    PadState pads_[kMaxPads] = {};
    uint32_t prev_buttons_[kMaxPads] = {};
    uint8_t rumble_small_[kMaxPads] = {};
    uint8_t rumble_large_[kMaxPads] = {};
};

} // namespace rpcs3_wasm
