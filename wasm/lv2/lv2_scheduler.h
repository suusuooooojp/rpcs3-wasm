#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm {

enum class Lv2SchedState : uint8_t {
    Runnable = 0,
    Running,
    Blocked,
    Sleeping,
    Exited,
};

struct Lv2SchedEntry {
    uint64_t tid = 0;
    int32_t  priority = 1000;      // 0 = highest, 3071 = lowest (PS3 sys_ppu_thread spec)
    uint64_t enqueue_seq = 0;      // FIFO tie-breaker within equal priority
    uint64_t wake_time_us = 0;     // Valid when state == Sleeping
    uint64_t runtime_us = 0;       // Accumulated execution time
    uint64_t slice_used_us = 0;    // Time used in current quantum
    Lv2SchedState state = Lv2SchedState::Runnable;
    PpuState ctx = {};
};

// Priority-ordered preemptive LV2 PPU thread scheduler with round-robin fairness.
class Lv2PriorityScheduler {
public:
    static constexpr int32_t kMinPriority = 0;
    static constexpr int32_t kMaxPriority = 3071;
    static constexpr uint64_t kDefaultQuantumUs = 1000; // 1 ms slice

    void Reset();

    void AddThread(uint64_t tid, int32_t priority, const PpuState& initial_ctx);
    void SetPriority(uint64_t tid, int32_t priority);
    void BlockThread(uint64_t tid);
    void WakeThread(uint64_t tid);
    void SleepThreadUntil(uint64_t tid, uint64_t wake_time_us);
    void MarkExited(uint64_t tid);

    // Yield current thread to the back of its priority queue and select next runnable thread.
    uint64_t Yield(uint64_t now_us);

    // Advance scheduler clock, wake expired sleepers, preempt if higher-priority thread is ready
    // or current quantum elapsed, and return the active TID (0 if none runnable).
    uint64_t Tick(uint64_t now_us, uint64_t elapsed_us, uint64_t quantum_us = kDefaultQuantumUs);

    // Save active PpuState and load the next thread's PpuState (clears LL/SC reservation).
    bool SwitchContext(uint64_t from_tid, uint64_t to_tid, PpuState& active_state);

    uint64_t ActiveTid() const;
    size_t RunnableCount() const;
    uint64_t ContextSwitchCount() const;
    uint64_t PreemptionCount() const;
    bool GetEntry(uint64_t tid, Lv2SchedEntry& out) const;

private:
    static int32_t ClampPriority(int32_t p);
    uint64_t PickNextLocked() const;
    void WakeExpiredSleepersLocked(uint64_t now_us);

    mutable std::mutex mu_;
    std::unordered_map<uint64_t, Lv2SchedEntry> entries_;
    uint64_t active_tid_ = 0;
    uint64_t seq_ = 1;
    uint64_t ctx_switches_ = 0;
    uint64_t preemptions_ = 0;
};

} // namespace rpcs3_wasm
