#include "platform/memory_budget.h"

#include <algorithm>

namespace rpcs3_wasm {

MemoryBudget& MemoryBudget::Instance() {
    static MemoryBudget instance;
    return instance;
}

void MemoryBudget::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& b : bytes_) {
        b = 0;
    }
    evictions_triggered_ = 0;
    status_.store(static_cast<uint32_t>(MemoryStatus::Normal), std::memory_order_relaxed);
    stop_requested_.store(false, std::memory_order_relaxed);
}

void MemoryBudget::ClearEvictionCallbacks() {
    std::lock_guard<std::mutex> lock(mutex_);
    eviction_callbacks_.clear();
}

void MemoryBudget::RegisterEvictionCallback(const std::string& name, EvictionCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : eviction_callbacks_) {
        if (entry.name == name) {
            entry.cb = std::move(cb);
            return;
        }
    }
    eviction_callbacks_.push_back({name, std::move(cb)});
}

void MemoryBudget::UnregisterEvictionCallback(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    eviction_callbacks_.erase(
        std::remove_if(eviction_callbacks_.begin(), eviction_callbacks_.end(),
                       [&](const CallbackEntry& e) { return e.name == name; }),
        eviction_callbacks_.end());
}

uint64_t MemoryBudget::TotalTrackedBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];
}

void MemoryBudget::EvaluateThresholdsLocked() {
    const uint64_t total = bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];
    if (total >= kMemoryLimitBytes) {
        status_.store(static_cast<uint32_t>(MemoryStatus::CriticalStop), std::memory_order_relaxed);
        stop_requested_.store(true, std::memory_order_relaxed);
    } else if (total >= kMemoryThrottleThreshold) {
        status_.store(static_cast<uint32_t>(MemoryStatus::Throttle95), std::memory_order_relaxed);
    } else if (total >= kMemoryEvictThreshold) {
        status_.store(static_cast<uint32_t>(MemoryStatus::Evicting90), std::memory_order_relaxed);
    } else if (total >= kMemoryWarningThreshold) {
        status_.store(static_cast<uint32_t>(MemoryStatus::Warning80), std::memory_order_relaxed);
    } else {
        status_.store(static_cast<uint32_t>(MemoryStatus::Normal), std::memory_order_relaxed);
    }
}

bool MemoryBudget::TryReserve(MemoryCategory category, uint64_t bytes) {
    std::vector<EvictionCallback> cbs_to_run;
    uint64_t bytes_needed = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t idx = static_cast<size_t>(category);
        const uint64_t total = bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];

        if (total + bytes < total) {
            // Overflow guard
            status_.store(static_cast<uint32_t>(MemoryStatus::CriticalStop), std::memory_order_relaxed);
            stop_requested_.store(true, std::memory_order_relaxed);
            return false;
        }

        const uint64_t projected = total + bytes;
        if (projected <= kMemoryEvictThreshold) {
            bytes_[idx] += bytes;
            EvaluateThresholdsLocked();
            return true;
        }

        // Above 90%: schedule eviction callbacks outside lock to prevent deadlock
        bytes_needed = projected > kMemoryWarningThreshold
            ? (projected - kMemoryWarningThreshold)
            : bytes;
        evictions_triggered_++;
        cbs_to_run.reserve(eviction_callbacks_.size());
        for (const auto& entry : eviction_callbacks_) {
            if (entry.cb) cbs_to_run.push_back(entry.cb);
        }
    }

    uint64_t freed_total = 0;
    for (const auto& cb : cbs_to_run) {
        if (freed_total >= bytes_needed) break;
        freed_total += cb(bytes_needed - freed_total);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const size_t idx = static_cast<size_t>(category);
    const uint64_t total = bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];
    const uint64_t projected = total + bytes;

    if (projected > kMemoryLimitBytes) {
        status_.store(static_cast<uint32_t>(MemoryStatus::CriticalStop), std::memory_order_relaxed);
        stop_requested_.store(true, std::memory_order_relaxed);
        return false;
    }

    // At 95%+, throttle non-essential cache/GPU allocations instead of pushing to OOM.
    if (projected > kMemoryThrottleThreshold &&
        (category == MemoryCategory::EmulatorCache || category == MemoryCategory::GpuResource)) {
        status_.store(static_cast<uint32_t>(MemoryStatus::Throttle95), std::memory_order_relaxed);
        return false;
    }

    bytes_[idx] += bytes;
    EvaluateThresholdsLocked();
    return true;
}

void MemoryBudget::SetObservedBytes(MemoryCategory category, uint64_t bytes) {
    std::vector<EvictionCallback> cbs_to_run;
    uint64_t bytes_needed = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        bytes_[static_cast<size_t>(category)] = bytes;
        const uint64_t total = bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];
        if (total >= kMemoryEvictThreshold) {
            evictions_triggered_++;
            bytes_needed = total - kMemoryWarningThreshold;
            for (const auto& entry : eviction_callbacks_) {
                if (entry.cb) cbs_to_run.push_back(entry.cb);
            }
        }
        EvaluateThresholdsLocked();
    }

    if (!cbs_to_run.empty()) {
        uint64_t freed_total = 0;
        for (const auto& cb : cbs_to_run) {
            if (freed_total >= bytes_needed) break;
            freed_total += cb(bytes_needed - freed_total);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        EvaluateThresholdsLocked();
    }
}

void MemoryBudget::Release(MemoryCategory category, uint64_t bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& slot = bytes_[static_cast<size_t>(category)];
    slot = (bytes >= slot) ? 0 : (slot - bytes);
    EvaluateThresholdsLocked();
}

uint64_t MemoryBudget::EvictTo(uint64_t target_bytes) {
    std::vector<EvictionCallback> cbs_to_run;
    uint64_t needed = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint64_t total = bytes_[0] + bytes_[1] + bytes_[2] + bytes_[3];
        if (total <= target_bytes) return 0;
        needed = total - target_bytes;
        evictions_triggered_++;
        for (const auto& entry : eviction_callbacks_) {
            if (entry.cb) cbs_to_run.push_back(entry.cb);
        }
    }

    uint64_t freed = 0;
    for (const auto& cb : cbs_to_run) {
        if (freed >= needed) break;
        freed += cb(needed - freed);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    EvaluateThresholdsLocked();
    return freed;
}

MemorySnapshot MemoryBudget::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MemorySnapshot snap;
    snap.wasm_bytes = bytes_[static_cast<size_t>(MemoryCategory::WasmLinear)];
    snap.js_bytes = bytes_[static_cast<size_t>(MemoryCategory::JavaScript)];
    snap.gpu_bytes = bytes_[static_cast<size_t>(MemoryCategory::GpuResource)];
    snap.cache_bytes = bytes_[static_cast<size_t>(MemoryCategory::EmulatorCache)];
    snap.total_tracked_bytes = snap.wasm_bytes + snap.js_bytes + snap.gpu_bytes + snap.cache_bytes;
    snap.limit_bytes = kMemoryLimitBytes;
    snap.warning_bytes = kMemoryWarningThreshold;
    snap.evict_bytes = kMemoryEvictThreshold;
    snap.evictions_triggered = evictions_triggered_;
    snap.utilization_percent = (static_cast<double>(snap.total_tracked_bytes) /
                                static_cast<double>(kMemoryLimitBytes)) * 100.0;
    snap.status = static_cast<MemoryStatus>(status_.load(std::memory_order_relaxed));
    return snap;
}

MemoryStatus MemoryBudget::GetStatus() const {
    return static_cast<MemoryStatus>(status_.load(std::memory_order_relaxed));
}

uint64_t MemoryBudget::GetRemainingBytes() const {
    const uint64_t used = TotalTrackedBytes();
    return (used >= kMemoryLimitBytes) ? 0ULL : (kMemoryLimitBytes - used);
}

bool MemoryBudget::IsWithinBudget(uint64_t additional_bytes) const {
    const uint64_t used = TotalTrackedBytes();
    return additional_bytes <= GetRemainingBytes() && (used + additional_bytes) <= kMemoryLimitBytes;
}

} // namespace rpcs3_wasm
