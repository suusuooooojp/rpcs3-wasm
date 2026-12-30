import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';
import { pathToFileURL } from 'node:url';

import { MemoryMonitor, MEMORY_LIMIT_BYTES, MEMORY_WARN_BYTES, MEMORY_EVICT_BYTES } from '../../web/js/memory_monitor.js';
import { StorageManager } from '../../web/js/storage_manager.js';
import { AudioManager } from '../../web/js/audio_manager.js';
import { InputManager, DS3_BUTTONS } from '../../web/js/input_manager.js';
import { WebGpuRenderer } from '../../web/js/webgpu_renderer.js';

let passed = 0;
function check(cond, name) {
    assert.ok(cond, name);
    passed++;
}

async function main() {
    // 1. MemoryMonitor thresholds
    check(MEMORY_LIMIT_BYTES === 2_300_000_000, 'memory limit is 2,300,000,000 bytes');
    check(MEMORY_WARN_BYTES === 1_840_000_000, 'warning threshold is 80%');
    check(MEMORY_EVICT_BYTES === 2_070_000_000, 'eviction threshold is 90%');

    const mm = new MemoryMonitor({
        getWasmHeapBytes: () => 1_900_000_000,
        getTotalTrackedBytes: () => 1_900_000_000
    });
    const warnSnap = mm.sample();
    check(warnSnap.status === 'WARNING', 'status WARNING at >80%');

    const mm2 = new MemoryMonitor({
        getWasmHeapBytes: () => 2_100_000_000,
        getTotalTrackedBytes: () => 2_100_000_000
    });
    check(mm2.sample().status === 'EVICTING', 'status EVICTING at >90%');

    // 2. StorageManager memory fallback in Node
    const sm = new StorageManager();
    await sm.init('auto');
    await sm.saveFile('homebrew.elf', new Uint8Array([0x7F, 0x45, 0x4C, 0x46]));
    const files = await sm.listFiles();
    check(files.length === 1 && files[0].name === 'homebrew.elf', 'StorageManager save & list');
    const readBack = await sm.readFile('homebrew.elf');
    check(readBack && readBack.length === 4 && readBack[0] === 0x7F && readBack[1] === 0x45, 'StorageManager readFile round-trip');
    await sm.clearAll();
    check((await sm.listFiles()).length === 0, 'StorageManager clearAll');

    // 3. AudioManager graceful unavailable handling in Node
    const am = new AudioManager();
    const audioRes = await am.init();
    check(audioRes.available === false && am.state === 'Unavailable', 'AudioManager reports unavailable explicitly');

    // 4. InputManager keyboard fallback mapping
    const im = new InputManager();
    im.keysDown.add('KeyZ');
    const pad = im.pollPad(0);
    check(pad.connected && (pad.buttons & DS3_BUTTONS.CROSS) !== 0, 'InputManager maps KeyZ -> Cross');

    // 5. WebGpuRenderer explicit warning when navigator.gpu absent
    const wr = new WebGpuRenderer(null);
    const gpuCaps = await wr.init();
    check(gpuCaps.available === false && gpuCaps.warnings.length > 0, 'WebGpuRenderer warns when WebGPU unavailable');

    // 6. Real compiled WASM module smoke test (if built)
    const wasmJsPath = path.resolve('web/wasm/rpcs3_wasm.js');
    if (fs.existsSync(wasmJsPath)) {
        const require = createRequire(import.meta.url);
        const createRpcs3Wasm = require(wasmJsPath);
        const mod = await createRpcs3Wasm();
        check(mod._rpcs3_wasm_init(4 * 1024 * 1024, 0) === 0, 'WASM module init returns 0');
        check(Number(mod._rpcs3_wasm_get_memory_limit_bytes()) === 2_300_000_000, 'WASM memory limit export == 2.3GB');
        mod._rpcs3_wasm_ppu_write_be32(0x1000, 0xDEADBEEF);
        check((mod._rpcs3_wasm_ppu_read_be32(0x1000) >>> 0) === 0xDEADBEEF, 'WASM PPU big-endian write/read');
        const vsWgsl = mod.UTF8ToString(mod._rpcs3_wasm_get_default_vertex_wgsl());
        const fsWgsl = mod.UTF8ToString(mod._rpcs3_wasm_get_default_fragment_wgsl());
        check(vsWgsl.includes('@vertex') && fsWgsl.includes('@fragment'), 'WASM RSX returns valid WGSL stages');
        check(Number(mod._rpcs3_wasm_rsx_end_frame()) === 1, 'WASM RSX end frame fence == 1');
        const commit = mod.UTF8ToString(mod._rpcs3_wasm_get_upstream_commit());
        check(commit === '127867be7ace3eb40b2bdc0ac0b2e75bfedce18b', 'WASM pinned upstream commit matches');
        const ver = mod.UTF8ToString(mod._rpcs3_wasm_get_version());
        check(ver === '2.00.0-wasm', 'WASM version is 2.00.0-wasm');
        // Verify non-silent PCM sine wave generation through WASM AudioBridge
        const pushedFrames = mod._rpcs3_wasm_push_test_tone(440.0, 256);
        check(pushedFrames === 256, 'WASM push_test_tone pushed 256 frames');
        check(mod._rpcs3_wasm_get_audio_available() === 256, 'WASM audio available == 256');
        const pcmPtr = mod._malloc(256 * 2 * 4);
        const pulledFrames = mod._rpcs3_wasm_pull_audio(pcmPtr, 256);
        check(pulledFrames === 256, 'WASM pull_audio returned 256 frames');
        const pcmSlice = mod.HEAPF32.subarray(pcmPtr >> 2, (pcmPtr >> 2) + 512);
        let peak = 0;
        for (let i = 0; i < pcmSlice.length; i++) peak = Math.max(peak, Math.abs(pcmSlice[i]));
        mod._free(pcmPtr);
        check(peak > 0.1 && peak <= 0.3, `WASM PCM sine wave non-silent (peak=${peak.toFixed(3)})`);
        // Verify RSX command submit & diagnostic counters
        mod._rpcs3_wasm_rsx_submit_cmd(0x1814, (2 << 24) | 0); // NV4097_DRAW_ARRAYS count=3
        check(Number(mod._rpcs3_wasm_rsx_get_draws_issued()) >= 1, 'WASM RSX DRAW_ARRAYS increments draw counter');
        check(mod._rpcs3_wasm_rsx_get_recorded_draw_count() >= 1, 'WASM RSX recorded draw list has >= 1 draw');
        const drawPtr = mod._malloc(40);
        check(mod._rpcs3_wasm_rsx_get_recorded_draw(0, drawPtr) === 0, 'WASM RSX get_recorded_draw succeeds');
        check(mod.HEAPU32[(drawPtr >> 2) + 2] === 3, 'WASM RSX draw vertex count == 3');
        mod._free(drawPtr);
        mod._rpcs3_wasm_rsx_clear_recorded_draws();
        check(mod._rpcs3_wasm_rsx_get_recorded_draw_count() === 0, 'WASM RSX clear_recorded_draws empties queue');
        mod._rpcs3_wasm_rsx_submit_cmd(0x1D90, 0xFFFF0000); // ARGB red
        const ccPtr = mod._malloc(16);
        mod._rpcs3_wasm_rsx_get_clear_color(ccPtr);
        check(Math.abs(mod.HEAPF32[(ccPtr >> 2) + 0] - 1.0) < 0.01 && mod.HEAPF32[(ccPtr >> 2) + 1] === 0.0, 'WASM RSX clear color decoded as red');
        mod._free(ccPtr);
        mod._rpcs3_wasm_rsx_submit_cmd(0x1FF0, 0x42); // unknown NV4097 method
        check(mod._rpcs3_wasm_rsx_get_unhandled_count() >= 1, 'WASM RSX records unhandled NV4097 method');
        check(Number(mod._rpcs3_wasm_ppu_get_executed()) >= 0, 'WASM PPU executed export works');
        check(Number(mod._rpcs3_wasm_spu_get_executed()) >= 0, 'WASM SPU executed export works');
        // Verify VFS file mount export
        const pathBytes = new TextEncoder().encode('/dev_hdd0/smoke.bin\0');
        const pPtr = mod._malloc(pathBytes.byteLength);
        mod.HEAPU8.set(pathBytes, pPtr);
        const mountRc = mod._rpcs3_wasm_mount_vfs_file(pPtr, 0, 0);
        mod._free(pPtr);
        check(mountRc === 0, 'WASM _rpcs3_wasm_mount_vfs_file returns 0');
        // Verify SELF magic rejection via real JS->WASM malloc/HEAPU8/free path
        const selfBytes = new Uint8Array(128);
        selfBytes[0] = 0x53; selfBytes[1] = 0x43; selfBytes[2] = 0x45; selfBytes[3] = 0x00;
        const ptr = mod._malloc(selfBytes.byteLength);
        mod.HEAPU8.set(selfBytes, ptr);
        const rc = mod._rpcs3_wasm_load_elf(ptr, selfBytes.byteLength);
        mod._free(ptr);
        check(rc === -2, 'WASM _rpcs3_wasm_load_elf explicitly rejects SELF (-2)');
        const errMsg = mod.UTF8ToString(mod._rpcs3_wasm_get_last_error());
        check(errMsg.includes('SELF'), 'WASM last_error describes SELF rejection');
        // Verify PRX/HLE exports & encrypted SPRX rejection
        check(mod._rpcs3_wasm_prx_get_loaded_count() === 0, 'WASM PRX loaded count starts at 0');
        check(mod._rpcs3_wasm_hle_get_unresolved_count() === 0, 'WASM HLE unresolved count starts at 0');
        const prxPtr = mod._malloc(selfBytes.byteLength);
        mod.HEAPU8.set(selfBytes, prxPtr);
        const prxRc = mod._rpcs3_wasm_load_prx(prxPtr, selfBytes.byteLength, 0x00100000);
        mod._free(prxPtr);
        check(prxRc === -2, 'WASM _rpcs3_wasm_load_prx explicitly rejects encrypted SPRX/SELF (-2)');
        check(mod._rpcs3_wasm_unload_prx(999) === -1, 'WASM _rpcs3_wasm_unload_prx returns -1 for unknown handle');
        check(typeof mod._rpcs3_wasm_ppu_get_cia === 'function' &&
              typeof mod._rpcs3_wasm_ppu_get_trap_reason === 'function' &&
              typeof mod._rpcs3_wasm_ppu_get_trap_info === 'function',
              'WASM exports PPU CIA/trap diagnostics');
        check(mod._rpcs3_wasm_ppu_get_trap_reason() === 0, 'WASM initial PPU trap_reason is None (0)');
        check(typeof mod._rpcs3_wasm_ppu_get_jit_insns === 'function' &&
              typeof mod._rpcs3_wasm_ppu_get_jit_blocks === 'function',
              'WASM exports PPU JIT stats getters');
        // Verify live auto-promotion to PpuJitIr on a hot loop at PC=0x0 (reset starts CIA=0)
        mod._rpcs3_wasm_reset();
        mod._rpcs3_wasm_ppu_write_be32(0x0000, ((14 << 26) | (3 << 21) | (3 << 16) | 1) >>> 0); // addi r3, r3, 1
        mod._rpcs3_wasm_ppu_write_be32(0x0004, ((18 << 26) | (0x03FFFFFC)) >>> 0);              // b -4 (to 0x0)
        mod._rpcs3_wasm_step_ppu(500n);
        check(Number(mod._rpcs3_wasm_ppu_get_jit_insns()) > 0 &&
              mod._rpcs3_wasm_ppu_get_jit_blocks() >= 1,
              'WASM _rpcs3_wasm_step_ppu auto-promotes hot basic block to PpuJitIr');
        mod._rpcs3_wasm_reset();
    } else {
        console.log('[WARN] web/wasm/rpcs3_wasm.js not present; skipped WASM load check');
    }

    // 7. UI fidelity sanity checks (RPCS3 upstream icons + Memory Monitor IDs)
    const html = fs.readFileSync(path.resolve('web/index.html'), 'utf8');
    for (const marker of ['open.png', 'play.png', 'stop.png', 'configure.png', 'controllers.png', 'DualShock_3.svg', 'mem-wasm', 'mem-js', 'mem-gpu', 'mem-cache', 'mem-total', 'mem-limit', 'mem-warning']) {
        check(html.includes(marker), `index.html contains ${marker}`);
    }

    // 8. Streaming ISO9660 (virtual 2 GiB sparse image) + PARAM.SFO parser
    {
        const { Iso9660StreamReader, parseParamSfo, ISO_SECTOR_SIZE } = await import('../../web/js/iso9660_stream.js');
        const writeLe32 = (b, o, v) => { b[o] = v & 0xFF; b[o + 1] = (v >>> 8) & 0xFF; b[o + 2] = (v >>> 16) & 0xFF; b[o + 3] = (v >>> 24) & 0xFF; };
        const writeLe16 = (b, o, v) => { b[o] = v & 0xFF; b[o + 1] = (v >>> 8) & 0xFF; };
        const sectors = new Map();
        const setSector = (lba, data) => sectors.set(lba, data);
        const mkSec = () => new Uint8Array(ISO_SECTOR_SIZE);
        const addRec = (buf, pos, lba, sz, flags, id) => {
            let len = 33 + id.length;
            if (len & 1) len++;
            buf[pos] = len;
            writeLe32(buf, pos + 2, lba);
            writeLe32(buf, pos + 10, sz);
            buf[pos + 25] = flags;
            buf[pos + 32] = id.length;
            for (let i = 0; i < id.length; i++) buf[pos + 33 + i] = id.charCodeAt(i);
            return pos + len;
        };

        // PVD (sector 16)
        const pvd = mkSec();
        pvd[0] = 0x01;
        pvd.set([0x43, 0x44, 0x30, 0x30, 0x31, 0x01], 1);
        const vol = 'STREAM_TEST_ISO';
        pvd.fill(0x20, 40, 72);
        for (let i = 0; i < vol.length; i++) pvd[40 + i] = vol.charCodeAt(i);
        pvd[156] = 34;
        writeLe32(pvd, 158, 18);
        writeLe32(pvd, 166, ISO_SECTOR_SIZE);
        setSector(16, pvd);

        // Minimal PARAM.SFO: TITLE="My Homebrew", TITLE_ID="HOME00001"
        const sfo = new Uint8Array(128);
        sfo.set([0x00, 0x50, 0x53, 0x46], 0);
        writeLe32(sfo, 4, 0x00000101);
        writeLe32(sfo, 8, 52);  // keyTableStart
        writeLe32(sfo, 12, 72); // dataTableStart
        writeLe32(sfo, 16, 2);  // 2 entries
        // entry 0: TITLE
        writeLe16(sfo, 20, 0); writeLe16(sfo, 22, 0x0204); writeLe32(sfo, 24, 12); writeLe32(sfo, 28, 16); writeLe32(sfo, 32, 0);
        // entry 1: TITLE_ID
        writeLe16(sfo, 36, 6); writeLe16(sfo, 38, 0x0204); writeLe32(sfo, 40, 10); writeLe32(sfo, 44, 16); writeLe32(sfo, 48, 16);
        const enc = new TextEncoder();
        sfo.set(enc.encode('TITLE\0TITLE_ID\0'), 52);
        sfo.set(enc.encode('My Homebrew\0'), 72);
        sfo.set(enc.encode('HOME00001\0'), 88);

        const sfoSec = mkSec();
        sfoSec.set(sfo, 0);
        setSector(21, sfoSec);

        const ebootBytes = new Uint8Array([0x7F, 0x45, 0x4C, 0x46, 0x02, 0x02, 0x01, 0x00]);
        const ebootSec = mkSec();
        ebootSec.set(ebootBytes, 0);
        setSector(22, ebootSec);

        // Root dir (18) -> PS3_GAME (19)
        const rootDir = mkSec();
        let p = 0;
        p = addRec(rootDir, p, 18, ISO_SECTOR_SIZE, 0x02, '\0');
        p = addRec(rootDir, p, 18, ISO_SECTOR_SIZE, 0x02, '\x01');
        addRec(rootDir, p, 19, ISO_SECTOR_SIZE, 0x02, 'PS3_GAME');
        setSector(18, rootDir);

        // PS3_GAME (19) -> PARAM.SFO;1 (21), USRDIR (20)
        const gameDir = mkSec();
        p = 0;
        p = addRec(gameDir, p, 19, ISO_SECTOR_SIZE, 0x02, '\0');
        p = addRec(gameDir, p, 18, ISO_SECTOR_SIZE, 0x02, '\x01');
        p = addRec(gameDir, p, 21, sfo.byteLength, 0x00, 'PARAM.SFO;1');
        addRec(gameDir, p, 20, ISO_SECTOR_SIZE, 0x02, 'USRDIR');
        setSector(19, gameDir);

        // USRDIR (20) -> EBOOT.BIN;1 (22)
        const usrDir = mkSec();
        p = 0;
        p = addRec(usrDir, p, 20, ISO_SECTOR_SIZE, 0x02, '\0');
        p = addRec(usrDir, p, 19, ISO_SECTOR_SIZE, 0x02, '\x01');
        addRec(usrDir, p, 22, ebootBytes.byteLength, 0x00, 'EBOOT.BIN;1');
        setSector(20, usrDir);

        // Sparse virtual 2 GiB file handle
        const sparse2GiB = {
            size: 2 * 1024 * 1024 * 1024,
            slice(start, end) {
                return {
                    async arrayBuffer() {
                        const out = new Uint8Array(end - start);
                        for (let off = start; off < end; ) {
                            const lba = Math.floor(off / ISO_SECTOR_SIZE);
                            const inSec = off % ISO_SECTOR_SIZE;
                            const take = Math.min(ISO_SECTOR_SIZE - inSec, end - off);
                            const sec = sectors.get(lba);
                            if (sec) out.set(sec.subarray(inSec, inSec + take), off - start);
                            off += take;
                        }
                        return out.buffer;
                    }
                };
            }
        };

        const reader = new Iso9660StreamReader(sparse2GiB);
        await reader.parse();
        check(reader.volumeId === 'STREAM_TEST_ISO', 'Iso9660StreamReader parses VolumeId from virtual 2 GiB ISO');
        check(reader.totalBytesRead < 64 * 1024, 'Iso9660StreamReader reads < 64 KiB on virtual 2 GiB ISO');
        const parsedSfo = await reader.readParamSfo();
        check(parsedSfo && parsedSfo.TITLE === 'My Homebrew' && parsedSfo.TITLE_ID === 'HOME00001', 'parseParamSfo extracts TITLE and TITLE_ID');
        const boot = reader.findBootExecutable();
        check(boot && boot.path === 'PS3_GAME/USRDIR/EBOOT.BIN', 'Iso9660StreamReader locates EBOOT.BIN without ;1');
        const readBoot = await reader.readFile(boot);
        check(readBoot.byteLength === ebootBytes.byteLength && readBoot[0] === 0x7F, 'Iso9660StreamReader reads EBOOT.BIN slice accurately');
        check(parseParamSfo(new Uint8Array([1, 2, 3, 4])) === null, 'parseParamSfo rejects invalid magic');
    }

    // Verify reset() preserves registered core HLE modules and guest PPC64 sc -> HLE stub works
    {
        const wasmFactory = (await import('../../web/wasm/rpcs3_wasm.js')).default;
        const mod = await wasmFactory();
        mod._rpcs3_wasm_init(4 * 1024 * 1024, 0);
        const beforeReset = mod._rpcs3_wasm_hle_get_registered_count();
        check(beforeReset >= 150, `HLE registered count before reset >= 150 (got ${beforeReset})`);
        mod._rpcs3_wasm_reset();
        const afterReset = mod._rpcs3_wasm_hle_get_registered_count();
        check(afterReset >= 150 && afterReset === beforeReset, `HLE registered count preserved after reset() (got ${afterReset})`);

        // Build a minimal big-endian PPC64 ELF that invokes HLE cellGcmSys via sc (r11 = 0xFFFF0000):
        //   1. cellGcmSetFlip(0xDC09357E) with buf_id=2 -> queues flip
        //   2. cellGcmGetFlipStatus(0x72A577CE) -> returns 1 in r3
        //   3. Saves return value in r20, then SYS_PPU_THREAD_EXIT (r11=41)
        const base = 0x10000;
        const strOff = 0x200; // module name at base + 0x200
        const code = [];
        const emit = (w) => code.push(w >>> 0);
        const lis = (rt, imm16) => (15 << 26) | (rt << 21) | (0 << 16) | (imm16 & 0xFFFF);
        const ori = (ra, rs, imm16) => (24 << 26) | (rs << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const addi = (rt, ra, imm16) => (14 << 26) | (rt << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const SC = 0x44000002;

        // r11 = 0x00000000FFFF0000 (HLE dispatch sentinel; clear sign-extended upper 32 bits)
        emit(lis(11, 0xFFFF));
        emit(0x796B0020); // clrldi r11, r11, 32
        // r3 = base + strOff ("cellGcmSys")
        emit(lis(3, ((base + strOff) >>> 16) & 0xFFFF));
        emit(ori(3, 3, (base + strOff) & 0xFFFF));
        // r4 = 0xDC09357E (cellGcmSetFlip)
        emit(lis(4, 0xDC09));
        emit(ori(4, 4, 0x357E));
        // r5 = 2 (buf_id)
        emit(addi(5, 0, 2));
        emit(SC);

        // Second call: cellGcmGetFlipStatus (0x72A577CE)
        emit(lis(11, 0xFFFF));
        emit(0x796B0020); // clrldi r11, r11, 32
        emit(lis(3, ((base + strOff) >>> 16) & 0xFFFF));
        emit(ori(3, 3, (base + strOff) & 0xFFFF));
        emit(lis(4, 0x72A5));
        emit(ori(4, 4, 0x77CE));
        emit(SC);

        // Save r3 -> r20 (addi r20, r3, 0)
        emit(addi(20, 3, 0));
        // SYS_PPU_THREAD_EXIT (r11 = 41)
        emit(addi(11, 0, 41));
        emit(SC);

        const segSize = 0x300;
        const ehdrSize = 64;
        const phdrSize = 56;
        const fileOff = ehdrSize + phdrSize;
        const elf = new Uint8Array(fileOff + segSize);
        const dv = new DataView(elf.buffer);
        // ELF64 BE magic + header
        elf[0] = 0x7F; elf[1] = 0x45; elf[2] = 0x4C; elf[3] = 0x46;
        elf[4] = 2; elf[5] = 2; elf[6] = 1; elf[7] = 0x66;
        dv.setUint16(16, 2, false);   // ET_EXEC
        dv.setUint16(18, 21, false);  // EM_PPC64
        dv.setUint32(20, 1, false);
        dv.setBigUint64(24, BigInt(base), false); // e_entry
        dv.setBigUint64(32, BigInt(ehdrSize), false); // e_phoff
        dv.setUint16(52, ehdrSize, false);
        dv.setUint16(54, phdrSize, false);
        dv.setUint16(56, 1, false);   // e_phnum

        // PT_LOAD program header
        dv.setUint32(ehdrSize + 0, 1, false);
        dv.setUint32(ehdrSize + 4, 5, false); // PF_R | PF_X
        dv.setBigUint64(ehdrSize + 8, BigInt(fileOff), false);
        dv.setBigUint64(ehdrSize + 16, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 24, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 32, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 40, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 48, 0x1000n, false);

        for (let i = 0; i < code.length; i++) {
            dv.setUint32(fileOff + i * 4, code[i], false);
        }
        const modName = 'cellGcmSys\0';
        for (let i = 0; i < modName.length; i++) {
            elf[fileOff + strOff + i] = modName.charCodeAt(i);
        }

        const ptr = mod._malloc(elf.length);
        mod.HEAPU8.set(elf, ptr);
        const rc = mod._rpcs3_wasm_load_elf(ptr, elf.length);
        mod._free(ptr);
        check(rc === 0, `load_elf for guest HLE sc test succeeded (rc=${rc})`);
        const steps = Number(mod._rpcs3_wasm_step_ppu(64n));
        check(steps > 0, `step_ppu executed guest HLE sc program (steps=${steps})`);
        const flipStatus = Number(mod._rpcs3_wasm_ppu_get_gpr(20));
        check(flipStatus === 1, `guest sc cellGcmSetFlip -> cellGcmGetFlipStatus returned 1 (got ${flipStatus})`);
    }

    // E2E Test A: PRX import stub (`bl stub`) -> automatic HLE trap (NO r11 = 0xFFFF0000 sentinel)
    {
        const wasmFactory = (await import('../../web/wasm/rpcs3_wasm.js')).default;
        const mod = await wasmFactory();
        mod._rpcs3_wasm_init(4 * 1024 * 1024, 0);
        mod._rpcs3_wasm_reset();

        const regStub = (name, nid) => {
            const bytes = new TextEncoder().encode(name + '\0');
            const p = mod._malloc(bytes.length);
            mod.HEAPU8.set(bytes, p);
            const addr = mod._rpcs3_wasm_hle_register_stub(p, nid >>> 0);
            mod._free(p);
            return addr >>> 0;
        };
        const setFlipStub = regStub('cellGcmSys', 0xDC09357E);
        const getFlipStub = regStub('cellGcmSys', 0x72A577CE);
        check(setFlipStub >= 0x001E0000 && getFlipStub === setFlipStub + 8,
            `HLE stub trampolines allocated (setFlip=0x${setFlipStub.toString(16)}, getFlip=0x${getFlipStub.toString(16)})`);

        const base = 0x10000;
        const addi = (rt, ra, imm16) => (14 << 26) | (rt << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const bl = (fromPc, targetPc) => (18 << 26) | (((targetPc - fromPc) & 0x03FFFFFC) >>> 0) | 1;
        const SC = 0x44000002;
        const code = [
            addi(11, 0, 999),                 // unrelated r11 (proves 0xFFFF0000 is NOT needed)
            addi(3, 0, 2),                    // r3 = buf_id 2
            bl(base + 8, setFlipStub),        // bl cellGcmSetFlip
            bl(base + 12, getFlipStub),       // bl cellGcmGetFlipStatus -> returns 1 in r3
            addi(20, 3, 0),                   // save return value in r20
            addi(11, 0, 41),                  // SYS_PPU_THREAD_EXIT
            SC,
        ];

        const segSize = 0x100;
        const ehdrSize = 64;
        const phdrSize = 56;
        const fileOff = ehdrSize + phdrSize;
        const elf = new Uint8Array(fileOff + segSize);
        const dv = new DataView(elf.buffer);
        elf[0] = 0x7F; elf[1] = 0x45; elf[2] = 0x4C; elf[3] = 0x46;
        elf[4] = 2; elf[5] = 2; elf[6] = 1; elf[7] = 0x66;
        dv.setUint16(16, 2, false);
        dv.setUint16(18, 21, false);
        dv.setUint32(20, 1, false);
        dv.setBigUint64(24, BigInt(base), false);
        dv.setBigUint64(32, BigInt(ehdrSize), false);
        dv.setUint16(52, ehdrSize, false);
        dv.setUint16(54, phdrSize, false);
        dv.setUint16(56, 1, false);
        dv.setUint32(ehdrSize + 0, 1, false);
        dv.setUint32(ehdrSize + 4, 5, false);
        dv.setBigUint64(ehdrSize + 8, BigInt(fileOff), false);
        dv.setBigUint64(ehdrSize + 16, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 24, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 32, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 40, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 48, 0x1000n, false);
        for (let i = 0; i < code.length; i++) dv.setUint32(fileOff + i * 4, code[i], false);

        const ptr = mod._malloc(elf.length);
        mod.HEAPU8.set(elf, ptr);
        const rc = mod._rpcs3_wasm_load_elf(ptr, elf.length);
        mod._free(ptr);
        check(rc === 0, `load_elf for bl-stub HLE test succeeded (rc=${rc})`);
        const steps = Number(mod._rpcs3_wasm_step_ppu(64n));
        check(steps > 0, `step_ppu executed bl-stub HLE ELF64 (steps=${steps})`);
        const r20 = Number(mod._rpcs3_wasm_ppu_get_gpr(20));
        check(r20 === 1, `bl-stub cellGcmSetFlip -> cellGcmGetFlipStatus returned 1 without r11 sentinel (got ${r20})`);
    }

    // E2E Test B: Real PPC64 ELF64 2-thread cooperative switching via Lv2PriorityScheduler::Tick()
    {
        const wasmFactory = (await import('../../web/wasm/rpcs3_wasm.js')).default;
        const mod = await wasmFactory();
        mod._rpcs3_wasm_init(4 * 1024 * 1024, 0);
        mod._rpcs3_wasm_reset();

        const base = 0x10000;
        const workerOff = 0x200;
        const workerEntry = base + workerOff;
        const sharedBase = 0x00100000; // [0]=main start, [4]=worker marker, [8]=out_tid, [12]=main resumed

        const lis = (rt, imm16) => (15 << 26) | (rt << 21) | (0 << 16) | (imm16 & 0xFFFF);
        const ori = (ra, rs, imm16) => (24 << 26) | (rs << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const oris = (ra, rs, imm16) => (25 << 26) | (rs << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const addi = (rt, ra, imm16) => (14 << 26) | (rt << 21) | (ra << 16) | (imm16 & 0xFFFF);
        const stw = (rs, d, ra) => (36 << 26) | (rs << 21) | (ra << 16) | (d & 0xFFFF);
        const lwz = (rt, d, ra) => (32 << 26) | (rt << 21) | (ra << 16) | (d & 0xFFFF);
        const SC = 0x44000002;

        const mainCode = [
            // r10 = sharedBase (0x00100000)
            lis(10, (sharedBase >>> 16) & 0xFFFF),
            // *(u32*)(sharedBase + 0) = 0x11110001
            lis(9, 0x1111),
            ori(9, 9, 0x0001),
            stw(9, 0, 10),
            // SYS_PPU_THREAD_CREATE(r3=sharedBase+8, r4=workerEntry, r5=0x42, r6=1000, r7=0x10000, r8=1)
            addi(3, 10, 8),
            lis(4, (workerEntry >>> 16) & 0xFFFF),
            ori(4, 4, workerEntry & 0xFFFF),
            addi(5, 0, 0x42),
            addi(6, 0, 1000),
            lis(7, 1),
            addi(8, 0, 1),
            addi(11, 0, 52),
            SC,
            // SYS_PPU_THREAD_YIELD (r11=43) -> switches to worker tid=2 via Lv2PriorityScheduler
            addi(11, 0, 43),
            SC,
            // Resumed after worker exited! Read worker marker into r21, write 0x33330001 to sharedBase+12
            lwz(21, 4, 10),
            lis(9, 0x3333),
            ori(9, 9, 0x0001),
            stw(9, 12, 10),
            // SYS_PPU_THREAD_EXIT (r11=41)
            addi(11, 0, 41),
            SC,
        ];

        const workerCode = [
            // r10 = sharedBase (0x00100000), r3 = arg (0x42)
            lis(10, (sharedBase >>> 16) & 0xFFFF),
            oris(9, 3, 0x2222), // r9 = 0x22220042
            stw(9, 4, 10),      // *(u32*)(sharedBase + 4) = 0x22220042
            addi(11, 0, 41),    // SYS_PPU_THREAD_EXIT -> switches back to main tid=1
            SC,
        ];

        const segSize = 0x400;
        const ehdrSize = 64;
        const phdrSize = 56;
        const fileOff = ehdrSize + phdrSize;
        const elf = new Uint8Array(fileOff + segSize);
        const dv = new DataView(elf.buffer);
        elf[0] = 0x7F; elf[1] = 0x45; elf[2] = 0x4C; elf[3] = 0x46;
        elf[4] = 2; elf[5] = 2; elf[6] = 1; elf[7] = 0x66;
        dv.setUint16(16, 2, false);
        dv.setUint16(18, 21, false);
        dv.setUint32(20, 1, false);
        dv.setBigUint64(24, BigInt(base), false);
        dv.setBigUint64(32, BigInt(ehdrSize), false);
        dv.setUint16(52, ehdrSize, false);
        dv.setUint16(54, phdrSize, false);
        dv.setUint16(56, 1, false);
        dv.setUint32(ehdrSize + 0, 1, false);
        dv.setUint32(ehdrSize + 4, 7, false); // PF_R | PF_W | PF_X
        dv.setBigUint64(ehdrSize + 8, BigInt(fileOff), false);
        dv.setBigUint64(ehdrSize + 16, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 24, BigInt(base), false);
        dv.setBigUint64(ehdrSize + 32, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 40, BigInt(segSize), false);
        dv.setBigUint64(ehdrSize + 48, 0x1000n, false);
        for (let i = 0; i < mainCode.length; i++) dv.setUint32(fileOff + i * 4, mainCode[i], false);
        for (let i = 0; i < workerCode.length; i++) dv.setUint32(fileOff + workerOff + i * 4, workerCode[i], false);

        const ptr = mod._malloc(elf.length);
        mod.HEAPU8.set(elf, ptr);
        const rc = mod._rpcs3_wasm_load_elf(ptr, elf.length);
        mod._free(ptr);
        check(rc === 0, `load_elf for 2-thread ELF64 succeeded (rc=${rc})`);

        const steps = Number(mod._rpcs3_wasm_step_ppu(512n));
        const switches = mod._rpcs3_wasm_scheduler_context_switches();
        const m0 = mod._rpcs3_wasm_ppu_read_be32(sharedBase + 0) >>> 0;
        const m4 = mod._rpcs3_wasm_ppu_read_be32(sharedBase + 4) >>> 0;
        const m12 = mod._rpcs3_wasm_ppu_read_be32(sharedBase + 12) >>> 0;
        const r21 = Number(mod._rpcs3_wasm_ppu_get_gpr(21)) >>> 0;

        check(steps > 0 && switches >= 2, `2-thread ELF64 performed >= 2 scheduler context switches (steps=${steps}, switches=${switches})`);
        check(m0 === 0x11110001, `main thread wrote start marker (0x${m0.toString(16)})`);
        check(m4 === 0x22220042, `worker thread executed with arg=0x42 and wrote marker (0x${m4.toString(16)})`);
        check(m12 === 0x33330001, `main thread resumed after worker exit and wrote done marker (0x${m12.toString(16)})`);
        check(r21 === 0x22220042, `main thread observed worker's shared memory write in r21 (0x${r21.toString(16)})`);
    }

    // E2E Test C: Real 256 MiB XDR Main RAM + 256 MiB GDDR3 RSX Local VRAM configuration
    {
        const wasmFactory = (await import('../../web/wasm/rpcs3_wasm.js')).default;
        const mod = await wasmFactory();
        const rc = mod._rpcs3_wasm_init_ps3_256mb(0);
        check(rc === 0, `rpcs3_wasm_init_ps3_256mb returns 0 (got ${rc})`);
        const mainSize = mod._rpcs3_wasm_get_main_ram_size() >>> 0;
        const vramSize = mod._rpcs3_wasm_get_rsx_vram_size() >>> 0;
        check(mainSize === 256 * 1024 * 1024, `main RAM is 256 MiB (got ${mainSize})`);
        check(vramSize === 256 * 1024 * 1024, `RSX VRAM is 256 MiB (got ${vramSize})`);
        check(mod._rpcs3_wasm_rsx_vram_write_be32(0x0FFFF000, 0xCAFEBABE) === 0, 'RSX VRAM write near 256 MiB boundary succeeds');
        const readBack = mod._rpcs3_wasm_rsx_vram_read_be32(0x0FFFF000) >>> 0;
        check(readBack === 0xCAFEBABE, `RSX VRAM read near 256 MiB boundary matches (got 0x${readBack.toString(16)})`);
        const hleCount = mod._rpcs3_wasm_hle_get_registered_count();
        check(hleCount >= 175, `HLE registered unique NID count >= 175 (got ${hleCount})`);
    }

    console.log(`=== rpcs3-wasm JS Tests: ${passed} passed, 0 failed ===`);
}

main().catch((err) => {
    console.error('[FAIL]', err);
    process.exit(1);
});
