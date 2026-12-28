#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm {

struct Lv2Mutex {
    bool locked = false;
    uint64_t owner = 0;
};

struct Lv2Semaphore {
    int32_t count = 0;
    int32_t max_count = 1;
};

struct Lv2Cond {
    uint32_t mutex_id = 0;
    uint32_t signal_count = 0;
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

struct Lv2OpenFile {
    std::string path;
    uint32_t flags = 0;
    uint64_t pos = 0;
};

// PS3 CellOS LV2 syscall dispatch table matching upstream rpcs3/Emu/Cell/lv2/lv2.cpp.
class Lv2Bridge {
public:
    using TtyCallback = std::function<void(const std::string&)>;

    void SetTtyCallback(TtyCallback cb) { on_tty_ = std::move(cb); }
    void Reset();

    // Register a file inside the in-memory VFS backing sys_fs_open/read/write.
    void MountFile(const std::string& vfs_path, const std::vector<uint8_t>& data);
    bool HasMountedFile(const std::string& vfs_path) const;

    // Push an event directly into an event queue (used by event ports and tests).
    bool PushEvent(uint32_t eq_id, const Lv2Event& ev);

    int64_t HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num);

    bool ProcessExited() const { return exited_; }
    int32_t ExitCode() const { return exit_code_; }
    uint64_t SyscallCount() const { return syscall_count_; }
    const std::vector<uint64_t>& UnimplementedSyscalls() const { return unimplemented_; }

private:
    mutable std::mutex mu_;
    bool exited_ = false;
    int32_t exit_code_ = 0;
    uint64_t syscall_count_ = 0;
    uint32_t next_id_ = 1;
    uint64_t next_thread_id_ = 2;
    uint32_t next_fd_ = 3;
    uint32_t bump_alloc_ptr_ = 0x00200000u;

    std::unordered_map<uint32_t, Lv2Mutex> mutexes_;
    std::unordered_map<uint32_t, Lv2Semaphore> semaphores_;
    std::unordered_map<uint32_t, Lv2Cond> conds_;
    std::unordered_map<uint64_t, Lv2Thread> threads_;
    std::unordered_map<uint32_t, Lv2EventQueue> event_queues_;
    std::unordered_map<uint32_t, Lv2EventPort> event_ports_;
    std::unordered_map<uint32_t, uint32_t> allocations_;
    std::unordered_map<std::string, std::vector<uint8_t>> vfs_files_;
    std::unordered_map<uint32_t, Lv2OpenFile> open_fds_;
    std::vector<uint64_t> unimplemented_;
    TtyCallback on_tty_;
};

} // namespace rpcs3_wasm
