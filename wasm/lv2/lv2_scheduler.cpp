#include "lv2/lv2_scheduler.h"

#include <algorithm>

namespace rpcs3_wasm {

int32_t Lv2PriorityScheduler::ClampPriority(int32_t p) {
    return std::max(kMinPriority, std::min(kMaxPriority, p));
}

void Lv2PriorityScheduler::Reset() {
    std::lock_guard<std::mutex> lock(mu_);
    entries_.clear();
    active_tid_ = 0;
    seq_ = 1;
    ctx_switches_ = 0;
    preemptions_ = 0;
}

void Lv2PriorityScheduler::AddThread(uint64_t tid, int32_t priority, const PpuState& initial_ctx) {
    std::lock_guard<std::mutex> lock(mu_);
    Lv2SchedEntry e;
    e.tid = tid;
    e.priority = ClampPriority(priority);
    e.enqueue_seq = seq_++;
    e.state = Lv2SchedState::Runnable;
    e.ctx = initial_ctx;
    e.ctx.reservation_valid = false;
    entries_[tid] = std::move(e);
}

void Lv2PriorityScheduler::SetPriority(uint64_t tid, int32_t priority) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it != entries_.end()) {
        it->second.priority = ClampPriority(priority);
    }
}

void Lv2PriorityScheduler::BlockThread(uint64_t tid) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it != entries_.end() && it->second.state != Lv2SchedState::Exited) {
        it->second.state = Lv2SchedState::Blocked;
        it->second.slice_used_us = 0;
        if (active_tid_ == tid) active_tid_ = 0;
    }
}

void Lv2PriorityScheduler::WakeThread(uint64_t tid) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it != entries_.end() &&
        (it->second.state == Lv2SchedState::Blocked || it->second.state == Lv2SchedState::Sleeping)) {
        it->second.state = Lv2SchedState::Runnable;
        it->second.enqueue_seq = seq_++;
        it->second.wake_time_us = 0;
    }
}

void Lv2PriorityScheduler::SleepThreadUntil(uint64_t tid, uint64_t wake_time_us) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it != entries_.end() && it->second.state != Lv2SchedState::Exited) {
        it->second.state = Lv2SchedState::Sleeping;
        it->second.wake_time_us = wake_time_us;
        it->second.slice_used_us = 0;
        if (active_tid_ == tid) active_tid_ = 0;
    }
}

void Lv2PriorityScheduler::MarkExited(uint64_t tid) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it != entries_.end()) {
        it->second.state = Lv2SchedState::Exited;
        it->second.slice_used_us = 0;
        if (active_tid_ == tid) active_tid_ = 0;
    }
}

void Lv2PriorityScheduler::WakeExpiredSleepersLocked(uint64_t now_us) {
    for (auto& [_, e] : entries_) {
        if (e.state == Lv2SchedState::Sleeping && now_us >= e.wake_time_us) {
            e.state = Lv2SchedState::Runnable;
            e.enqueue_seq = seq_++;
            e.wake_time_us = 0;
        }
    }
}

uint64_t Lv2PriorityScheduler::PickNextLocked() const {
    const Lv2SchedEntry* best = nullptr;
    for (const auto& [_, e] : entries_) {
        if (e.state != Lv2SchedState::Runnable) continue;
        if (!best || e.priority < best->priority ||
            (e.priority == best->priority && e.enqueue_seq < best->enqueue_seq)) {
            best = &e;
        }
    }
    return best ? best->tid : 0;
}

uint64_t Lv2PriorityScheduler::Yield(uint64_t now_us) {
    std::lock_guard<std::mutex> lock(mu_);
    WakeExpiredSleepersLocked(now_us);
    if (active_tid_ != 0) {
        auto it = entries_.find(active_tid_);
        if (it != entries_.end() && it->second.state == Lv2SchedState::Running) {
            it->second.state = Lv2SchedState::Runnable;
            it->second.enqueue_seq = seq_++;
            it->second.slice_used_us = 0;
        }
    }
    const uint64_t next = PickNextLocked();
    if (next != 0) {
        if (next != active_tid_) ctx_switches_++;
        active_tid_ = next;
        entries_[next].state = Lv2SchedState::Running;
        entries_[next].slice_used_us = 0;
    } else {
        active_tid_ = 0;
    }
    return active_tid_;
}

uint64_t Lv2PriorityScheduler::Tick(uint64_t now_us, uint64_t elapsed_us, uint64_t quantum_us) {
    std::lock_guard<std::mutex> lock(mu_);
    WakeExpiredSleepersLocked(now_us);

    auto active_it = entries_.find(active_tid_);
    if (active_it != entries_.end() && active_it->second.state == Lv2SchedState::Running) {
        active_it->second.runtime_us += elapsed_us;
        active_it->second.slice_used_us += elapsed_us;

        const uint64_t candidate = PickNextLocked();
        if (candidate != 0) {
            const auto& cand_e = entries_.at(candidate);
            const bool higher_prio = cand_e.priority < active_it->second.priority;
            const bool quantum_expired =
                (cand_e.priority == active_it->second.priority) &&
                (active_it->second.slice_used_us >= quantum_us);
            if (higher_prio || quantum_expired) {
                active_it->second.state = Lv2SchedState::Runnable;
                active_it->second.enqueue_seq = seq_++;
                active_it->second.slice_used_us = 0;
                active_tid_ = candidate;
                entries_[candidate].state = Lv2SchedState::Running;
                entries_[candidate].slice_used_us = 0;
                ctx_switches_++;
                preemptions_++;
            }
        }
        return active_tid_;
    }

    const uint64_t next = PickNextLocked();
    if (next != 0) {
        if (next != active_tid_) ctx_switches_++;
        active_tid_ = next;
        entries_[next].state = Lv2SchedState::Running;
        entries_[next].slice_used_us = 0;
    } else {
        active_tid_ = 0;
    }
    return active_tid_;
}

bool Lv2PriorityScheduler::SwitchContext(uint64_t from_tid, uint64_t to_tid, PpuState& active_state) {
    std::lock_guard<std::mutex> lock(mu_);
    auto to_it = entries_.find(to_tid);
    if (to_it == entries_.end()) return false;
    auto from_it = entries_.find(from_tid);
    if (from_it != entries_.end()) {
        from_it->second.ctx = active_state;
        from_it->second.ctx.reservation_valid = false;
    }
    active_state = to_it->second.ctx;
    active_state.reservation_valid = false;
    active_tid_ = to_tid;
    ctx_switches_++;
    return true;
}

uint64_t Lv2PriorityScheduler::ActiveTid() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_tid_;
}

size_t Lv2PriorityScheduler::RunnableCount() const {
    std::lock_guard<std::mutex> lock(mu_);
    size_t count = 0;
    for (const auto& [_, e] : entries_) {
        if (e.state == Lv2SchedState::Runnable || e.state == Lv2SchedState::Running) {
            count++;
        }
    }
    return count;
}

uint64_t Lv2PriorityScheduler::ContextSwitchCount() const {
    std::lock_guard<std::mutex> lock(mu_);
    return ctx_switches_;
}

uint64_t Lv2PriorityScheduler::PreemptionCount() const {
    std::lock_guard<std::mutex> lock(mu_);
    return preemptions_;
}

bool Lv2PriorityScheduler::GetEntry(uint64_t tid, Lv2SchedEntry& out) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(tid);
    if (it == entries_.end()) return false;
    out = it->second;
    return true;
}

} // namespace rpcs3_wasm
