#pragma once

#include "cpu/ppu_interpreter.h"
#include "cpu/spu_interpreter.h"
#include "lv2/lv2_scheduler.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm {

struct Lv2Mutex {
    bool locked = false;
    bool recursive = false;
    uint32_t recursion_count = 0;
    uint64_t owner = 0;
};

struct Lv2Semaphore {
    int32_t count = 0;
    int32_t max_count = 1;
};

struct Lv2Cond {
    uint32_t mutex_id = 0;
    uint32_t signal_count = 0;
    uint32_t broadcast_gen = 0;
};

struct Lv2Thread {
    uint64_t id = 0;
    uint64_t entry = 0;
    uint64_t arg = 0;
    bool joinable = true;
    bool exited = false;
    uint64_t exit_status = 0;
    int32_t priority = 1000;
    bool started = false;
    uint32_t stack_base = 0;
    uint32_t stack_size = 0;
    std::string name;
};

struct Lv2Event {
    uint64_t source = 0;
    uint64_t data1 = 0;
    uint64_t data2 = 0;
    uint64_t data3 = 0;
};

struct Lv2EventQueue {
    uint32_t size = 16;
    std::vector<Lv2Event> events;
};

struct Lv2EventPort {
    uint32_t id = 0;
    uint32_t connected_queue_id = 0;
    uint64_t name = 0;
};

struct Lv2SpuThread {
    uint32_t id = 0;
    uint32_t group_id = 0;
    uint32_t spu_num = 0;
    uint32_t entry = 0;
    uint64_t args[4] = {};
    bool started = false;
    bool exited = false;
    uint32_t exit_status = 0;
    SpuStopReason stop_reason = SpuStopReason::None;
    std::unique_ptr<SpuInterpreter> spu;
};

struct Lv2SpuThreadGroup {
    uint32_t id = 0;
    uint32_t num_threads = 0;
    int32_t priority = 100;
    bool started = false;
    bool terminated = false;
    uint32_t exit_status = 0;
    std::vector<uint32_t> thread_ids;
};

struct Lv2OpenFile {
    std::string path;
    uint32_t flags = 0;
    uint64_t pos = 0;
};

// PS3 CellOS LV2 syscall dispatch table matching upstream rpcs3/Emu/Cell/lv2/lv2.cpp.
// Uses fine-grained locking so unrelated syscalls never contend and blocking waits release locks.
class Lv2Bridge {
public:
    using TtyCallback = std::function<void(const std::string&)>;
    using GuestThreadRunner = std::function<uint64_t(uint64_t tid, uint64_t entry, uint64_t arg,
                                                     uint32_t stack_top, uint8_t* mem, uint32_t mem_size)>;

    ~Lv2Bridge();

    void SetTtyCallback(TtyCallback cb) { on_tty_ = std::move(cb); }
    void SetGuestThreadRunner(GuestThreadRunner runner) { guest_runner_ = std::move(runner); }
    void Reset();

    // Per-thread caller TID (used for mutex ownership & deadlock detection under Pthreads).
    static void SetCurrentThreadId(uint64_t tid);
    static uint64_t CurrentThreadId();

    size_t ActiveGuestThreadCount() const;
    size_t ActiveSpuWorkerCount() const;
    SpuInterpreter* GetSpuInterpreter(uint32_t spu_tid);

    // Register a file inside the in-memory VFS backing sys_fs_open/read/write.
    void MountFile(const std::string& vfs_path, const std::vector<uint8_t>& data);
    bool HasMountedFile(const std::string& vfs_path) const;

    // Push an event directly into an event queue and wake any blocked receiver.
    bool PushEvent(uint32_t eq_id, const Lv2Event& ev);

    // Cooperative per-thread PPU context switching (clears LL/SC reservations)
    void SaveThreadContext(uint64_t tid, const PpuState& ctx);
    bool LoadThreadContext(uint64_t tid, PpuState& out) const;
    bool SwitchThreadContext(uint64_t from_tid, uint64_t to_tid, PpuState& active_state);
    uint64_t ThreadContextSwitchCount() const { return ctx_switch_count_.load(); }
    Lv2PriorityScheduler& Scheduler() { return scheduler_; }
    const Lv2PriorityScheduler& Scheduler() const { return scheduler_; }

    int64_t HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num);

    bool ProcessExited() const { return exited_.load(); }
    int32_t ExitCode() const { return exit_code_.load(); }
    uint64_t SyscallCount() const { return syscall_count_.load(); }
    const std::vector<uint64_t>& UnimplementedSyscalls() const { return unimplemented_; }

private:
    std::atomic<bool> exited_{false};
    std::atomic<int32_t> exit_code_{0};
    std::atomic<uint64_t> syscall_count_{0};
    std::atomic<uint32_t> next_id_{1};
    std::atomic<uint64_t> next_thread_id_{2};
    std::atomic<uint32_t> next_fd_{3};
    std::atomic<uint64_t> ctx_switch_count_{0};
    std::atomic<uint64_t> sched_clock_us_{0};
    Lv2PriorityScheduler scheduler_;

    mutable std::mutex threads_mu_;
    std::condition_variable threads_cv_;
    std::unordered_map<uint64_t, Lv2Thread> threads_;
    std::unordered_map<uint64_t, PpuState> thread_contexts_;
    std::unordered_map<uint64_t, std::thread> guest_workers_;
    GuestThreadRunner guest_runner_;

    mutable std::mutex spu_mu_;
    std::condition_variable spu_cv_;
    std::unordered_map<uint32_t, Lv2SpuThreadGroup> spu_groups_;
    std::unordered_map<uint32_t, std::unique_ptr<Lv2SpuThread>> spu_threads_;
    std::unordered_map<uint32_t, std::thread> spu_workers_;

    mutable std::mutex sync_mu_;
    std::condition_variable sync_cv_;
    std::unordered_map<uint32_t, Lv2Mutex> mutexes_;
    std::unordered_map<uint32_t, Lv2Mutex> lwmutexes_;
    struct Lv2Timer { bool running = false; uint64_t period_us = 0; uint64_t next_expire_us = 0; };
    std::unordered_map<uint32_t, Lv2Timer> timers_;
    struct Lv2RwLock { int32_t readers = 0; uint64_t writer = 0; };
    std::unordered_map<uint32_t, Lv2RwLock> rwlocks_;
    struct Lv2EventFlag { uint64_t pattern = 0; bool canceled = false; };
    std::unordered_map<uint32_t, Lv2EventFlag> event_flags_;
    std::unordered_map<uint32_t, Lv2Semaphore> semaphores_;
    std::unordered_map<uint32_t, Lv2Cond> conds_;

    mutable std::mutex eq_mu_;
    std::condition_variable eq_cv_;
    std::unordered_map<uint32_t, Lv2EventQueue> event_queues_;
    std::unordered_map<uint32_t, Lv2EventPort> event_ports_;

    mutable std::mutex mem_mu_;
    uint32_t bump_alloc_ptr_ = 0x00200000u;
    std::unordered_map<uint32_t, uint32_t> allocations_;
    std::unordered_map<uint32_t, uint32_t> mem_containers_;
    uint32_t next_container_id_ = 1;

    mutable std::mutex vfs_mu_;
    std::unordered_map<std::string, std::vector<uint8_t>> vfs_files_;
    std::unordered_map<std::string, bool> vfs_dirs_;
    struct OpenDir { std::vector<std::string> entries; size_t cursor = 0; };
    std::unordered_map<int32_t, OpenDir> vfs_dir_handles_;
    std::unordered_map<uint32_t, Lv2OpenFile> open_fds_;

    mutable std::mutex diag_mu_;
    std::vector<uint64_t> unimplemented_;
    TtyCallback on_tty_;
};

} // namespace rpcs3_wasm
