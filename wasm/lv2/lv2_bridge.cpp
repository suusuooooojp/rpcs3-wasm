#include "lv2/lv2_bridge.h"
#include "platform/platform_runtime.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace rpcs3_wasm {

namespace {
constexpr int64_t CELL_OK        = 0;
constexpr int64_t CELL_EINVAL    = static_cast<int64_t>(0x80010002LL);
constexpr int64_t CELL_ENOSYS    = static_cast<int64_t>(0x80010003LL);
constexpr int64_t CELL_ENOMEM    = static_cast<int64_t>(0x80010004LL);
constexpr int64_t CELL_ESRCH     = static_cast<int64_t>(0x80010005LL);
constexpr int64_t CELL_ENOENT    = static_cast<int64_t>(0x80010006LL);
constexpr int64_t CELL_EDEADLK   = static_cast<int64_t>(0x80010008LL);
constexpr int64_t CELL_EPERM     = static_cast<int64_t>(0x80010009LL);
constexpr int64_t CELL_EBUSY     = static_cast<int64_t>(0x8001000ALL);
constexpr int64_t CELL_ETIMEDOUT = static_cast<int64_t>(0x8001000BLL);
constexpr int64_t CELL_EFAULT    = static_cast<int64_t>(0x8001000DLL);
constexpr int64_t CELL_EBADF     = static_cast<int64_t>(0x8001002ALL);

// Standard PS3 CellOS LV2 syscall numbers (rpcs3/Emu/Cell/lv2/lv2.cpp)
constexpr uint64_t SYS_PROCESS_GETPID            = 1;
constexpr uint64_t SYS_PROCESS_GET_STATUS        = 2;
constexpr uint64_t SYS_PROCESS_EXIT              = 3;
constexpr uint64_t SYS_PROCESS_GET_NUMBER_OF_OBJECT = 12;
constexpr uint64_t SYS_PROCESS_IS_SPU_LOCK_LINE_RESERVATION_ADDRESS = 14;
constexpr uint64_t SYS_PROCESS_GETPPID           = 18;
constexpr uint64_t SYS_PROCESS_GET_SDK_VERSION   = 25;
constexpr uint64_t SYS_PROCESS_GET_PARAMSFO      = 30;
constexpr uint64_t SYS_PPU_THREAD_EXIT           = 41;
constexpr uint64_t SYS_PPU_THREAD_YIELD          = 43;
constexpr uint64_t SYS_PPU_THREAD_JOIN           = 44;
constexpr uint64_t SYS_PPU_THREAD_DETACH         = 45;
constexpr uint64_t SYS_PPU_THREAD_GET_JOIN_STATE = 46;
constexpr uint64_t SYS_PPU_THREAD_SET_PRIORITY   = 47;
constexpr uint64_t SYS_PPU_THREAD_GET_PRIORITY   = 48;
constexpr uint64_t SYS_PPU_THREAD_GET_STACK_INFORMATION = 49;
constexpr uint64_t SYS_PPU_THREAD_CREATE         = 52;
constexpr uint64_t SYS_PPU_THREAD_START          = 53;
constexpr uint64_t SYS_PPU_THREAD_RENAME         = 56;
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
constexpr uint64_t SYS_COND_SIGNAL_TO            = 110;
constexpr uint64_t SYS_SEMAPHORE_GET_VALUE       = 114;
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
constexpr uint64_t SYS_EVENT_FLAG_CREATE         = 81;
constexpr uint64_t SYS_EVENT_FLAG_DESTROY        = 82;
constexpr uint64_t SYS_EVENT_FLAG_WAIT           = 83;
constexpr uint64_t SYS_EVENT_FLAG_TRYWAIT        = 84;
constexpr uint64_t SYS_EVENT_FLAG_SET            = 85;
constexpr uint64_t SYS_EVENT_FLAG_CLEAR          = 86;
constexpr uint64_t SYS_EVENT_FLAG_CANCEL         = 87;
constexpr uint64_t SYS_EVENT_FLAG_GET            = 88;
constexpr uint64_t SYS_RWLOCK_CREATE             = 120;
constexpr uint64_t SYS_RWLOCK_DESTROY            = 121;
constexpr uint64_t SYS_RWLOCK_RLOCK              = 122;
constexpr uint64_t SYS_RWLOCK_TRYRLOCK           = 123;
constexpr uint64_t SYS_RWLOCK_RUNLOCK            = 124;
constexpr uint64_t SYS_RWLOCK_WLOCK              = 125;
constexpr uint64_t SYS_RWLOCK_TRYWLOCK           = 126;
constexpr uint64_t SYS_RWLOCK_WUNLOCK            = 127;
constexpr uint64_t SYS_TIMER_CREATE              = 70;
constexpr uint64_t SYS_TIMER_DESTROY             = 71;
constexpr uint64_t SYS_TIMER_GET_INFORMATION     = 72;
constexpr uint64_t SYS_TIMER_START               = 73;
constexpr uint64_t SYS_TIMER_STOP                = 74;
constexpr uint64_t SYS_TIMER_CONNECT_EVENT_QUEUE = 75;
constexpr uint64_t SYS_TIMER_DISCONNECT_EVENT_QUEUE = 76;
constexpr uint64_t SYS_EVENT_PORT_DISCONNECT     = 135;
constexpr uint64_t SYS_LWMUTEX_CREATE            = 95;
constexpr uint64_t SYS_LWMUTEX_DESTROY           = 96;
constexpr uint64_t SYS_LWMUTEX_LOCK              = 97;
constexpr uint64_t SYS_LWMUTEX_TRYLOCK           = 98;
constexpr uint64_t SYS_LWMUTEX_UNLOCK            = 99;
constexpr uint64_t SYS_TIMER_SLEEP               = 142;
constexpr uint64_t SYS_TIME_GET_SYSTEM_TIME      = 144;
constexpr uint64_t SYS_PRX_GET_MODULE_ID_BY_ADDRESS = 461;
constexpr uint64_t SYS_PRX_GET_MODULE_LIST       = 462;
constexpr uint64_t SYS_PRX_GET_MODULE_INFO       = 463;
constexpr uint64_t SYS_PRX_GET_MODULE_ID_BY_NAME = 464;
constexpr uint64_t SYS_PRX_LOAD_MODULE           = 480;
constexpr uint64_t SYS_PRX_START_MODULE          = 481;
constexpr uint64_t SYS_PRX_STOP_MODULE           = 482;
constexpr uint64_t SYS_PRX_UNLOAD_MODULE         = 483;
constexpr uint64_t SYS_PRX_REGISTER_MODULE       = 484;
constexpr uint64_t SYS_TIME_GET_CURRENT_TIME     = 145;
constexpr uint64_t SYS_TIME_GET_TIMEZONE         = 146;
constexpr uint64_t SYS_TIME_GET_TIMEBASE_FREQ    = 147;
constexpr uint64_t SYS_SPU_THREAD_GET_EXIT_STATUS  = 165;
constexpr uint64_t SYS_SPU_THREAD_SET_ARGUMENT     = 166;
constexpr uint64_t SYS_SPU_THREAD_GROUP_CREATE     = 170;
constexpr uint64_t SYS_SPU_THREAD_GROUP_DESTROY    = 171;
constexpr uint64_t SYS_SPU_THREAD_INITIALIZE       = 172;
constexpr uint64_t SYS_SPU_THREAD_GROUP_START      = 173;
constexpr uint64_t SYS_SPU_THREAD_GROUP_JOIN       = 178;
constexpr uint64_t SYS_SPU_THREAD_WRITE_LS         = 181;
constexpr uint64_t SYS_SPU_THREAD_READ_LS          = 182;
constexpr uint64_t SYS_MEMORY_CONTAINER_CREATE   = 324;
constexpr uint64_t SYS_MEMORY_CONTAINER_DESTROY  = 325;
constexpr uint64_t SYS_MMAPPER_ALLOCATE_ADDRESS  = 330;
constexpr uint64_t SYS_MMAPPER_FREE_ADDRESS      = 331;
constexpr uint64_t SYS_MMAPPER_SEARCH_AND_MAP    = 337;
constexpr uint64_t SYS_MEMORY_CONTAINER_GET_SIZE = 343;
constexpr uint64_t SYS_MEMORY_ALLOCATE           = 348;
constexpr uint64_t SYS_MEMORY_FREE               = 349;
constexpr uint64_t SYS_MEMORY_ALLOCATE_FROM_CONTAINER = 350;
constexpr uint64_t SYS_MEMORY_GET_PAGE_ATTRIBUTE = 351;
constexpr uint64_t SYS_MEMORY_GET_USER_MEM_SIZE  = 352;
constexpr uint64_t SYS_TTY_READ                  = 402;
constexpr uint64_t SYS_TTY_WRITE                 = 403;
constexpr uint64_t SYS_FS_OPEN                   = 801;
constexpr uint64_t SYS_FS_READ                   = 802;
constexpr uint64_t SYS_FS_WRITE                  = 803;
constexpr uint64_t SYS_FS_CLOSE                  = 804;
constexpr uint64_t SYS_FS_OPENDIR                = 805;
constexpr uint64_t SYS_FS_READDIR                = 806;
constexpr uint64_t SYS_FS_CLOSEDIR               = 807;
constexpr uint64_t SYS_FS_STAT                   = 808;
constexpr uint64_t SYS_FS_FSTAT                  = 809;
constexpr uint64_t SYS_FS_MKDIR                  = 811;
constexpr uint64_t SYS_FS_RMDIR                  = 812;
constexpr uint64_t SYS_FS_RENAME                 = 813;
constexpr uint64_t SYS_FS_UNLINK                 = 814;
constexpr uint64_t SYS_FS_LSEEK                  = 818;
constexpr uint64_t SYS_FS_FSYNC                  = 820;
constexpr uint64_t SYS_FS_GET_BLOCK_SIZE         = 823;
constexpr uint64_t SYS_FS_TRUNCATE               = 831;
constexpr uint64_t SYS_FS_FTRUNCATE              = 832;
constexpr uint64_t SYS_FS_TEST                   = 834;

constexpr uint64_t kPs3TimebaseFrequencyHz = 79'800'000ULL;

// Default bounded wait timeout so single-threaded/browser loops never deadlock forever.
constexpr auto kDefaultWaitTimeout = std::chrono::milliseconds(50);

thread_local uint64_t g_current_lv2_tid = 1ULL;

std::string read_cstr(const uint8_t* mem, uint32_t mem_size, uint32_t addr) {
    std::string out;
    if (!mem) return out;
    for (uint32_t i = addr; i < mem_size && out.size() < 1024; ++i) {
        if (mem[i] == 0) break;
        out.push_back(static_cast<char>(mem[i]));
    }
    return out;
}

std::chrono::milliseconds resolve_timeout(uint64_t timeout_us) {
    if (timeout_us == 0) return kDefaultWaitTimeout;
    const uint64_t ms = (timeout_us + 999ULL) / 1000ULL;
    return std::chrono::milliseconds(std::min<uint64_t>(ms, 5000ULL));
}
} // namespace

void Lv2Bridge::SetCurrentThreadId(uint64_t tid) {
    g_current_lv2_tid = tid ? tid : 1ULL;
}

uint64_t Lv2Bridge::CurrentThreadId() {
    return g_current_lv2_tid;
}

Lv2Bridge::~Lv2Bridge() {
    std::unordered_map<uint64_t, std::thread> workers;
    std::unordered_map<uint32_t, std::thread> spu_workers;
    {
        std::lock_guard<std::mutex> lock(threads_mu_);
        exited_.store(true);
        workers.swap(guest_workers_);
    }
    {
        std::lock_guard<std::mutex> lock(spu_mu_);
        spu_workers.swap(spu_workers_);
    }
    sync_cv_.notify_all();
    eq_cv_.notify_all();
    threads_cv_.notify_all();
    spu_cv_.notify_all();
    for (auto& kv : workers) {
        if (kv.second.joinable()) kv.second.join();
    }
    for (auto& kv : spu_workers) {
        if (kv.second.joinable()) kv.second.join();
    }
}

size_t Lv2Bridge::ActiveGuestThreadCount() const {
    std::lock_guard<std::mutex> lock(threads_mu_);
    return guest_workers_.size();
}

size_t Lv2Bridge::ActiveSpuWorkerCount() const {
    std::lock_guard<std::mutex> lock(spu_mu_);
    return spu_workers_.size();
}

SpuInterpreter* Lv2Bridge::GetSpuInterpreter(uint32_t spu_tid) {
    std::lock_guard<std::mutex> lock(spu_mu_);
    auto it = spu_threads_.find(spu_tid);
    return (it != spu_threads_.end() && it->second) ? it->second->spu.get() : nullptr;
}

void Lv2Bridge::Reset() {
    exited_.store(true);
    sync_cv_.notify_all();
    eq_cv_.notify_all();
    threads_cv_.notify_all();
    spu_cv_.notify_all();

    std::unordered_map<uint64_t, std::thread> workers;
    std::unordered_map<uint32_t, std::thread> spu_workers;
    {
        std::lock_guard<std::mutex> lock(threads_mu_);
        workers.swap(guest_workers_);
    }
    {
        std::lock_guard<std::mutex> lock(spu_mu_);
        spu_workers.swap(spu_workers_);
    }
    for (auto& kv : workers) {
        if (kv.second.joinable()) kv.second.join();
    }
    for (auto& kv : spu_workers) {
        if (kv.second.joinable()) kv.second.join();
    }

    exited_.store(false);
    exit_code_.store(0);
    syscall_count_.store(0);
    next_id_.store(1);
    next_thread_id_.store(2);
    next_fd_.store(3);

    {
        std::lock_guard<std::mutex> lock(threads_mu_);
        threads_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(spu_mu_);
        spu_threads_.clear();
        spu_groups_.clear();
        spu_cv_.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(sync_mu_);
        mutexes_.clear();
        lwmutexes_.clear();
        timers_.clear();
        rwlocks_.clear();
        event_flags_.clear();
        semaphores_.clear();
        conds_.clear();
        sync_cv_.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(eq_mu_);
        event_queues_.clear();
        event_ports_.clear();
        eq_cv_.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(mem_mu_);
        bump_alloc_ptr_ = 0x00200000u;
        allocations_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(vfs_mu_);
        open_fds_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(diag_mu_);
        unimplemented_.clear();
    }
    scheduler_.Reset();
}

void Lv2Bridge::MountFile(const std::string& vfs_path, const std::vector<uint8_t>& data) {
    std::lock_guard<std::mutex> lock(vfs_mu_);
    vfs_files_[vfs_path] = data;
}

bool Lv2Bridge::HasMountedFile(const std::string& vfs_path) const {
    std::lock_guard<std::mutex> lock(vfs_mu_);
    return vfs_files_.find(vfs_path) != vfs_files_.end();
}

bool Lv2Bridge::PushEvent(uint32_t eq_id, const Lv2Event& ev) {
    {
        std::lock_guard<std::mutex> lock(eq_mu_);
        auto it = event_queues_.find(eq_id);
        if (it == event_queues_.end()) return false;
        if (it->second.events.size() >= it->second.size) return false;
        it->second.events.push_back(ev);
    }
    eq_cv_.notify_all();
    return true;
}

void Lv2Bridge::SaveThreadContext(uint64_t tid, const PpuState& ctx) {
    std::lock_guard<std::mutex> lock(threads_mu_);
    thread_contexts_[tid] = ctx;
}

bool Lv2Bridge::LoadThreadContext(uint64_t tid, PpuState& out) const {
    std::lock_guard<std::mutex> lock(threads_mu_);
    auto it = thread_contexts_.find(tid);
    if (it == thread_contexts_.end()) return false;
    out = it->second;
    out.reservation_valid = false;
    out.reservation_addr = 0;
    return true;
}

bool Lv2Bridge::SwitchThreadContext(uint64_t from_tid, uint64_t to_tid, PpuState& active_state) {
    std::lock_guard<std::mutex> lock(threads_mu_);
    auto it = thread_contexts_.find(to_tid);
    if (it == thread_contexts_.end()) return false;
    thread_contexts_[from_tid] = active_state;
    active_state = it->second;
    active_state.reservation_valid = false;
    active_state.reservation_addr = 0;
    ctx_switch_count_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

int64_t Lv2Bridge::HandleSyscall(PpuState& ppu, uint8_t* mem, uint32_t mem_size, uint64_t syscall_num) {
    syscall_count_.fetch_add(1, std::memory_order_relaxed);
    const uint64_t caller_tid = CurrentThreadId();

    switch (syscall_num) {
        case SYS_PROCESS_GETPID:
            return 1; // Primary emulated PS3 process PID

        case SYS_PROCESS_EXIT:
            exited_.store(true);
            exit_code_.store(static_cast<int32_t>(ppu.gpr[3]));
            ppu.trap_reason = PpuTrapReason::Halted;
            ppu.trap_info = static_cast<uint32_t>(exit_code_.load());
            sync_cv_.notify_all();
            eq_cv_.notify_all();
            return CELL_OK;

        case SYS_PROCESS_GET_SDK_VERSION: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (mem && out_addr + 4 <= mem_size) {
                write_be32(mem + out_addr, 0x00491000u); // SDK 4.91
            }
            return CELL_OK;
        }

        case SYS_PROCESS_GET_STATUS:
            return exited_.load() ? 3 : 2; // CELL_PROCESS_STATUS_EXIT : CELL_PROCESS_STATUS_RUN

        case SYS_PROCESS_GET_NUMBER_OF_OBJECT: {
            const uint32_t obj_type = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            uint32_t count = 0;
            if (obj_type == 0x85u) { std::lock_guard<std::mutex> l(sync_mu_); count = static_cast<uint32_t>(mutexes_.size()); }
            else if (obj_type == 0x86u) { std::lock_guard<std::mutex> l(sync_mu_); count = static_cast<uint32_t>(conds_.size()); }
            else if (obj_type == 0x8Du) { std::lock_guard<std::mutex> l(eq_mu_); count = static_cast<uint32_t>(event_queues_.size()); }
            else if (obj_type == 0x96u) { std::lock_guard<std::mutex> l(sync_mu_); count = static_cast<uint32_t>(semaphores_.size()); }
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, count);
            return CELL_OK;
        }

        case SYS_PROCESS_GET_PARAMSFO:
            return CELL_ENOENT;

        case SYS_PPU_THREAD_EXIT: {
            ppu.trap_reason = PpuTrapReason::Halted;
            ppu.trap_info = static_cast<uint32_t>(ppu.gpr[3]);
            scheduler_.MarkExited(caller_tid);
            std::lock_guard<std::mutex> lock(threads_mu_);
            auto it = threads_.find(caller_tid);
            if (it != threads_.end()) {
                it->second.exited = true;
                it->second.exit_status = ppu.gpr[3];
            }
            return CELL_OK;
        }

        case SYS_PPU_THREAD_CREATE: {
            const uint32_t out_id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t entry = ppu.gpr[4];
            const uint64_t arg = ppu.gpr[5];
            const int32_t prio = static_cast<int32_t>(ppu.gpr[6]);
            const uint32_t stack_sz = static_cast<uint32_t>(ppu.gpr[7]);
            const uint64_t flags = ppu.gpr[8];
            const uint64_t tid = next_thread_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(threads_mu_);
                threads_[tid] = Lv2Thread{tid, entry, arg, (flags & 1u) != 0, false, 0, prio, false, 0, stack_sz ? stack_sz : 0x10000u, {}};
            }
            Lv2SchedEntry existing_main;
            if (!scheduler_.GetEntry(1u, existing_main)) {
                PpuState main_ctx = ppu;
                main_ctx.reservation_valid = false;
                scheduler_.AddThread(1u, 1000, main_ctx);
            }
            PpuState init_ctx{};
            init_ctx.cia = static_cast<uint32_t>(entry);
            init_ctx.gpr[3] = arg;
            scheduler_.AddThread(tid, prio, init_ctx);
            if (mem && out_id_addr + 8 <= mem_size) write_be64(mem + out_id_addr, tid);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_START: {
            const uint64_t tid = ppu.gpr[3];
            uint64_t entry = 0, arg = 0;
            uint32_t stack_sz = 0x10000u;
            GuestThreadRunner runner;
            {
                std::lock_guard<std::mutex> lock(threads_mu_);
                auto it = threads_.find(tid);
                if (it == threads_.end()) return CELL_EINVAL;
                if (it->second.started) return CELL_EBUSY;
                it->second.started = true;
                entry = it->second.entry;
                arg = it->second.arg;
                stack_sz = std::max<uint32_t>(it->second.stack_size, 0x10000u);
                runner = guest_runner_;
            }

            // Reserve dedicated 64KB-aligned guest stack when mem is large enough
            uint32_t stack_base = 0;
            uint32_t stack_top = 0;
            if (mem && mem_size >= stack_sz) {
                std::lock_guard<std::mutex> lock(mem_mu_);
                const uint32_t aligned = (bump_alloc_ptr_ + 0xFFFFu) & ~0xFFFFu;
                if (aligned + stack_sz <= mem_size) {
                    stack_base = aligned;
                    stack_top = aligned + stack_sz - 16u;
                    allocations_[stack_base] = stack_sz;
                    bump_alloc_ptr_ = aligned + stack_sz;
                }
            }
            {
                std::lock_guard<std::mutex> lock(threads_mu_);
                auto it = threads_.find(tid);
                if (it != threads_.end()) it->second.stack_base = stack_base;
            }

            if (runner) {
#ifdef __EMSCRIPTEN_PTHREADS__
                std::thread worker([this, tid, entry, arg, stack_top, mem, mem_size, runner]() {
                    Lv2Bridge::SetCurrentThreadId(tid);
                    const uint64_t code = runner(tid, entry, arg, stack_top, mem, mem_size);
                    {
                        std::lock_guard<std::mutex> lock(threads_mu_);
                        auto it = threads_.find(tid);
                        if (it != threads_.end()) {
                            it->second.exit_status = code;
                            it->second.exited = true;
                        }
                    }
                    threads_cv_.notify_all();
                });
                {
                    std::lock_guard<std::mutex> lock(threads_mu_);
                    guest_workers_[tid] = std::move(worker);
                }
#else
                const uint64_t prev_tid = Lv2Bridge::CurrentThreadId();
                Lv2Bridge::SetCurrentThreadId(tid);
                const uint64_t code = runner(tid, entry, arg, stack_top, mem, mem_size);
                Lv2Bridge::SetCurrentThreadId(prev_tid);
                {
                    std::lock_guard<std::mutex> lock(threads_mu_);
                    auto it = threads_.find(tid);
                    if (it != threads_.end()) {
                        it->second.exit_status = code;
                        it->second.exited = true;
                    }
                }
                threads_cv_.notify_all();
#endif
            }
            return CELL_OK;
        }

        case SYS_PPU_THREAD_JOIN: {
            const uint64_t tid = ppu.gpr[3];
            const uint32_t status_addr = static_cast<uint32_t>(ppu.gpr[4]);
            uint64_t exit_status = 0;
            uint32_t stack_base = 0;
            std::thread worker;
            {
                std::unique_lock<std::mutex> lock(threads_mu_);
                auto it = threads_.find(tid);
                if (it == threads_.end()) return CELL_EINVAL;
                if (!it->second.joinable) return CELL_EINVAL;

                // If a guest runner was launched, wait until exited or worker finishes.
                auto wit = guest_workers_.find(tid);
                if (wit != guest_workers_.end()) {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
                    threads_cv_.wait_until(lock, deadline, [&]() {
                        auto t = threads_.find(tid);
                        return t == threads_.end() || t->second.exited || exited_.load();
                    });
                    worker = std::move(wit->second);
                    guest_workers_.erase(wit);
                }
                it = threads_.find(tid);
                if (it != threads_.end()) {
                    exit_status = it->second.exit_status;
                    stack_base = it->second.stack_base;
                    threads_.erase(it);
                }
            }
            if (worker.joinable()) worker.join();
            if (stack_base != 0) {
                std::lock_guard<std::mutex> lock(mem_mu_);
                allocations_.erase(stack_base);
            }
            if (mem && status_addr + 8 <= mem_size) write_be64(mem + status_addr, exit_status);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_DETACH: {
            std::lock_guard<std::mutex> lock(threads_mu_);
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
            std::lock_guard<std::mutex> lock(threads_mu_);
            auto it = threads_.find(ppu.gpr[3]);
            if (it == threads_.end()) return CELL_EINVAL;
            it->second.priority = static_cast<int32_t>(ppu.gpr[4]);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_GET_PRIORITY: {
            const uint64_t tid = ppu.gpr[3];
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            int32_t prio = 0;
            {
                std::lock_guard<std::mutex> lock(threads_mu_);
                auto it = threads_.find(tid);
                if (it == threads_.end()) return CELL_EINVAL;
                prio = it->second.priority;
            }
            if (mem && out_addr + 4 <= mem_size) {
                write_be32(mem + out_addr, static_cast<uint32_t>(prio));
            }
            return CELL_OK;
        }

        case SYS_PPU_THREAD_GET_STACK_INFORMATION: {
            const uint32_t info_addr = static_cast<uint32_t>(ppu.gpr[3]);
            if (!mem || info_addr + 8 > mem_size) return CELL_EFAULT;
            uint32_t base = 0x00100000u;
            uint32_t size = 0x00010000u;
            {
                std::lock_guard<std::mutex> lock(threads_mu_);
                auto it = threads_.find(caller_tid);
                if (it != threads_.end() && it->second.stack_size > 0) {
                    base = it->second.stack_base;
                    size = it->second.stack_size;
                }
            }
            write_be32(mem + info_addr, base);
            write_be32(mem + info_addr + 4, size);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_RENAME: {
            const uint64_t tid = ppu.gpr[3];
            const uint32_t name_addr = static_cast<uint32_t>(ppu.gpr[4]);
            std::string name;
            if (mem && name_addr < mem_size) {
                for (uint32_t i = 0; i < 28 && name_addr + i < mem_size; ++i) {
                    const char c = static_cast<char>(mem[name_addr + i]);
                    if (c == '\0') break;
                    name.push_back(c);
                }
            }
            std::lock_guard<std::mutex> lock(threads_mu_);
            auto it = threads_.find(tid);
            if (it == threads_.end()) return CELL_EINVAL;
            it->second.name = std::move(name);
            return CELL_OK;
        }

        case SYS_PPU_THREAD_YIELD:
            scheduler_.Yield(sched_clock_us_.load());
            return CELL_OK;
        case SYS_TIMER_USLEEP: {
            const uint64_t now = sched_clock_us_.load();
            scheduler_.SleepThreadUntil(caller_tid, now + ppu.gpr[3]);
            return CELL_OK;
        }
        case SYS_TIMER_SLEEP: {
            const uint64_t now = sched_clock_us_.load();
            scheduler_.SleepThreadUntil(caller_tid, now + (ppu.gpr[3] * 1000000ULL));
            return CELL_OK;
        }

        case SYS_SEMAPHORE_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const int32_t init_val = static_cast<int32_t>(ppu.gpr[5]);
            const int32_t max_val = static_cast<int32_t>(ppu.gpr[6]);
            if (max_val <= 0 || init_val < 0 || init_val > max_val) return CELL_EINVAL;
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                semaphores_[id] = Lv2Semaphore{init_val, max_val};
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_SEMAPHORE_DESTROY: {
            bool erased = false;
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                erased = semaphores_.erase(static_cast<uint32_t>(ppu.gpr[3])) > 0;
            }
            sync_cv_.notify_all();
            return erased ? CELL_OK : CELL_EINVAL;
        }

        case SYS_SEMAPHORE_TRYWAIT: {
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = semaphores_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == semaphores_.end()) return CELL_EINVAL;
            if (it->second.count <= 0) return CELL_EBUSY;
            it->second.count--;
            return CELL_OK;
        }

        case SYS_SEMAPHORE_WAIT: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const auto timeout = resolve_timeout(ppu.gpr[4]);
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            std::unique_lock<std::mutex> lock(sync_mu_);
            for (;;) {
                auto it = semaphores_.find(id);
                if (it == semaphores_.end()) return CELL_EINVAL;
                if (it->second.count > 0) {
                    it->second.count--;
                    return CELL_OK;
                }
                if (exited_.load()) return CELL_EINVAL;
                if (sync_cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                    return CELL_ETIMEDOUT;
                }
            }
        }

        case SYS_SEMAPHORE_POST: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const int32_t val = static_cast<int32_t>(ppu.gpr[4]);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = semaphores_.find(id);
                if (it == semaphores_.end()) return CELL_EINVAL;
                it->second.count = std::min(it->second.max_count, it->second.count + val);
            }
            sync_cv_.notify_all();
            return CELL_OK;
        }

        case SYS_SEMAPHORE_GET_VALUE: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t val_addr = static_cast<uint32_t>(ppu.gpr[4]);
            int32_t val = 0;
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = semaphores_.find(id);
                if (it == semaphores_.end()) return CELL_EINVAL;
                val = it->second.count;
            }
            if (mem && val_addr + 4 <= mem_size) write_be32(mem + val_addr, static_cast<uint32_t>(val));
            return CELL_OK;
        }

        case SYS_MUTEX_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t attr_addr = static_cast<uint32_t>(ppu.gpr[4]);
            bool recursive = false;
            if (mem && attr_addr != 0 && attr_addr + 8 <= mem_size) {
                const uint32_t flags = read_be32(mem + attr_addr + 4);
                recursive = (flags & 0x10u) != 0; // SYS_SYNC_RECURSIVE
            }
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                Lv2Mutex m{};
                m.recursive = recursive;
                mutexes_[id] = m;
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_MUTEX_DESTROY: {
            bool erased = false;
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                erased = mutexes_.erase(static_cast<uint32_t>(ppu.gpr[3])) > 0;
            }
            sync_cv_.notify_all();
            return erased ? CELL_OK : CELL_EINVAL;
        }

        case SYS_MUTEX_TRYLOCK: {
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = mutexes_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == mutexes_.end()) return CELL_EINVAL;
            if (it->second.locked) {
                if (it->second.recursive && it->second.owner == caller_tid) {
                    it->second.recursion_count++;
                    return CELL_OK;
                }
                return CELL_EBUSY;
            }
            it->second.locked = true;
            it->second.recursion_count = 1;
            it->second.owner = caller_tid;
            return CELL_OK;
        }

        case SYS_MUTEX_LOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const auto timeout = resolve_timeout(ppu.gpr[4]);
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            std::unique_lock<std::mutex> lock(sync_mu_);
            for (;;) {
                auto it = mutexes_.find(id);
                if (it == mutexes_.end()) return CELL_EINVAL;
                if (!it->second.locked) {
                    it->second.locked = true;
                    it->second.recursion_count = 1;
                    it->second.owner = caller_tid;
                    return CELL_OK;
                }
                if (it->second.owner == caller_tid) {
                    if (it->second.recursive) {
                        it->second.recursion_count++;
                        return CELL_OK;
                    }
                    return CELL_EDEADLK;
                }
                if (exited_.load()) return CELL_EINVAL;
                if (sync_cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                    return CELL_ETIMEDOUT;
                }
            }
        }

        case SYS_MUTEX_UNLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            bool released = false;
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = mutexes_.find(id);
                if (it == mutexes_.end()) return CELL_EINVAL;
                if (it->second.locked && it->second.owner != 0 && it->second.owner != caller_tid) {
                    return CELL_EPERM;
                }
                if (it->second.recursion_count > 1) {
                    it->second.recursion_count--;
                    return CELL_OK;
                }
                it->second.locked = false;
                it->second.recursion_count = 0;
                it->second.owner = 0;
                released = true;
            }
            if (released) sync_cv_.notify_all();
            return CELL_OK;
        }

        case SYS_COND_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t mutex_id = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                if (mutexes_.find(mutex_id) == mutexes_.end()) return CELL_EINVAL;
                conds_[id] = Lv2Cond{mutex_id, 0, 0};
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_COND_DESTROY: {
            bool erased = false;
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                erased = conds_.erase(static_cast<uint32_t>(ppu.gpr[3])) > 0;
            }
            sync_cv_.notify_all();
            return erased ? CELL_OK : CELL_EINVAL;
        }

        case SYS_COND_WAIT: {
            const uint32_t cond_id = static_cast<uint32_t>(ppu.gpr[3]);
            const auto timeout = resolve_timeout(ppu.gpr[4]);
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            std::unique_lock<std::mutex> lock(sync_mu_);
            auto cit = conds_.find(cond_id);
            if (cit == conds_.end()) return CELL_EINVAL;
            if (cit->second.signal_count > 0) {
                cit->second.signal_count--;
                return CELL_OK;
            }
            const uint32_t mtx_id = cit->second.mutex_id;
            const uint32_t start_gen = cit->second.broadcast_gen;

            // Release associated guest mutex while waiting.
            auto mit = mutexes_.find(mtx_id);
            const bool held_mutex = (mit != mutexes_.end() && mit->second.locked && mit->second.owner == caller_tid);
            if (held_mutex) {
                mit->second.locked = false;
                mit->second.owner = 0;
                sync_cv_.notify_all();
            }

            int64_t rc = CELL_OK;
            for (;;) {
                auto c2 = conds_.find(cond_id);
                if (c2 == conds_.end()) { rc = CELL_EINVAL; break; }
                if (c2->second.signal_count > 0) {
                    c2->second.signal_count--;
                    break;
                }
                if (c2->second.broadcast_gen != start_gen) {
                    break;
                }
                if (exited_.load()) { rc = CELL_EINVAL; break; }
                if (sync_cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                    rc = CELL_ETIMEDOUT;
                    break;
                }
            }

            // Re-acquire associated guest mutex if we previously held it.
            if (held_mutex) {
                for (;;) {
                    auto m2 = mutexes_.find(mtx_id);
                    if (m2 == mutexes_.end()) break;
                    if (!m2->second.locked) {
                        m2->second.locked = true;
                        m2->second.owner = caller_tid;
                        break;
                    }
                    sync_cv_.wait_for(lock, std::chrono::milliseconds(5));
                }
            }
            return rc;
        }

        case SYS_COND_SIGNAL: {
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = conds_.find(static_cast<uint32_t>(ppu.gpr[3]));
                if (it == conds_.end()) return CELL_EINVAL;
                it->second.signal_count++;
            }
            sync_cv_.notify_all();
            return CELL_OK;
        }

        case SYS_COND_SIGNAL_ALL: {
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = conds_.find(static_cast<uint32_t>(ppu.gpr[3]));
                if (it == conds_.end()) return CELL_EINVAL;
                it->second.broadcast_gen++;
            }
            sync_cv_.notify_all();
            return CELL_OK;
        }

        case SYS_COND_SIGNAL_TO: {
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                auto it = conds_.find(static_cast<uint32_t>(ppu.gpr[3]));
                if (it == conds_.end()) return CELL_EINVAL;
                it->second.signal_count++;
            }
            sync_cv_.notify_all();
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t qsize = static_cast<uint32_t>(ppu.gpr[6]);
            if (qsize == 0 || qsize > 127) return CELL_EINVAL;
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(eq_mu_);
                event_queues_[id] = Lv2EventQueue{qsize, {}};
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, id);
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_DESTROY: {
            bool erased = false;
            {
                std::lock_guard<std::mutex> lock(eq_mu_);
                erased = event_queues_.erase(static_cast<uint32_t>(ppu.gpr[3])) > 0;
            }
            eq_cv_.notify_all();
            return erased ? CELL_OK : CELL_EINVAL;
        }

        case SYS_EVENT_QUEUE_TRYRECEIVE: {
            Lv2Event ev;
            {
                std::lock_guard<std::mutex> lock(eq_mu_);
                auto it = event_queues_.find(static_cast<uint32_t>(ppu.gpr[3]));
                if (it == event_queues_.end()) return CELL_EINVAL;
                if (it->second.events.empty()) return CELL_EBUSY;
                ev = it->second.events.front();
                it->second.events.erase(it->second.events.begin());
            }
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (mem && out_addr + 32 <= mem_size) {
                write_be64(mem + out_addr, ev.source);
                write_be64(mem + out_addr + 8, ev.data1);
                write_be64(mem + out_addr + 16, ev.data2);
                write_be64(mem + out_addr + 24, ev.data3);
            }
            return CELL_OK;
        }

        case SYS_EVENT_QUEUE_RECEIVE: {
            const uint32_t eq_id = static_cast<uint32_t>(ppu.gpr[3]);
            const auto timeout = resolve_timeout(ppu.gpr[5]);
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            Lv2Event ev;
            {
                std::unique_lock<std::mutex> lock(eq_mu_);
                for (;;) {
                    auto it = event_queues_.find(eq_id);
                    if (it == event_queues_.end()) return CELL_EINVAL;
                    if (!it->second.events.empty()) {
                        ev = it->second.events.front();
                        it->second.events.erase(it->second.events.begin());
                        break;
                    }
                    if (exited_.load()) return CELL_EINVAL;
                    if (eq_cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                        return CELL_ETIMEDOUT;
                    }
                }
            }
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
            std::lock_guard<std::mutex> lock(eq_mu_);
            auto it = event_queues_.find(static_cast<uint32_t>(ppu.gpr[3]));
            if (it == event_queues_.end()) return CELL_EINVAL;
            it->second.events.clear();
            return CELL_OK;
        }

        case SYS_EVENT_PORT_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t name = ppu.gpr[5];
            const uint32_t pid = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(eq_mu_);
                event_ports_[pid] = Lv2EventPort{pid, 0, name};
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, pid);
            return CELL_OK;
        }

        case SYS_EVENT_PORT_DESTROY: {
            std::lock_guard<std::mutex> lock(eq_mu_);
            return event_ports_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;
        }

        case SYS_EVENT_PORT_CONNECT_LOCAL: {
            const uint32_t port_id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t eq_id = static_cast<uint32_t>(ppu.gpr[4]);
            std::lock_guard<std::mutex> lock(eq_mu_);
            auto pit = event_ports_.find(port_id);
            if (pit == event_ports_.end() || event_queues_.find(eq_id) == event_queues_.end()) return CELL_EINVAL;
            pit->second.connected_queue_id = eq_id;
            return CELL_OK;
        }

        case SYS_EVENT_PORT_SEND: {
            const uint32_t port_id = static_cast<uint32_t>(ppu.gpr[3]);
            uint32_t eq_id = 0;
            uint64_t name = 0;
            {
                std::lock_guard<std::mutex> lock(eq_mu_);
                auto pit = event_ports_.find(port_id);
                if (pit == event_ports_.end() || pit->second.connected_queue_id == 0) return CELL_EINVAL;
                eq_id = pit->second.connected_queue_id;
                name = pit->second.name;
            }
            Lv2Event ev{name, ppu.gpr[4], ppu.gpr[5], ppu.gpr[6]};
            return PushEvent(eq_id, ev) ? CELL_OK : CELL_EBUSY;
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

        case SYS_SPU_THREAD_GET_EXIT_STATUS: {
            const uint32_t spu_tid = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t status_addr = static_cast<uint32_t>(ppu.gpr[4]);
            uint32_t status = 0;
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                auto it = spu_threads_.find(spu_tid);
                if (it == spu_threads_.end() || !it->second) return CELL_EINVAL;
                if (!it->second->exited) return CELL_EBUSY;
                status = it->second->exit_status;
            }
            if (mem && status_addr + 4 <= mem_size) write_be32(mem + status_addr, status);
            return CELL_OK;
        }

        case SYS_SPU_THREAD_SET_ARGUMENT: {
            const uint32_t spu_tid = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t arg_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (!mem || arg_addr + 32 > mem_size) return CELL_EFAULT;
            std::lock_guard<std::mutex> lock(spu_mu_);
            auto it = spu_threads_.find(spu_tid);
            if (it == spu_threads_.end() || !it->second || !it->second->spu) return CELL_EINVAL;
            for (int i = 0; i < 4; ++i) {
                const uint64_t val = read_be64(mem + arg_addr + i * 8);
                it->second->args[i] = val;
                auto& reg = it->second->spu->State().gpr[3 + i];
                reg.u32[0] = static_cast<uint32_t>(val >> 32);
                reg.u32[1] = static_cast<uint32_t>(val & 0xFFFFFFFFu);
                reg.u32[2] = 0u;
                reg.u32[3] = 0u;
            }
            return CELL_OK;
        }

        case SYS_SPU_THREAD_GROUP_CREATE: {
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t num = static_cast<uint32_t>(ppu.gpr[4]);
            const int32_t prio = static_cast<int32_t>(ppu.gpr[5]);
            if (num == 0 || num > 6) return CELL_EINVAL;
            const uint32_t gid = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                spu_groups_[gid] = Lv2SpuThreadGroup{gid, num, prio, false, false, 0, {}};
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, gid);
            return CELL_OK;
        }

        case SYS_SPU_THREAD_GROUP_DESTROY: {
            const uint32_t gid = static_cast<uint32_t>(ppu.gpr[3]);
            std::vector<std::thread> to_join;
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                auto git = spu_groups_.find(gid);
                if (git == spu_groups_.end()) return CELL_EINVAL;
                for (uint32_t tid : git->second.thread_ids) {
                    auto tit = spu_threads_.find(tid);
                    if (tit != spu_threads_.end() && tit->second && tit->second->started && !tit->second->exited) {
                        return CELL_EBUSY;
                    }
                }
                for (uint32_t tid : git->second.thread_ids) {
                    auto wit = spu_workers_.find(tid);
                    if (wit != spu_workers_.end()) {
                        to_join.push_back(std::move(wit->second));
                        spu_workers_.erase(wit);
                    }
                    spu_threads_.erase(tid);
                }
                spu_groups_.erase(git);
            }
            for (auto& w : to_join) {
                if (w.joinable()) w.join();
            }
            return CELL_OK;
        }

        case SYS_SPU_THREAD_INITIALIZE: {
            // (u32* thread, u32 group, u32 spu_num, sys_spu_image* img, attr*, arg*)
            const uint32_t id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t gid = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t spu_num = static_cast<uint32_t>(ppu.gpr[5]);
            const uint32_t img_addr = static_cast<uint32_t>(ppu.gpr[6]);
            const uint32_t arg_addr = static_cast<uint32_t>(ppu.gpr[8]);
            const uint32_t spu_tid = next_id_.fetch_add(1);

            auto t = std::make_unique<Lv2SpuThread>();
            t->id = spu_tid;
            t->group_id = gid;
            t->spu_num = spu_num;
            t->spu = std::make_unique<SpuInterpreter>();
            t->spu->AttachMainMemory(mem, mem_size);

            // Extract optional entry_point from sys_spu_image (offset +4, big-endian u32)
            if (mem && img_addr != 0 && img_addr + 8 <= mem_size) {
                t->entry = read_be32(mem + img_addr + 4) & kSpuLsMask;
                t->spu->State().pc = t->entry;
            }
            // Extract optional sys_spu_thread_argument (4x u64 big-endian)
            if (mem && arg_addr != 0 && arg_addr + 32 <= mem_size) {
                for (int i = 0; i < 4; ++i) {
                    const uint64_t val = read_be64(mem + arg_addr + i * 8);
                    t->args[i] = val;
                    auto& reg = t->spu->State().gpr[3 + i];
                    reg.u32[0] = static_cast<uint32_t>(val >> 32);
                    reg.u32[1] = static_cast<uint32_t>(val & 0xFFFFFFFFu);
                    reg.u32[2] = 0u;
                    reg.u32[3] = 0u;
                }
            }

            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                auto git = spu_groups_.find(gid);
                if (git == spu_groups_.end()) return CELL_EINVAL;
                if (git->second.started) return CELL_EBUSY;
                if (git->second.thread_ids.size() >= git->second.num_threads) return CELL_EINVAL;
                git->second.thread_ids.push_back(spu_tid);
                spu_threads_[spu_tid] = std::move(t);
            }
            if (mem && id_addr + 4 <= mem_size) write_be32(mem + id_addr, spu_tid);
            return CELL_OK;
        }

        case SYS_SPU_THREAD_GROUP_START: {
            const uint32_t gid = static_cast<uint32_t>(ppu.gpr[3]);
            std::vector<uint32_t> tids;
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                auto git = spu_groups_.find(gid);
                if (git == spu_groups_.end()) return CELL_EINVAL;
                if (git->second.started) return CELL_EBUSY;
                git->second.started = true;
                tids = git->second.thread_ids;
                for (uint32_t tid : tids) {
                    auto tit = spu_threads_.find(tid);
                    if (tit != spu_threads_.end() && tit->second) {
                        tit->second->started = true;
                        tit->second->exited = false;
                    }
                }
            }

            auto run_one = [this](uint32_t tid) {
                SpuInterpreter* interp = nullptr;
                {
                    std::lock_guard<std::mutex> lock(spu_mu_);
                    auto tit = spu_threads_.find(tid);
                    if (tit == spu_threads_.end() || !tit->second) return;
                    interp = tit->second->spu.get();
                }
                if (interp) {
                    interp->Run(1'000'000ULL);
                }
                {
                    std::lock_guard<std::mutex> lock(spu_mu_);
                    auto tit = spu_threads_.find(tid);
                    if (tit != spu_threads_.end() && tit->second && tit->second->spu) {
                        tit->second->exit_status = tit->second->spu->State().stop_code;
                        tit->second->stop_reason = tit->second->spu->State().stop_reason;
                        tit->second->exited = true;
                        auto git = spu_groups_.find(tit->second->group_id);
                        if (git != spu_groups_.end() && tit->second->exit_status != 0) {
                            git->second.exit_status = tit->second->exit_status;
                        }
                    }
                }
                spu_cv_.notify_all();
            };

#ifdef __EMSCRIPTEN_PTHREADS__
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                for (uint32_t tid : tids) {
                    spu_workers_[tid] = std::thread(run_one, tid);
                }
            }
#else
            for (uint32_t tid : tids) {
                run_one(tid);
            }
#endif
            return CELL_OK;
        }

        case SYS_SPU_THREAD_GROUP_JOIN: {
            const uint32_t gid = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t cause_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t status_addr = static_cast<uint32_t>(ppu.gpr[5]);
            uint32_t status = 0;
            std::vector<std::thread> to_join;
            {
                std::unique_lock<std::mutex> lock(spu_mu_);
                auto git = spu_groups_.find(gid);
                if (git == spu_groups_.end()) return CELL_EINVAL;
                const auto tids = git->second.thread_ids;
                spu_cv_.wait(lock, [&]() {
                    if (exited_.load()) return true;
                    for (uint32_t tid : tids) {
                        auto tit = spu_threads_.find(tid);
                        if (tit != spu_threads_.end() && tit->second && tit->second->started && !tit->second->exited) {
                            return false;
                        }
                    }
                    return true;
                });
                for (uint32_t tid : tids) {
                    auto wit = spu_workers_.find(tid);
                    if (wit != spu_workers_.end()) {
                        to_join.push_back(std::move(wit->second));
                        spu_workers_.erase(wit);
                    }
                }
                git->second.terminated = true;
                status = git->second.exit_status;
            }
            for (auto& w : to_join) {
                if (w.joinable()) w.join();
            }
            if (mem && cause_addr + 4 <= mem_size) write_be32(mem + cause_addr, 1u); // GROUP_EXIT
            if (mem && status_addr + 4 <= mem_size) write_be32(mem + status_addr, status);
            return CELL_OK;
        }

        case SYS_SPU_THREAD_WRITE_LS: {
            const uint32_t spu_tid = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t ls_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint64_t val = ppu.gpr[5];
            const uint32_t type = static_cast<uint32_t>(ppu.gpr[6]);
            if (type != 1 && type != 2 && type != 4 && type != 8) return CELL_EINVAL;
            if (ls_addr + type > kSpuLocalStoreSize) return CELL_EINVAL;
            std::lock_guard<std::mutex> lock(spu_mu_);
            auto it = spu_threads_.find(spu_tid);
            if (it == spu_threads_.end() || !it->second || !it->second->spu) return CELL_EINVAL;
            uint8_t* ls = it->second->spu->LocalStore();
            if (type == 1) ls[ls_addr] = static_cast<uint8_t>(val);
            else if (type == 2) write_be16(ls + ls_addr, static_cast<uint16_t>(val));
            else if (type == 4) write_be32(ls + ls_addr, static_cast<uint32_t>(val));
            else write_be64(ls + ls_addr, val);
            return CELL_OK;
        }

        case SYS_SPU_THREAD_READ_LS: {
            const uint32_t spu_tid = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t ls_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[5]);
            const uint32_t type = static_cast<uint32_t>(ppu.gpr[6]);
            if (type != 1 && type != 2 && type != 4 && type != 8) return CELL_EINVAL;
            if (ls_addr + type > kSpuLocalStoreSize) return CELL_EINVAL;
            if (!mem || out_addr + 8 > mem_size) return CELL_EFAULT;
            uint64_t val = 0;
            {
                std::lock_guard<std::mutex> lock(spu_mu_);
                auto it = spu_threads_.find(spu_tid);
                if (it == spu_threads_.end() || !it->second || !it->second->spu) return CELL_EINVAL;
                const uint8_t* ls = it->second->spu->LocalStore();
                if (type == 1) val = ls[ls_addr];
                else if (type == 2) val = read_be16(ls + ls_addr);
                else if (type == 4) val = read_be32(ls + ls_addr);
                else val = read_be64(ls + ls_addr);
            }
            write_be64(mem + out_addr, val);
            return CELL_OK;
        }

        case SYS_MEMORY_ALLOCATE: {
            const uint32_t size = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[5]);
            uint32_t aligned = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                if (size == 0 || bump_alloc_ptr_ + size > mem_size) return CELL_ENOMEM;
                aligned = (bump_alloc_ptr_ + 0xFFFFu) & ~0xFFFFu;
                if (aligned + size > mem_size) return CELL_ENOMEM;
                allocations_[aligned] = size;
                bump_alloc_ptr_ = aligned + size;
            }
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, aligned);
            return CELL_OK;
        }

        case SYS_MEMORY_FREE: {
            std::lock_guard<std::mutex> lock(mem_mu_);
            return allocations_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;
        }

        case SYS_MEMORY_GET_USER_MEM_SIZE: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[3]);
            uint32_t used = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                used = bump_alloc_ptr_;
            }
            if (mem && out_addr + 8 <= mem_size) {
                write_be32(mem + out_addr, mem_size);
                write_be32(mem + out_addr + 4, used < mem_size ? (mem_size - used) : 0);
            }
            return CELL_OK;
        }

        case SYS_MEMORY_CONTAINER_CREATE: {
            const uint32_t out_id_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t size = static_cast<uint32_t>(ppu.gpr[4]);
            if (size == 0 || size > mem_size) return CELL_ENOMEM;
            uint32_t cid = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                cid = next_container_id_++;
                mem_containers_[cid] = size;
            }
            if (mem && out_id_addr + 4 <= mem_size) write_be32(mem + out_id_addr, cid);
            return CELL_OK;
        }

        case SYS_MEMORY_CONTAINER_DESTROY: {
            std::lock_guard<std::mutex> lock(mem_mu_);
            return mem_containers_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;
        }

        case SYS_MEMORY_CONTAINER_GET_SIZE: {
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t cid = static_cast<uint32_t>(ppu.gpr[4]);
            uint32_t csize = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                auto it = mem_containers_.find(cid);
                if (it == mem_containers_.end()) return CELL_EINVAL;
                csize = it->second;
            }
            if (mem && out_addr + 8 <= mem_size) {
                write_be32(mem + out_addr, csize);
                write_be32(mem + out_addr + 4, csize);
            }
            return CELL_OK;
        }

        case SYS_MMAPPER_ALLOCATE_ADDRESS: {
            const uint32_t size = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[6]);
            if (size == 0) return CELL_EINVAL;
            uint32_t aligned = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                aligned = (bump_alloc_ptr_ + 0xFFFFFu) & ~0xFFFFFu;
                if (aligned + size > mem_size || aligned + size < aligned) return CELL_ENOMEM;
                allocations_[aligned] = size;
                bump_alloc_ptr_ = aligned + size;
            }
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, aligned);
            return CELL_OK;
        }

        case SYS_MMAPPER_FREE_ADDRESS: {
            std::lock_guard<std::mutex> lock(mem_mu_);
            return allocations_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EINVAL;
        }

        case SYS_MMAPPER_SEARCH_AND_MAP: {
            const uint32_t start = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t mem_id = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[6]);
            (void)mem_id;
            const uint32_t aligned = (start + 0xFFFFu) & ~0xFFFFu;
            if (aligned >= mem_size) return CELL_ENOMEM;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                allocations_[aligned] = std::min<uint32_t>(0x10000u, mem_size - aligned);
            }
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, aligned);
            return CELL_OK;
        }

        case SYS_MEMORY_ALLOCATE_FROM_CONTAINER: {
            const uint32_t size = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t cid = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[6]);
            if (size == 0) return CELL_EINVAL;
            uint32_t aligned = 0;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                auto cit = mem_containers_.find(cid);
                if (cit == mem_containers_.end()) return CELL_EINVAL;
                if (size > cit->second) return CELL_ENOMEM;
                aligned = (bump_alloc_ptr_ + 0xFFFFu) & ~0xFFFFu;
                if (aligned + size > mem_size || aligned + size < aligned) return CELL_ENOMEM;
                cit->second -= size;
                allocations_[aligned] = size;
                bump_alloc_ptr_ = aligned + size;
            }
            if (mem && out_addr + 4 <= mem_size) write_be32(mem + out_addr, aligned);
            return CELL_OK;
        }

        case SYS_MEMORY_GET_PAGE_ATTRIBUTE: {
            const uint32_t addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t out_addr = static_cast<uint32_t>(ppu.gpr[4]);
            bool found = false;
            {
                std::lock_guard<std::mutex> lock(mem_mu_);
                for (const auto& kv : allocations_) {
                    if (addr >= kv.first && addr < kv.first + kv.second) { found = true; break; }
                }
            }
            if (!found) return CELL_EINVAL;
            if (mem && out_addr + 16 <= mem_size) {
                write_be64(mem + out_addr, 0x40000ULL);     // attribute: RW user memory
                write_be64(mem + out_addr + 8, 0x10000ULL); // page_size: 64 KiB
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

        case SYS_FS_OPEN: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const uint32_t flags = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t fd_out = static_cast<uint32_t>(ppu.gpr[5]);
            const bool create = (flags & 0x40u) != 0; // CELL_FS_O_CREAT
            uint32_t fd = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto it = vfs_files_.find(path);
                if (it == vfs_files_.end()) {
                    if (!create) return CELL_ENOENT;
                    vfs_files_[path] = {};
                }
                fd = next_fd_.fetch_add(1);
                open_fds_[fd] = Lv2OpenFile{path, flags, 0};
            }
            if (mem && fd_out + 4 <= mem_size) write_be32(mem + fd_out, fd);
            return CELL_OK;
        }

        case SYS_FS_READ: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t buf_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint64_t nbytes = ppu.gpr[5];
            const uint32_t nread_out = static_cast<uint32_t>(ppu.gpr[6]);
            uint64_t to_read = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto it = open_fds_.find(fd);
                if (it == open_fds_.end()) return CELL_EBADF;
                auto fit = vfs_files_.find(it->second.path);
                if (fit == vfs_files_.end()) return CELL_ENOENT;
                if (!mem || buf_addr + nbytes > mem_size) return CELL_EFAULT;
                const uint64_t avail = it->second.pos < fit->second.size() ? (fit->second.size() - it->second.pos) : 0;
                to_read = std::min(nbytes, avail);
                if (to_read > 0) {
                    std::memcpy(mem + buf_addr, fit->second.data() + it->second.pos, static_cast<size_t>(to_read));
                    it->second.pos += to_read;
                }
            }
            if (nread_out + 8 <= mem_size) write_be64(mem + nread_out, to_read);
            return CELL_OK;
        }

        case SYS_FS_WRITE: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t buf_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint64_t nbytes = ppu.gpr[5];
            const uint32_t nwrite_out = static_cast<uint32_t>(ppu.gpr[6]);
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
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
            }
            if (nwrite_out + 8 <= mem_size) write_be64(mem + nwrite_out, nbytes);
            return CELL_OK;
        }

        case SYS_FS_CLOSE: {
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return open_fds_.erase(static_cast<uint32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EBADF;
        }

        case SYS_FS_STAT: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const uint32_t stat_addr = static_cast<uint32_t>(ppu.gpr[4]);
            uint64_t sz = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto fit = vfs_files_.find(path);
                if (fit == vfs_files_.end()) return CELL_ENOENT;
                sz = static_cast<uint64_t>(fit->second.size());
            }
            if (!mem || stat_addr + 56 > mem_size) return CELL_EFAULT;
            std::memset(mem + stat_addr, 0, 56);
            write_be32(mem + stat_addr + 0, 0100644u);
            write_be64(mem + stat_addr + 40, sz);
            write_be64(mem + stat_addr + 48, 4096ULL);
            return CELL_OK;
        }

        case SYS_FS_FSTAT: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t stat_addr = static_cast<uint32_t>(ppu.gpr[4]);
            uint64_t sz = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto it = open_fds_.find(fd);
                if (it == open_fds_.end()) return CELL_EBADF;
                auto fit = vfs_files_.find(it->second.path);
                if (fit == vfs_files_.end()) return CELL_ENOENT;
                sz = static_cast<uint64_t>(fit->second.size());
            }
            if (!mem || stat_addr + 56 > mem_size) return CELL_EFAULT;
            std::memset(mem + stat_addr, 0, 56);
            write_be32(mem + stat_addr + 0, 0100644u);
            write_be64(mem + stat_addr + 40, sz);
            write_be64(mem + stat_addr + 48, 4096ULL);
            return CELL_OK;
        }

        case SYS_FS_UNLINK: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return vfs_files_.erase(path) ? CELL_OK : CELL_ENOENT;
        }

        case SYS_FS_LSEEK: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const int64_t offset = static_cast<int64_t>(ppu.gpr[4]);
            const uint32_t whence = static_cast<uint32_t>(ppu.gpr[5]);
            const uint32_t pos_out = static_cast<uint32_t>(ppu.gpr[6]);
            uint64_t next_pos = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto it = open_fds_.find(fd);
                if (it == open_fds_.end()) return CELL_EBADF;
                auto fit = vfs_files_.find(it->second.path);
                if (fit == vfs_files_.end()) return CELL_ENOENT;
                int64_t base = 0;
                if (whence == 0) base = 0;
                else if (whence == 1) base = static_cast<int64_t>(it->second.pos);
                else if (whence == 2) base = static_cast<int64_t>(fit->second.size());
                else return CELL_EINVAL;
                const int64_t next = base + offset;
                if (next < 0) return CELL_EINVAL;
                it->second.pos = static_cast<uint64_t>(next);
                next_pos = it->second.pos;
            }
            if (mem && pos_out + 8 <= mem_size) write_be64(mem + pos_out, next_pos);
            return CELL_OK;
        }

        case SYS_PROCESS_GETPPID:
            return 0;

        case SYS_PROCESS_IS_SPU_LOCK_LINE_RESERVATION_ADDRESS: {
            const uint32_t addr = static_cast<uint32_t>(ppu.gpr[3]);
            return (addr < mem_size) ? CELL_OK : CELL_EFAULT;
        }

        case SYS_TIME_GET_TIMEZONE: {
            const uint32_t tz_addr = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t st_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (!mem || tz_addr + 4 > mem_size || st_addr + 4 > mem_size) return CELL_EFAULT;
            write_be32(mem + tz_addr, 0u); // UTC
            write_be32(mem + st_addr, 0u); // DST off
            return CELL_OK;
        }

        case SYS_FS_RENAME: {
            const std::string from = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const std::string to = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[4]));
            if (from.empty() || to.empty()) return CELL_EINVAL;
            std::lock_guard<std::mutex> lock(vfs_mu_);
            auto it = vfs_files_.find(from);
            if (it == vfs_files_.end()) return CELL_ENOENT;
            vfs_files_[to] = std::move(it->second);
            vfs_files_.erase(it);
            return CELL_OK;
        }

        case SYS_FS_TRUNCATE: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const int64_t size = static_cast<int64_t>(ppu.gpr[4]);
            if (size < 0) return CELL_EINVAL;
            std::lock_guard<std::mutex> lock(vfs_mu_);
            auto it = vfs_files_.find(path);
            if (it == vfs_files_.end()) return CELL_ENOENT;
            it->second.resize(static_cast<size_t>(size), 0);
            return CELL_OK;
        }

        case SYS_FS_FTRUNCATE: {
            const uint32_t fd = static_cast<uint32_t>(ppu.gpr[3]);
            const int64_t size = static_cast<int64_t>(ppu.gpr[4]);
            if (size < 0) return CELL_EINVAL;
            std::lock_guard<std::mutex> lock(vfs_mu_);
            auto it = open_fds_.find(fd);
            if (it == open_fds_.end()) return CELL_EBADF;
            auto fit = vfs_files_.find(it->second.path);
            if (fit == vfs_files_.end()) return CELL_ENOENT;
            fit->second.resize(static_cast<size_t>(size), 0);
            return CELL_OK;
        }

        case SYS_FS_MKDIR: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            if (path.empty()) return CELL_EINVAL;
            std::lock_guard<std::mutex> lock(vfs_mu_);
            vfs_dirs_[path] = true;
            return CELL_OK;
        }

        case SYS_FS_RMDIR: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return vfs_dirs_.erase(path) ? CELL_OK : CELL_ENOENT;
        }

        case SYS_FS_OPENDIR: {
            const std::string dir = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            const uint32_t out_fd_addr = static_cast<uint32_t>(ppu.gpr[4]);
            int32_t fd = 0;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                if (vfs_dirs_.find(dir) == vfs_dirs_.end()) return CELL_ENOENT;
                const std::string prefix = (!dir.empty() && dir.back() == '/') ? dir : (dir + "/");
                OpenDir od{};
                for (const auto& kv : vfs_files_) {
                    if (kv.first.rfind(prefix, 0) == 0 && kv.first.size() > prefix.size()) {
                        const std::string rest = kv.first.substr(prefix.size());
                        if (rest.find('/') == std::string::npos) od.entries.push_back(rest);
                    }
                }
                fd = static_cast<int32_t>(next_fd_++);
                vfs_dir_handles_[fd] = std::move(od);
            }
            if (mem && out_fd_addr + 4 <= mem_size) write_be32(mem + out_fd_addr, static_cast<uint32_t>(fd));
            return CELL_OK;
        }

        case SYS_FS_READDIR: {
            const int32_t fd = static_cast<int32_t>(ppu.gpr[3]);
            const uint32_t dirent_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t read_addr = static_cast<uint32_t>(ppu.gpr[5]);
            std::string name;
            bool has_entry = false;
            {
                std::lock_guard<std::mutex> lock(vfs_mu_);
                auto it = vfs_dir_handles_.find(fd);
                if (it == vfs_dir_handles_.end()) return CELL_EBADF;
                if (it->second.cursor < it->second.entries.size()) {
                    name = it->second.entries[it->second.cursor++];
                    has_entry = true;
                }
            }
            if (has_entry && mem && dirent_addr + 2 + name.size() + 1 <= mem_size) {
                mem[dirent_addr] = 2u; // CELL_FS_TYPE_REGULAR
                mem[dirent_addr + 1] = static_cast<uint8_t>(std::min<size_t>(name.size(), 255u));
                std::memcpy(mem + dirent_addr + 2, name.data(), mem[dirent_addr + 1]);
                mem[dirent_addr + 2 + mem[dirent_addr + 1]] = 0u;
            }
            if (mem && read_addr + 8 <= mem_size) {
                write_be64(mem + read_addr, has_entry ? 1ULL : 0ULL);
            }
            return CELL_OK;
        }

        case SYS_FS_CLOSEDIR: {
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return vfs_dir_handles_.erase(static_cast<int32_t>(ppu.gpr[3])) ? CELL_OK : CELL_EBADF;
        }

        case SYS_FS_FSYNC: {
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return open_fds_.find(static_cast<uint32_t>(ppu.gpr[3])) != open_fds_.end() ? CELL_OK : CELL_EBADF;
        }

        case SYS_FS_GET_BLOCK_SIZE: {
            const uint32_t sector_addr = static_cast<uint32_t>(ppu.gpr[4]);
            const uint32_t block_addr = static_cast<uint32_t>(ppu.gpr[5]);
            if (mem && sector_addr + 8 <= mem_size) write_be64(mem + sector_addr, 4096ULL);
            if (mem && block_addr + 8 <= mem_size) write_be64(mem + block_addr, 4096ULL);
            return CELL_OK;
        }

        case SYS_FS_TEST: {
            const std::string path = read_cstr(mem, mem_size, static_cast<uint32_t>(ppu.gpr[3]));
            std::lock_guard<std::mutex> lock(vfs_mu_);
            return (vfs_files_.find(path) != vfs_files_.end() || vfs_dirs_.find(path) != vfs_dirs_.end())
                       ? CELL_OK
                       : CELL_ENOENT;
        }

        case SYS_TIMER_CREATE: {
            const uint32_t id_out = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                timers_[id] = Lv2Timer{};
            }
            if (mem && id_out + 4 <= mem_size) write_be32(mem + id_out, id);
            return CELL_OK;
        }
        case SYS_TIMER_DESTROY: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            return timers_.erase(id) ? CELL_OK : CELL_ESRCH;
        }
        case SYS_TIMER_GET_INFORMATION: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t info_out = static_cast<uint32_t>(ppu.gpr[4]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = timers_.find(id);
            if (it == timers_.end()) return CELL_ESRCH;
            if (mem && info_out + 24 <= mem_size) {
                write_be64(mem + info_out, it->second.next_expire_us);
                write_be64(mem + info_out + 8, it->second.period_us);
                write_be32(mem + info_out + 16, it->second.running ? 1u : 0u);
                write_be32(mem + info_out + 20, 0u);
            }
            return CELL_OK;
        }
        case SYS_TIMER_STOP: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = timers_.find(id);
            if (it == timers_.end()) return CELL_ESRCH;
            it->second.running = false;
            return CELL_OK;
        }
        case SYS_LWMUTEX_CREATE: {
            const uint32_t id_out = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t attr_addr = static_cast<uint32_t>(ppu.gpr[5]);
            bool recursive = false;
            if (mem && attr_addr + 8 <= mem_size) {
                const uint32_t attr_rec = read_be32(mem + attr_addr + 4);
                recursive = (attr_rec == 0x10u);
            }
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                Lv2Mutex m{};
                m.recursive = recursive;
                lwmutexes_[id] = m;
            }
            if (mem && id_out + 4 <= mem_size) write_be32(mem + id_out, id);
            return CELL_OK;
        }
        case SYS_LWMUTEX_DESTROY: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            return lwmutexes_.erase(id) ? CELL_OK : CELL_ESRCH;
        }
        case SYS_LWMUTEX_LOCK:
        case SYS_LWMUTEX_TRYLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t tid = CurrentThreadId();
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = lwmutexes_.find(id);
            if (it == lwmutexes_.end()) return CELL_ESRCH;
            if (it->second.locked) {
                if (it->second.owner == tid && it->second.recursive) {
                    it->second.recursion_count++;
                    return CELL_OK;
                }
                return (syscall_num == SYS_LWMUTEX_TRYLOCK) ? CELL_EBUSY : CELL_EDEADLK;
            }
            it->second.locked = true;
            it->second.owner = tid;
            it->second.recursion_count = 1;
            return CELL_OK;
        }
        case SYS_LWMUTEX_UNLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t tid = CurrentThreadId();
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = lwmutexes_.find(id);
            if (it == lwmutexes_.end()) return CELL_ESRCH;
            if (!it->second.locked || it->second.owner != tid) return CELL_EPERM;
            if (it->second.recursion_count > 1) {
                it->second.recursion_count--;
            } else {
                it->second.locked = false;
                it->second.owner = 0;
                it->second.recursion_count = 0;
            }
            return CELL_OK;
        }

        case SYS_EVENT_FLAG_CREATE: {
            const uint32_t id_out = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t init_pattern = ppu.gpr[5];
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                event_flags_[id] = Lv2EventFlag{init_pattern, false};
            }
            if (mem && id_out + 4 <= mem_size) write_be32(mem + id_out, id);
            return CELL_OK;
        }
        case SYS_EVENT_FLAG_DESTROY: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            return event_flags_.erase(id) ? CELL_OK : CELL_ESRCH;
        }
        case SYS_EVENT_FLAG_WAIT:
        case SYS_EVENT_FLAG_TRYWAIT: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t bitptn = ppu.gpr[4];
            const uint32_t mode = static_cast<uint32_t>(ppu.gpr[5]);
            const uint32_t res_addr = static_cast<uint32_t>(ppu.gpr[6]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = event_flags_.find(id);
            if (it == event_flags_.end()) return CELL_ESRCH;
            if (it->second.canceled) return CELL_EPERM;
            const bool is_and = (mode & 0x0Fu) == 0x01u;
            const bool match = is_and ? ((it->second.pattern & bitptn) == bitptn)
                                      : ((it->second.pattern & bitptn) != 0ULL);
            if (!match) return CELL_EBUSY;
            if (mem && res_addr + 8 <= mem_size) write_be64(mem + res_addr, it->second.pattern);
            if (mode & 0x10u) it->second.pattern = 0ULL;          // SYS_EVENT_FLAG_WAIT_CLEAR
            else if (mode & 0x20u) it->second.pattern &= ~bitptn; // SYS_EVENT_FLAG_WAIT_CLEAR_PAT
            return CELL_OK;
        }
        case SYS_EVENT_FLAG_SET: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t bitptn = ppu.gpr[4];
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = event_flags_.find(id);
            if (it == event_flags_.end()) return CELL_ESRCH;
            it->second.pattern |= bitptn;
            return CELL_OK;
        }
        case SYS_EVENT_FLAG_CLEAR: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t bitptn = ppu.gpr[4];
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = event_flags_.find(id);
            if (it == event_flags_.end()) return CELL_ESRCH;
            it->second.pattern &= bitptn;
            return CELL_OK;
        }
        case SYS_EVENT_FLAG_CANCEL: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = event_flags_.find(id);
            if (it == event_flags_.end()) return CELL_ESRCH;
            it->second.canceled = true;
            return CELL_OK;
        }
        case SYS_EVENT_FLAG_GET: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t val_addr = static_cast<uint32_t>(ppu.gpr[4]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = event_flags_.find(id);
            if (it == event_flags_.end()) return CELL_ESRCH;
            if (mem && val_addr + 8 <= mem_size) write_be64(mem + val_addr, it->second.pattern);
            return CELL_OK;
        }
        case SYS_RWLOCK_CREATE: {
            const uint32_t id_out = static_cast<uint32_t>(ppu.gpr[3]);
            const uint32_t id = next_id_.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(sync_mu_);
                rwlocks_[id] = Lv2RwLock{};
            }
            if (mem && id_out + 4 <= mem_size) write_be32(mem + id_out, id);
            return CELL_OK;
        }
        case SYS_RWLOCK_DESTROY: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            return rwlocks_.erase(id) ? CELL_OK : CELL_ESRCH;
        }
        case SYS_RWLOCK_RLOCK:
        case SYS_RWLOCK_TRYRLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = rwlocks_.find(id);
            if (it == rwlocks_.end()) return CELL_ESRCH;
            if (it->second.writer != 0ULL) return CELL_EBUSY;
            it->second.readers++;
            return CELL_OK;
        }
        case SYS_RWLOCK_RUNLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = rwlocks_.find(id);
            if (it == rwlocks_.end()) return CELL_ESRCH;
            if (it->second.readers <= 0) return CELL_EPERM;
            it->second.readers--;
            return CELL_OK;
        }
        case SYS_RWLOCK_WLOCK:
        case SYS_RWLOCK_TRYWLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t tid = CurrentThreadId();
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = rwlocks_.find(id);
            if (it == rwlocks_.end()) return CELL_ESRCH;
            if (it->second.writer != 0ULL || it->second.readers > 0) return CELL_EBUSY;
            it->second.writer = tid;
            return CELL_OK;
        }
        case SYS_RWLOCK_WUNLOCK: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t tid = CurrentThreadId();
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = rwlocks_.find(id);
            if (it == rwlocks_.end()) return CELL_ESRCH;
            if (it->second.writer != tid) return CELL_EPERM;
            it->second.writer = 0ULL;
            return CELL_OK;
        }

        case SYS_TIME_GET_SYSTEM_TIME: {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        }
        case SYS_PRX_GET_MODULE_ID_BY_ADDRESS:
        case SYS_PRX_GET_MODULE_ID_BY_NAME:
            return static_cast<int64_t>(0x8001112EULL); // CELL_PRX_ERROR_UNKNOWN_MODULE (safe when unmapped)
        case SYS_PRX_GET_MODULE_LIST: {
            const uint32_t info_addr = static_cast<uint32_t>(ppu.gpr[4]);
            if (mem && info_addr + 8 <= mem_size) {
                write_be32(mem + info_addr, 0u); // count = 0
                write_be32(mem + info_addr + 4, 0u);
            }
            return CELL_OK;
        }
        case SYS_PRX_GET_MODULE_INFO:
            return static_cast<int64_t>(0x8001112EULL);
        case SYS_PRX_LOAD_MODULE:
        case SYS_PRX_REGISTER_MODULE:
            return static_cast<int64_t>(next_id_.fetch_add(1));
        case SYS_PRX_START_MODULE:
        case SYS_PRX_STOP_MODULE:
        case SYS_PRX_UNLOAD_MODULE:
            return CELL_OK;

        case SYS_TIMER_START: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            const uint64_t basetime = ppu.gpr[4];
            const uint64_t period = ppu.gpr[5];
            std::lock_guard<std::mutex> lock(sync_mu_);
            auto it = timers_.find(id);
            if (it == timers_.end()) return CELL_ESRCH;
            it->second.running = true;
            it->second.next_expire_us = basetime;
            it->second.period_us = period;
            return CELL_OK;
        }
        case SYS_TIMER_CONNECT_EVENT_QUEUE:
        case SYS_TIMER_DISCONNECT_EVENT_QUEUE: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(sync_mu_);
            return timers_.count(id) ? CELL_OK : CELL_ESRCH;
        }
        case SYS_EVENT_PORT_DISCONNECT: {
            const uint32_t id = static_cast<uint32_t>(ppu.gpr[3]);
            std::lock_guard<std::mutex> lock(eq_mu_);
            auto it = event_ports_.find(id);
            if (it == event_ports_.end()) return CELL_ESRCH;
            it->second.connected_queue_id = 0;
            return CELL_OK;
        }

        default: {
            std::lock_guard<std::mutex> lock(diag_mu_);
            if (std::find(unimplemented_.begin(), unimplemented_.end(), syscall_num) == unimplemented_.end()) {
                unimplemented_.push_back(syscall_num);
            }
            return CELL_ENOSYS;
        }
    }
}

} // namespace rpcs3_wasm
