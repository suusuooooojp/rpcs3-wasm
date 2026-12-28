#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <functional>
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

// PS3 CellOS LV2 syscall dispatch table matching upstream rpcs3/Emu/Cell/lv2/lv2.cpp.
class Lv2Bridge {
public:
    using TtyCallback = std::function<void(const std::string&)>;

    void SetTtyCallback(TtyCallback cb) { on_tty_ = std::move(cb); }
    void Reset();

    int64_t HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num);

    bool ProcessExited() const { return exited_; }
    int32_t ExitCode() const { return exit_code_; }
    uint64_t SyscallCount() const { return syscall_count_; }
    const std::vector<uint64_t>& UnimplementedSyscalls() const { return unimplemented_; }

private:
    bool exited_ = false;
    int32_t exit_code_ = 0;
    uint64_t syscall_count_ = 0;
    uint32_t next_id_ = 1;
    uint32_t bump_alloc_ptr_ = 0x00200000u;

    std::unordered_map<uint32_t, Lv2Mutex> mutexes_;
    std::unordered_map<uint32_t, Lv2Semaphore> semaphores_;
    std::unordered_map<uint32_t, uint32_t> allocations_;
    std::vector<uint64_t> unimplemented_;
    TtyCallback on_tty_;
};

} // namespace rpcs3_wasm
