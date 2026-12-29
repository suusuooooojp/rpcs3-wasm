#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace rpcs3_wasm {

// Application-managed memory budget ceiling: 2.3 GB (decimal, per specification)
inline constexpr uint64_t kMemoryLimitBytes        = 2'300'000'000ULL;
inline constexpr uint64_t kMemoryWarningThreshold  = (kMemoryLimitBytes * 80ULL) / 100ULL; // 1,840,000,000
inline constexpr uint64_t kMemoryEvictThreshold    = (kMemoryLimitBytes * 90ULL) / 100ULL; // 2,070,000,000
inline constexpr uint64_t kMemoryThrottleThreshold = (kMemoryLimitBytes * 95ULL) / 100ULL; // 2,185,000,000

// Sub-budget caps inside WASM linear memory / GPU / caches
inline constexpr uint64_t kWasmInitialMemoryBytes = 64ULL * 1024ULL * 1024ULL;   // 64 MiB
inline constexpr uint64_t kWasmMaxMemoryBytes     = 2048ULL * 1024ULL * 1024ULL; // 2 GiB (<= 2.3 GB total)
inline constexpr uint64_t kDefaultGpuBudgetBytes  = 192ULL * 1024ULL * 1024ULL;  // 192 MiB soft cap
inline constexpr uint64_t kDefaultCacheCapBytes   = 64ULL * 1024ULL * 1024ULL;   // 64 MiB soft cap

enum class MemoryCategory : uint32_t {
    WasmLinear = 0,
    JavaScript = 1,
    GpuResource = 2,
    EmulatorCache = 3,
    Count = 4
};

enum class MemoryStatus : uint32_t {
    Normal = 0,
    Warning80 = 1,
    Evicting90 = 2,
    Throttle95 = 3,
    CriticalStop = 4
};

struct MemorySnapshot {
    uint64_t wasm_bytes = 0;
    uint64_t js_bytes = 0;
    uint64_t gpu_bytes = 0;
    uint64_t cache_bytes = 0;
    uint64_t total_tracked_bytes = 0;
    uint64_t limit_bytes = kMemoryLimitBytes;
    uint64_t warning_bytes = kMemoryWarningThreshold;
    uint64_t evict_bytes = kMemoryEvictThreshold;
    uint64_t evictions_triggered = 0;
    double utilization_percent = 0.0;
    MemoryStatus status = MemoryStatus::Normal;
};

using EvictionCallback = std::function<uint64_t(uint64_t bytes_needed)>;

// Thread-safe memory budget manager enforcing the 2.3 GB cap.
class MemoryBudget {
public:
    static MemoryBudget& Instance();

    void Reset();
    void ClearEvictionCallbacks();

    // Register a cache/resource eviction callback invoked when utilization reaches 90%.
    void RegisterEvictionCallback(const std::string& name, EvictionCallback cb);
    void UnregisterEvictionCallback(const std::string& name);

    // Attempt to reserve bytes in a given category. Returns false if doing so
    // would exceed kMemoryLimitBytes even after eviction attempts.
    bool TryReserve(MemoryCategory category, uint64_t bytes);

    // Force-set an externally observed category total (e.g., WASM heap size or JS heap estimate).
    void SetObservedBytes(MemoryCategory category, uint64_t bytes);

    // Release bytes from a category (saturates at 0).
    void Release(MemoryCategory category, uint64_t bytes);

    // Trigger cache eviction until total <= target_bytes or no more bytes can be freed.
    uint64_t EvictTo(uint64_t target_bytes);

    MemorySnapshot GetSnapshot() const;
    MemoryStatus GetStatus() const;
    bool ShouldStopSafely() const { return stop_requested_.load(std::memory_order_relaxed); }

    uint64_t TotalTrackedBytes() const;
    uint64_t GetRemainingBytes() const;
    bool IsWithinBudget(uint64_t additional_bytes) const;

private:
    MemoryBudget() = default;

    void EvaluateThresholdsLocked();

    mutable std::mutex mutex_;
    uint64_t bytes_[static_cast<size_t>(MemoryCategory::Count)] = {0, 0, 0, 0};
    uint64_t evictions_triggered_ = 0;
    std::atomic<uint32_t> status_{static_cast<uint32_t>(MemoryStatus::Normal)};
    std::atomic<bool> stop_requested_{false};

    struct CallbackEntry {
        std::string name;
        EvictionCallback cb;
    };
    std::vector<CallbackEntry> eviction_callbacks_;
};

} // namespace rpcs3_wasm
