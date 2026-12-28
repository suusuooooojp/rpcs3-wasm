#include "lv2/lv2_bridge.h"
#include "platform/platform_runtime.h"

#include <algorithm>
#include <chrono>

namespace rpcs3_wasm {

namespace {
constexpr int64_t CELL_OK     = 0;
constexpr int64_t CELL_ENOSYS = static_cast<int64_t>(0x80010003LL);
constexpr int64_t CELL_EFAULT = static_cast<int64_t>(0x8001000DLL);
constexpr int64_t CELL_EBUSY  = static_cast<int64_t>(0x8001000ALL);
constexpr int64_t CELL_EINVAL = static_cast<int64_t>(0x80010002LL);
constexpr int64_t CELL_ENOMEM = static_cast<int64_t>(0x80010004LL);

// Standard PS3 CellOS LV2 syscall numbers (rpcs3/Emu/Cell/lv2/lv2.cpp)
constexpr uint64_t SYS_PROCESS_GETPID            = 1;
constexpr uint64_t SYS_PROCESS_EXIT              = 3;
constexpr uint64_t SYS_PROCESS_GET_SDK_VERSION   = 25;
constexpr uint64_t SYS_PPU_THREAD_YIELD          = 43;
constexpr uint64_t SYS_SEMAPHORE_CREATE          = 90;
constexpr uint64_t SYS_SEMAPHORE_DESTROY         = 91;
constexpr uint64_t SYS_SEMAPHORE_WAIT            = 92;
constexpr uint64_t SYS_SEMAPHORE_TRYWAIT         = 93;
constexpr uint64_t SYS_SEMAPHORE_POST            = 94;
constexpr uint64_t SYS_MUTEX_CREATE              = 100;
constexpr uint64_t SYS_MUTEX_DESTROY             = 101;
constexpr uint64_t SYS_MUTEX_LOCK                = 102;
constexpr uint64_t SYS_MUTEX_TRYLOCK             = 103;
constexpr uint64_t SYS_MUTEX_UNLOCK              = 104;
constexpr uint64_t SYS_TIMER_USLEEP              = 141;
constexpr uint64_t SYS_TIMER_SLEEP               = 142;
constexpr uint64_t SYS_TIME_GET_CURRENT_TIME     = 145;
constexpr uint64_t SYS_TIME_GET_TIMEBASE_FREQ    = 147;
constexpr uint64_t SYS_MEMORY_ALLOCATE           = 348;
constexpr uint64_t SYS_MEMORY_FREE               = 349;
constexpr uint64_t SYS_MEMORY_GET_USER_MEM_SIZE  = 352;
constexpr uint64_t SYS_TTY_READ                  = 402;
constexpr uint64_t SYS_TTY_WRITE                 = 403;

constexpr uint64_t kPs3TimebaseFrequencyHz = 79'800'000ULL;
} // namespace

void Lv2Bridge::Reset() {
    exited_ = false;
    exit_code_ = 0;
    syscall_count_ = 0;
    next_id_ = 1;
    bump_alloc_ptr_ = 0x00200000u;
    mutexes_.clear();
    semaphores_.clear();
    allocations_.clear();
    unimplemented_.clear();
}

int64_t Lv2Bridge::HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num) {
    syscall_count_++;
    switch (syscall_num) {
        case SYS_PROCESS_GETPID:
            return 1; // Primary emulated PS3 process PID

        case SYS_PROCESS_EXIT:
            exited_ = true;
            exit_code_ = static_cast<int32_t>(ppu.gpr[3]);
            ppu.trap_reason = PpuTrapReason::Halted;
            ppu.trap_info = static_cast<uint32_t>(exit_code_);
            return CELL_OK;

        case SYS_PROCESS_GET_SDK_VERSION: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (mem && out_addr + 4 <= mem_size) {
                write_be32(mem + out_addr, 0x00491000u); // SDK 4.91
            }
            return CELL_OK;
        }

        case SYS_PPU_THREAD_YIELD:
        case SYS_TIMER_USLEEP:
        case SYS_TIMER_SLEEP:
            return CELL_OK;

        case SYS_SEMAPHORE_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const int32_t init_val = static_cast<int32_t>(ppu.gpr[5]);
            const int32_t max_val = static_cast<int32_t>(ppu.gpr[6]);
            if (max_val <= 0 || init_val < 0 || init_val > max_val) return CELL_EINVAL;
            const uint32_t id = next_id_++;
            semaphores_[id] = Lv2Semaphore{init_val, max_val};
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_SEMAPHORE_DESTROY:
            return semaphores_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_SEMAPHORE_WAIT:
        case SYS_SEMAPHORE_TRYWAIT: {
            auto it = semaphores_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == semaphores_.end()) return CELL_EINVAL;
            if (it->second.count <= 0) return CELL_EBUSY;
            it->second.count--;
            return CELL_OK;
        }

        case SYS_SEMAPHORE_POST: {
            auto it = semaphores_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == semaphores_.end()) return CELL_EINVAL;
            const int32_t val = static_cast<int32_t>(ppu.gpr[4]);
            it->second.count = std::min(it->second.max_count, it->second.count + val);
            return CELL_OK;
        }

        case SYS_MUTEX_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t id = next_id_++;
            mutexes_[id] = Lv2Mutex{};
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_MUTEX_DESTROY:
            return mutexes_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_MUTEX_LOCK:
        case SYS_MUTEX_TRYLOCK: {
            auto it = mutexes_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == mutexes_.end()) return CELL_EINVAL;
            if (it->second.locked) return CELL_EBUSY;
            it->second.locked = true;
            it->second.owner = 1;
            return CELL_OK;
        }

        case SYS_MUTEX_UNLOCK: {
            auto it = mutexes_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == mutexes_.end()) return CELL_EINVAL;
            it->second.locked = false;
            it->second.owner = 0;
            return CELL_OK;
        }

        case SYS_TIME_GET_CURRENT_TIME: {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now).count();
            const auto nsec = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() % 1000000000LL;
            ppu.gpr[4] = static_cast<uint64_t>(secs);
            ppu.gpr[5] = static_cast<uint64_t>(nsec);
            return CELL_OK;
        }

        case SYS_TIME_GET_TIMEBASE_FREQ:
            return static_cast<int64_t>(kPs3TimebaseFrequencyHz);

        case SYS_MEMORY_ALLOCATE: {
            const uint32_t size = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[5]);
            if (size == 0 || bump_alloc_ptr_ + size > mem_size) return CELL_ENOMEM;
            const uint32_t aligned = (bump_alloc_ptr_ + 0xFFFFu) & ~0xFFFFu;
            if (aligned + size > mem_size) return CELL_ENOMEM;
            allocations_[aligned] = size;
            bump_alloc_ptr_ = aligned + size;
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, aligned);
            return CELL_OK;
        }

        case SYS_MEMORY_FREE:
            return allocations_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_MEMORY_GET_USER_MEM_SIZE: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[3]);
            if (mem && out_addr + 8 <= mem_size) {
                write_be32(mem + out_addr, mem_size);
                write_be32(mem + out_addr + 4, bump_alloc_ptr_ < mem_size ? (mem_size - bump_alloc_ptr_) : 0);
            }
            return CELL_OK;
        }

        case SYS_TTY_READ:
            return CELL_OK;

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
