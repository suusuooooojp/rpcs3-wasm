#pragma once

#include <cstdint>
#include <unordered_map>

namespace rpcs3_wasm::rsx {

enum class RsxQueryType : uint32_t {
    ZPassPixelCount = 1,
    ZCullStats = 2,
    Timestamp = 3
};

struct RsxQueryResult {
    RsxQueryType type = RsxQueryType::ZPassPixelCount;
    uint64_t value = 0;
    bool hardware_backed = false;
    bool valid = false;
};

class RsxQueryManager {
public:
    void SetTimestampQuerySupported(bool supported) { timestamp_supported_ = supported; }
    bool IsTimestampQuerySupported() const { return timestamp_supported_; }

    void WriteReport(uint32_t offset, RsxQueryType type, uint64_t value);
    RsxQueryResult ReadReport(uint32_t offset) const;
    void ClearReport(uint32_t offset);
    void Reset();

private:
    bool timestamp_supported_ = false;
    std::unordered_map<uint32_t, RsxQueryResult> reports_;
};

} // namespace rpcs3_wasm::rsx
