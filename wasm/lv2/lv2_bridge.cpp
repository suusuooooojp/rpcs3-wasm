#include "lv2/lv2_bridge.h"

#include <algorithm>
#include <chrono>

namespace rpcs3_wasm {

namespace {
constexpr int64_t CELL_OK = 0;
constexpr int64_t CELL_ENOSYS = static_cast<int64_t>(0x80010003LL);
constexpr int64_t CELL_EFAULT = static_cast<int64_t>(0x8001000DLL);

// Standard PS3 LV2 syscall numbers
constexpr uint64_t SYS_PROCESS_EXIT = 3;
constexpr uint64_t SYS_TIME_GET_CURRENT_TIME = 145;
constexpr uint64_t SYS_TTY_WRITE = 403;
} // namespace

void Lv2Bridge::Reset() {
    exited_ = false;
    exit_code_ = 0;
    syscall_count_ = 0;
    unimplemented_.clear();
}

int64_t Lv2Bridge::HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num) {
    syscall_count_++;
    switch (syscall_num) {
        case SYS_PROCESS_EXIT:
            exited_ = true;
            exit_code_ = static_cast<int32_t>(ppu.gpr[3]);
            ppu.trap_reason = PpuTrapReason::Halted;
            ppu.trap_info = static_cast<uint32_t>(exit_code_);
            return CELL_OK;

        case SYS_TIME_GET_CURRENT_TIME: {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now).count();
            const auto nsec = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() % 1000000000LL;
            ppu.gpr[4] = static_cast<uint64_t>(secs);
            ppu.gpr[5] = static_cast<uint64_t>(nsec);
            return CELL_OK;
        }

        case SYS_TTY_WRITE: {
            const uint32_t buf_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t len = static_cast<uint32_t>(ppu.gpr[5]);
            if (!mem || buf_addr + len > mem_size || buf_addr + len < buf_addr) {
                return CELL_EFAULT;
            }
            if (on_tty_) {
                on_tty_(std::string(reinterpret_cast<const char*>(mem + buf_addr), len));
            }
            return CELL_OK;
        }

        default:
            if (std::find(unimplemented_.begin(), unimplemented_.end(), syscall_num) == unimplemented_.end()) {
                unimplemented_.push_back(syscall_num);
            }
            return CELL_ENOSYS;
    }
}

} // namespace rpcs3_wasm
