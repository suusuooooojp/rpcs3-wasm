#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>

namespace rpcs3_wasm {

// Stateful cellGcmSys command FIFO ring, RSX label array, and flip queue.
class HleGcmFifoState {
public:
    static constexpr size_t kLabelCount = 256;
    static constexpr size_t kMaxQueuedFlips = 8;

    struct FlipEntry {
        uint32_t buffer_id = 0;
        uint32_t mode = 0;
        uint64_t flip_id = 0;
    };

    void Reset() {
        io_begin_ = 0;
        io_end_ = 0;
        put_ = 0;
        get_ = 0;
        ref_ = 0;
        flip_status_ = 0;
        next_flip_id_ = 1;
        labels_.fill(0);
        flip_queue_.clear();
    }

    bool InitFifo(uint32_t begin_addr, uint32_t size_bytes) {
        if (size_bytes < 16u || (begin_addr & 3u) != 0u) return false;
        io_begin_ = begin_addr;
        io_end_ = begin_addr + size_bytes;
        put_ = begin_addr;
        get_ = begin_addr;
        ref_ = 0;
        return true;
    }

    bool SetPut(uint32_t addr) {
        if (addr < io_begin_ || addr >= io_end_) return false;
        put_ = addr;
        return true;
    }

    bool AdvanceGet(uint32_t addr) {
        if (addr < io_begin_ || addr >= io_end_) return false;
        get_ = addr;
        return true;
    }

    uint32_t Get() const { return get_; }
    uint32_t Put() const { return put_; }
    uint32_t Ref() const { return ref_; }
    void SetRef(uint32_t ref) { ref_ = ref; }

    void WriteLabel(uint32_t index, uint32_t value) {
        if (index < kLabelCount) labels_[index] = value;
    }

    uint32_t ReadLabel(uint32_t index) const {
        return (index < kLabelCount) ? labels_[index] : 0u;
    }

    bool QueueFlip(uint32_t buffer_id, uint32_t mode = 0) {
        if (flip_queue_.size() >= kMaxQueuedFlips) return false;
        flip_queue_.push_back(FlipEntry{buffer_id, mode, next_flip_id_++});
        flip_status_ = 1u; // Flip pending
        return true;
    }

    bool CompleteNextFlip(FlipEntry& out) {
        if (flip_queue_.empty()) {
            flip_status_ = 0u;
            return false;
        }
        out = flip_queue_.front();
        flip_queue_.pop_front();
        flip_status_ = flip_queue_.empty() ? 0u : 1u;
        return true;
    }

    uint32_t FlipStatus() const { return flip_status_; }
    size_t PendingFlipCount() const { return flip_queue_.size(); }

private:
    uint32_t io_begin_ = 0;
    uint32_t io_end_ = 0;
    uint32_t put_ = 0;
    uint32_t get_ = 0;
    uint32_t ref_ = 0;
    uint32_t flip_status_ = 0;
    uint64_t next_flip_id_ = 1;
    std::array<uint32_t, kLabelCount> labels_ = {};
    std::deque<FlipEntry> flip_queue_;
};

// Stateful cellSpurs workload/task scheduler supporting priority-based dispatch.
class HleSpursScheduler {
public:
    enum class WorkloadState : uint8_t {
        Idle = 0,
        Ready,
        Running,
        Finished,
    };

    struct SpuJobImage {
        bool valid = false;
        uint32_t entry_pc = 0;
        uint32_t main_addr = 0;
        uint32_t size = 0;
        uint32_t ls_load_addr = 0;
        uint64_t arg = 0;
    };

    struct Workload {
        uint32_t id = 0;
        std::string name;
        uint8_t priority = 8; // 0 = highest, 15 = lowest
        uint32_t ready_count = 0;
        uint32_t completed_runs = 0;
        uint32_t last_stop_code = 0;
        uint64_t last_insns = 0;
        WorkloadState state = WorkloadState::Idle;
        SpuJobImage job;
    };

    void Reset() {
        workloads_.clear();
        next_id_ = 1;
    }

    uint32_t AddWorkload(const std::string& name, uint8_t priority) {
        const uint32_t id = next_id_++;
        Workload w;
        w.id = id;
        w.name = name;
        w.priority = (priority > 15u) ? 15u : priority;
        w.state = WorkloadState::Idle;
        workloads_[id] = std::move(w);
        return id;
    }

    bool SetJobImage(uint32_t id, uint32_t main_addr, uint32_t size,
                     uint32_t ls_load_addr, uint32_t entry_pc, uint64_t arg = 0) {
        auto it = workloads_.find(id);
        if (it == workloads_.end() || size == 0 || (ls_load_addr + size) > 256u * 1024u) return false;
        it->second.job = SpuJobImage{true, entry_pc, main_addr, size, ls_load_addr, arg};
        return true;
    }

    bool SignalReady(uint32_t id, uint32_t count = 1u) {
        auto it = workloads_.find(id);
        if (it == workloads_.end()) return false;
        it->second.ready_count += count;
        if (it->second.state == WorkloadState::Idle || it->second.state == WorkloadState::Finished) {
            it->second.state = WorkloadState::Ready;
        }
        return true;
    }

    // Pick and run the highest-priority ready workload (returns workload ID or 0).
    uint32_t DispatchNext() {
        Workload* best = FindBestReady();
        if (!best) return 0u;
        best->state = WorkloadState::Running;
        best->ready_count--;
        best->completed_runs++;
        best->state = (best->ready_count > 0u) ? WorkloadState::Ready : WorkloadState::Finished;
        return best->id;
    }

    // Execute the highest-priority ready SPURS workload as a real SPU job inside 256 KiB LS.
    // Copies job binary from main_mem -> SPU Local Store, sets r3=arg, runs SpuInterpreter,
    // returns workload ID (0 if none ready).
    template <typename SpuT>
    uint32_t DispatchNextJob(SpuT& spu, uint8_t* main_mem, uint32_t main_mem_size,
                             uint64_t max_insns, uint32_t& out_stop_code) {
        out_stop_code = 0;
        Workload* best = FindBestReady();
        if (!best) return 0u;
        best->state = WorkloadState::Running;
        best->ready_count--;

        if (best->job.valid && main_mem &&
            static_cast<uint64_t>(best->job.main_addr) + best->job.size <= main_mem_size) {
            spu.Reset();
            spu.AttachMainMemory(main_mem, main_mem_size);
            spu.LoadLocalStore(best->job.ls_load_addr, main_mem + best->job.main_addr, best->job.size);
            spu.State().pc = best->job.entry_pc;
            spu.State().gpr[3].u32[0] = static_cast<uint32_t>(best->job.arg & 0xFFFFFFFFu);
            spu.State().gpr[3].u32[1] = static_cast<uint32_t>((best->job.arg >> 32) & 0xFFFFFFFFu);
            const uint64_t ran = spu.Run(max_insns);
            best->last_insns = ran;
            best->last_stop_code = spu.State().stop_code;
            out_stop_code = best->last_stop_code;
        }

        best->completed_runs++;
        best->state = (best->ready_count > 0u) ? WorkloadState::Ready : WorkloadState::Finished;
        return best->id;
    }

    bool GetWorkload(uint32_t id, Workload& out) const {
        auto it = workloads_.find(id);
        if (it == workloads_.end()) return false;
        out = it->second;
        return true;
    }

    size_t WorkloadCount() const { return workloads_.size(); }

private:
    Workload* FindBestReady() {
        Workload* best = nullptr;
        for (auto& [_, w] : workloads_) {
            if (w.state != WorkloadState::Ready || w.ready_count == 0u) continue;
            if (!best || w.priority < best->priority ||
                (w.priority == best->priority && w.id < best->id)) {
                best = &w;
            }
        }
        return best;
    }
    uint32_t next_id_ = 1;
    std::unordered_map<uint32_t, Workload> workloads_;
};

} // namespace rpcs3_wasm
