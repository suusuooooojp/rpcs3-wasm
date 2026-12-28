#include "lv2/lv2_bridge.h"
#include "platform/platform_runtime.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace rpcs3_wasm {

namespace {
constexpr int64_t CELL_OK     = 0;
constexpr int64_t CELL_ENOSYS = static_cast<int64_t>(0x80010003LL);
constexpr int64_t CELL_EFAULT = static_cast<int64_t>(0x8001000DLL);
constexpr int64_t CELL_EBUSY  = static_cast<int64_t>(0x8001000ALL);
constexpr int64_t CELL_EINVAL = static_cast<int64_t>(0x80010002LL);
constexpr int64_t CELL_ENOMEM = static_cast<int64_t>(0x80010004LL);
constexpr int64_t CELL_ENOENT = static_cast<int64_t>(0x80010006LL);
constexpr int64_t CELL_EDEADLK = static_cast<int64_t>(0x80010008LL);
constexpr int64_t CELL_EBADF  = static_cast<int64_t>(0x8001002ALL);

// Standard PS3 CellOS LV2 syscall numbers (rpcs3/Emu/Cell/lv2/lv2.cpp)
constexpr uint64_t SYS_PROCESS_GETPID            = 1;
constexpr uint64_t SYS_PROCESS_EXIT              = 3;
constexpr uint64_t SYS_PROCESS_GET_SDK_VERSION   = 25;
constexpr uint64_t SYS_PPU_THREAD_EXIT           = 41;
constexpr uint64_t SYS_PPU_THREAD_YIELD          = 43;
constexpr uint64_t SYS_PPU_THREAD_JOIN           = 44;
constexpr uint64_t SYS_PPU_THREAD_DETACH         = 45;
constexpr uint64_t SYS_PPU_THREAD_GET_JOIN_STATE = 46;
constexpr uint64_t SYS_PPU_THREAD_SET_PRIORITY   = 47;
constexpr uint64_t SYS_PPU_THREAD_GET_PRIORITY   = 48;
constexpr uint64_t SYS_PPU_THREAD_CREATE         = 52;
constexpr uint64_t SYS_PPU_THREAD_START          = 53;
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
constexpr uint64_t SYS_COND_CREATE               = 105;
constexpr uint64_t SYS_COND_DESTROY              = 106;
constexpr uint64_t SYS_COND_WAIT                 = 107;
constexpr uint64_t SYS_COND_SIGNAL               = 108;
constexpr uint64_t SYS_COND_SIGNAL_ALL           = 109;
constexpr uint64_t SYS_EVENT_QUEUE_CREATE        = 128;
constexpr uint64_t SYS_EVENT_QUEUE_DESTROY       = 129;
constexpr uint64_t SYS_EVENT_QUEUE_RECEIVE       = 130;
constexpr uint64_t SYS_EVENT_QUEUE_TRYRECEIVE    = 131;
constexpr uint64_t SYS_EVENT_QUEUE_DRAIN         = 133;
constexpr uint64_t SYS_EVENT_PORT_CONNECT_LOCAL  = 134;
constexpr uint64_t SYS_EVENT_PORT_CREATE         = 138;
constexpr uint64_t SYS_EVENT_PORT_DESTROY        = 139;
constexpr uint64_t SYS_EVENT_PORT_SEND           = 140;
constexpr uint64_t SYS_TIMER_USLEEP              = 141;
constexpr uint64_t SYS_TIMER_SLEEP               = 142;
constexpr uint64_t SYS_TIME_GET_CURRENT_TIME     = 145;
constexpr uint64_t SYS_TIME_GET_TIMEBASE_FREQ    = 147;
constexpr uint64_t SYS_MEMORY_ALLOCATE           = 348;
constexpr uint64_t SYS_MEMORY_FREE               = 349;
constexpr uint64_t SYS_MEMORY_GET_USER_MEM_SIZE  = 352;
constexpr uint64_t SYS_TTY_READ                  = 402;
constexpr uint64_t SYS_TTY_WRITE                 = 403;
constexpr uint64_t SYS_FS_OPEN                   = 801;
constexpr uint64_t SYS_FS_READ                   = 802;
constexpr uint64_t SYS_FS_WRITE                  = 803;
constexpr uint64_t SYS_FS_CLOSE                  = 804;
constexpr uint64_t SYS_FS_STAT                   = 808;
constexpr uint64_t SYS_FS_FSTAT                  = 809;
constexpr uint64_t SYS_FS_UNLINK                 = 814;
constexpr uint64_t SYS_FS_LSEEK                  = 818;

constexpr uint64_t kPs3TimebaseFrequencyHz = 79'800'000ULL;

std::string read_cstr(const uint8_t* mem, uint32_t mem_size, uint32_t addr) {
    std::string out;
    if (!mem) return out;
    for (uint32_t i = addr; i < mem_size && out.size() < 1024; ++i) {
        if (mem[i] == 0) break;
        out.push_back(static_cast<char>(mem[i]));
    }
    return out;
}
} // namespace

void Lv2Bridge::Reset() {
    exited_ = false;
    exit_code_ = 0;
    syscall_count_ = 0;
    next_id_ = 1;
    next_thread_id_ = 2;
    next_fd_ = 3;
    bump_alloc_ptr_ = 0x00200000u;
    mutexes_.clear();
    semaphores_.clear();
    conds_.clear();
    threads_.clear();
    event_queues_.clear();
    event_ports_.clear();
    allocations_.clear();
    open_fds_.clear();
    unimplemented_.clear();
}

void Lv2Bridge::MountFile(const std::string& vfs_path, const std::vector<uint8_t>& data) {
    vfs_files_[vfs_path] = data;
}

bool Lv2Bridge::HasMountedFile(const std::string& vfs_path) const {
    return vfs_files_.find(vfs_path) != vfs_files_.end();
}

bool Lv2Bridge::PushEvent(uint32_t eq_id, const Lv2Event& ev) {
    auto it = event_queues_.find(eq_id);
    if (it == event_queues_.end()) return false;
    if (it->second.events.size() >= it->second.size) return false;
    it->second.events.push_back(ev);
    return true;
}

int64_t Lv2Bridge::HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num) {
    std::lock_guard<std::mutex> lock(mu_);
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

        case SYS_PPU_THREAD_EXIT: {
            ppu.trap_reason = PpuTrapReason::Halted;
            ppu.trap_info = static_cast<uint32_t>(ppu.gpr[3]);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_CREATE: {
            const uint32_t out_id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t entry = ppu.gpr[4];
            const uint64_t arg = ppu.gpr[5];
            const int32_t prio = static_cast<int32_t>(ppu.gpr[6]);
            const uint64_t flags = ppu.gpr[8];
            const uint64_t tid = next_thread_id_++;
            threads_[tid] = Lv2Thread{tid, entry, arg, (flags & 1u) != 0, false, 0, prio, false};
            if (mem && out_id_addr + 8 <= mem_size) write_be64(mem + out_id_addr, tid);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_START: {
            auto it = threads_.find(ppu.gpr[3]);
            if (it == threads_.end()) return CELL_EINVAL;
            it->second.started = true;
            return CELL_OK;
        }

        case SYS_PPU_THREAD_JOIN: {
            const uint64_t tid = ppu.gpr[3];
            const uint32_t status_addr = static_cast<uint32_t>(ppu.gpr[4]);
            auto it = threads_.find(tid);
            if (it == threads_.end()) return CELL_EINVAL;
            if (!it->second.joinable) return CELL_EINVAL;
            if (mem && status_addr + 8 <= mem_size) write_be64(mem + status_addr, it->second.exit_status);
            threads_.erase(it);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_DETACH: {
            auto it = threads_.find(ppu.gpr[3]);
            if (it == threads_.end()) return CELL_EINVAL;
            it->second.joinable = false;
            return CELL_OK;
        }

        case SYS_PPU_THREAD_GET_JOIN_STATE: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[3]);
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, 1u);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_SET_PRIORITY: {
            auto it = threads_.find(ppu.gpr[3]);
            if (it == threads_.end()) return CELL_EINVAL;
            it->second.priority = static_cast<int32_t>(ppu.gpr[4]);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_GET_PRIORITY: {
            const uint64_t tid = ppu.gpr[3];
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            auto it = threads_.find(tid);
            if (it == threads_.end()) return CELL_EINVAL;
            if (mem && out_addr + 4 <= mem_size) {
                write_be32(mem + out_addr, static_cast<uint32_t>(it->second.priority));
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
            if (it->second.locked) {
                return (syscall_num == SYS_MUTEX_LOCK && it->second.owner == 1) ? CELL_EDEADLK : CELL_EBUSY;
            }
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

        case SYS_COND_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t mutex_id = static_cast<uint32_t>(ppu.gpr[4]);
            if (mutexes_.find(mutex_id) == mutexes_.end()) return CELL_EINVAL;
            const uint32_t id = next_id_++;
            conds_[id] = Lv2Cond{mutex_id, 0};
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_COND_DESTROY:
            return conds_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_COND_WAIT: {
            auto it = conds_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == conds_.end()) return CELL_EINVAL;
            if (it->second.signal_count > 0) it->second.signal_count--;
            return CELL_OK;
        }

        case SYS_COND_SIGNAL:
        case SYS_COND_SIGNAL_ALL: {
            auto it = conds_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == conds_.end()) return CELL_EINVAL;
            it->second.signal_count++;
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t qsize = static_cast<uint32_t>(ppu.gpr[6]);
            if (qsize == 0 || qsize > 127) return CELL_EINVAL;
            const uint32_t id = next_id_++;
            event_queues_[id] = Lv2EventQueue{qsize, {}};
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_DESTROY:
            return event_queues_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_EVENT_QUEUE_RECEIVE:
        case SYS_EVENT_QUEUE_TRYRECEIVE: {
            auto it = event_queues_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == event_queues_.end()) return CELL_EINVAL;
            if (it->second.events.empty()) return CELL_EBUSY; // ETIMEDOUT/EBUSY when empty in non-blocking step mode
            const Lv2Event ev = it->second.events.front();
            it->second.events.erase(it->second.events.begin());
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (mem && out_addr + 32 <= mem_size) {
                write_be64(mem + out_addr, ev.source);
                write_be64(mem + out_addr + 8, ev.data1);
                write_be64(mem + out_addr + 16, ev.data2);
                write_be64(mem + out_addr + 24, ev.data3);
            }
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_DRAIN: {
            auto it = event_queues_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == event_queues_.end()) return CELL_EINVAL;
            it->second.events.clear();
            return CELL_OK;
        }

        case SYS_EVENT_PORT_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t name = ppu.gpr[5];
            const uint32_t pid = next_id_++;
            event_ports_[pid] = Lv2EventPort{pid, 0, name};
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, pid);
            return CELL_OK;
        }

        case SYS_EVENT_PORT_DESTROY:
            return event_ports_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;

        case SYS_EVENT_PORT_CONNECT_LOCAL: {
            const uint32_t port_id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t eq_id = static_cast<uint32_t>(ppu.gpr[4]);
            auto pit = event_ports_.find(port_id);
            if (pit == event_ports_.end() || event_queues_.find(eq_id) == event_queues_.end()) return CELL_EINVAL;
            pit->second.connected_queue_id = eq_id;
            return CELL_OK;
        }

        case SYS_EVENT_PORT_SEND: {
            const uint32_t port_id = static_cast<uint32_t>(ppu.gpr[3]);
            auto pit = event_ports_.find(port_id);
            if (pit == event_ports_.end() || pit->second.connected_queue_id == 0) return CELL_EINVAL;
            Lv2Event ev{pit->second.name, ppu.gpr[4], ppu.gpr[5], ppu.gpr[6]};
            return PushEvent(pit->second.connected_queue_id, ev) ? CELL_OK : CELL_EBUSY;
        }

        case SYS_FS_OPEN: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const uint32_t flags = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t fd_out = static_cast<uint32_t>(ppu.gpr[5]);
            const bool create = (flags & 0x40u) != 0; // CELL_FS_O_CREAT
            auto it = vfs_files_.find(path);
            if (it == vfs_files_.end()) {
                if (!create) return CELL_ENOENT;
                vfs_files_[path] = {};
            }
            const uint32_t fd = next_fd_++;
            open_fds_[fd] = Lv2OpenFile{path, flags, 0};
            if (mem && fd_out + 4 <= mem_size) write_be32(mem + fd_out, fd);
            return CELL_OK;
        }

        case SYS_FS_READ: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t buf_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint64_t nbytes = ppu.gpr[5];
            const uint32_t nread_out = static_cast<uint32_t>(ppu.gpr[6]);
            auto it = open_fds_.find(fd);
            if (it == open_fds_.end()) return CELL_EBADF;
            auto fit = vfs_files_.find(it->second.path);
            if (fit == vfs_files_.end()) return CELL_ENOENT;
            if (!mem || buf_addr + nbytes > mem_size) return CELL_EFAULT;
            const uint64_t avail = it->second.pos < fit->second.size() ? (fit->second.size() - it->second.pos) : 0;
            const uint64_t to_read = std::min(nbytes, avail);
            if (to_read > 0) {
                std::memcpy(mem + buf_addr, fit->second.data() + it->second.pos, static_cast<size_t>(to_read));
                it->second.pos += to_read;
            }
            if (nread_out + 8 <= mem_size) write_be64(mem + nread_out, to_read);
            return CELL_OK;
        }

        case SYS_FS_WRITE: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t buf_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint64_t nbytes = ppu.gpr[5];
            const uint32_t nwrite_out = static_cast<uint32_t>(ppu.gpr[6]);
            auto it = open_fds_.find(fd);
            if (it == open_fds_.end()) return CELL_EBADF;
            if (!mem || buf_addr + nbytes > mem_size) return CELL_EFAULT;
            auto& file = vfs_files_[it->second.path];
            if (it->second.pos + nbytes > file.size()) {
                file.resize(static_cast<size_t>(it->second.pos + nbytes));
            }
            if (nbytes > 0) {
                std::memcpy(file.data() + it->second.pos, mem + buf_addr, static_cast<size_t>(nbytes));
                it->second.pos += nbytes;
            }
            if (nwrite_out + 8 <= mem_size) write_be64(mem + nwrite_out, nbytes);
            return CELL_OK;
        }

        case SYS_FS_CLOSE:
            return open_fds_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EBADF;

        case SYS_FS_STAT: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const uint32_t stat_addr = static_cast<uint32_t>(ppu.gpr[4]);
            auto fit = vfs_files_.find(path);
            if (fit == vfs_files_.end()) return CELL_ENOENT;
            if (!mem || stat_addr + 56 > mem_size) return CELL_EFAULT;
            std::memset(mem + stat_addr, 0, 56);
            write_be32(mem + stat_addr + 0, 0100644u); // regular file S_IFREG | 0644
            write_be64(mem + stat_addr + 40, static_cast<uint64_t>(fit->second.size()));
            write_be64(mem + stat_addr + 48, 4096ULL);
            return CELL_OK;
        }

        case SYS_FS_FSTAT: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t stat_addr = static_cast<uint32_t>(ppu.gpr[4]);
            auto it = open_fds_.find(fd);
            if (it == open_fds_.end()) return CELL_EBADF;
            auto fit = vfs_files_.find(it->second.path);
            if (fit == vfs_files_.end()) return CELL_ENOENT;
            if (!mem || stat_addr + 56 > mem_size) return CELL_EFAULT;
            std::memset(mem + stat_addr, 0, 56);
            write_be32(mem + stat_addr + 0, 0100644u);
            write_be64(mem + stat_addr + 40, static_cast<uint64_t>(fit->second.size()));
            write_be64(mem + stat_addr + 48, 4096ULL);
            return CELL_OK;
        }

        case SYS_FS_UNLINK: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            return vfs_files_.erase(path) ? CELL_OK : CELL_ENOENT;
        }

        case SYS_FS_LSEEK: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const int64_t offset = static_cast<int64_t>(ppu.gpr[4]);
            const uint32_t whence = static_cast<uint32_t>(ppu.gpr[5]);
            const uint32_t pos_out = static_cast<uint32_t>(ppu.gpr[6]);
            auto it = open_fds_.find(fd);
            if (it == open_fds_.end()) return CELL_EBADF;
            auto fit = vfs_files_.find(it->second.path);
            if (fit == vfs_files_.end()) return CELL_ENOENT;
            int64_t base = 0;
            if (whence == 0) base = 0; // SEEK_SET
            else if (whence == 1) base = static_cast<int64_t>(it->second.pos); // SEEK_CUR
            else if (whence == 2) base = static_cast<int64_t>(fit->second.size()); // SEEK_END
            else return CELL_EINVAL;
            const int64_t next = base + offset;
            if (next < 0) return CELL_EINVAL;
            it->second.pos = static_cast<uint64_t>(next);
            if (mem && pos_out + 8 <= mem_size) write_be64(mem + pos_out, it->second.pos);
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
