#include "graphics/rsx_webgpu/rsx_query.h"

namespace rpcs3_wasm::rsx {

void RsxQueryManager::WriteReport(uint32_t offset, RsxQueryType type, uint64_t value) {
    RsxQueryResult res;
    res.type = type;
    res.value = value;
    res.hardware_backed = (type == RsxQueryType::Timestamp) ? timestamp_supported_ : false;
    res.valid = true;
    reports_[offset] = res;
}

RsxQueryResult RsxQueryManager::ReadReport(uint32_t offset) const {
    auto it = reports_.find(offset);
    return it == reports_.end() ? RsxQueryResult{} : it->second;
}

void RsxQueryManager::ClearReport(uint32_t offset) {
    reports_.erase(offset);
}

void RsxQueryManager::Reset() {
    reports_.clear();
}

} // namespace rpcs3_wasm::rsx
