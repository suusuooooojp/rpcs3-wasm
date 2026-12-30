// Emulator host bridging browser runtime to compiled Emscripten rpcs3_wasm module.
export class EmulatorHost {
    constructor() {
        this.module = null;
        this.initialized = false;
        this.runtimeFlags = {
            simd128: false,
            pthreads: false,
            crossOriginIsolated: typeof crossOriginIsolated !== 'undefined' ? crossOriginIsolated : false,
            cores: typeof navigator !== 'undefined' ? (navigator.hardwareConcurrency || 1) : 1
        };
    }

    async load(webgpuAvailable = false) {
        if (typeof globalThis.createRpcs3Wasm !== 'function') {
            try {
                await this._injectScript('wasm/rpcs3_wasm.js');
            } catch (err) {
                return { loaded: false, reason: `WASM loader script not found: ${err}` };
            }
        }

        try {
            this.module = await globalThis.createRpcs3Wasm();
            this.module._rpcs3_wasm_init(4 * 1024 * 1024, webgpuAvailable ? 1 : 0);
            this.initialized = true;

            const flags = this.module._rpcs3_wasm_get_runtime_flags();
            this.runtimeFlags.simd128 = Boolean(flags & 1);
            this.runtimeFlags.pthreads = Boolean(flags & 2);
            this.runtimeFlags.cores = this.module._rpcs3_wasm_get_hw_concurrency();

            return {
                loaded: true,
                version: this.getString(this.module._rpcs3_wasm_get_version()),
                upstreamCommit: this.getString(this.module._rpcs3_wasm_get_upstream_commit()),
                runtimeFlags: this.runtimeFlags
            };
        } catch (err) {
            return { loaded: false, reason: String(err) };
        }
    }

    _injectScript(src) {
        return new Promise((resolve, reject) => {
            const s = document.createElement('script');
            s.src = src;
            s.onload = () => resolve();
            s.onerror = (e) => reject(e);
            document.head.appendChild(s);
        });
    }

    getString(ptr) {
        if (!this.module || !ptr) return '';
        return this.module.UTF8ToString(ptr);
    }

    getWasmHeapBytes() {
        return this.initialized ? Number(this.module._rpcs3_wasm_get_wasm_heap_bytes()) : 0;
    }

    getTotalTrackedBytes() {
        return this.initialized ? Number(this.module._rpcs3_wasm_get_total_tracked_bytes()) : 0;
    }

    reportJsBytes(bytes) {
        if (this.initialized) {
            this.module._rpcs3_wasm_report_js_bytes(BigInt(Math.floor(bytes)));
        }
    }

    getDefaultVertexWgsl() {
        return this.initialized ? this.getString(this.module._rpcs3_wasm_get_default_vertex_wgsl()) : '';
    }

    getDefaultFragmentWgsl() {
        return this.initialized ? this.getString(this.module._rpcs3_wasm_get_default_fragment_wgsl()) : '';
    }

    updatePad(padIndex, state) {
        if (!this.initialized) return;
        this.module._rpcs3_wasm_update_pad(
            padIndex,
            state.connected ? 1 : 0,
            state.buttons >>> 0,
            state.lx, state.ly, state.rx, state.ry,
            state.l2, state.r2,
            state.rumbleSupported ? 1 : 0
        );
    }

    stepFrame(padState) {
        if (!this.initialized) return 0;
        if (padState) this.updatePad(0, padState);
        this.module._rpcs3_wasm_step_ppu(256n);
        this.module._rpcs3_wasm_step_spu(128n);
        return Number(this.module._rpcs3_wasm_rsx_end_frame());
    }

    runQuickSelfTest() {
        if (!this.initialized) return { ok: false, message: 'WASM not loaded' };
        // Verify big-endian write/read roundtrip & memory limit export
        this.module._rpcs3_wasm_ppu_write_be32(0x1000, 0xCAFEBABE);
        const val = this.module._rpcs3_wasm_ppu_read_be32(0x1000) >>> 0;
        const limit = Number(this.module._rpcs3_wasm_get_memory_limit_bytes());
        const ok = (val === 0xCAFEBABE) && (limit === 2_300_000_000);
        return {
            ok,
            beRoundtrip: `0x${val.toString(16).toUpperCase()}`,
            limitBytes: limit,
            simd128: this.runtimeFlags.simd128,
            pthreads: this.runtimeFlags.pthreads
        };
    }

    loadElf(uint8Bytes) {
        if (!this.initialized || !this.module._malloc || !this.module._free) {
            return { ok: false, error: 'WASM module not initialized or malloc/free unavailable' };
        }
        const ptr = this.module._malloc(uint8Bytes.byteLength);
        this.module.HEAPU8.set(uint8Bytes, ptr);
        const rc = this.module._rpcs3_wasm_load_elf(ptr, uint8Bytes.byteLength);
        this.module._free(ptr);
        if (rc !== 0) {
            return {
                ok: false,
                isEncryptedSelf: rc === -2,
                error: this.getString(this.module._rpcs3_wasm_get_last_error())
            };
        }
        return { ok: true };
    }

    loadIso(uint8Bytes) {
        if (!this.initialized || !this.module._malloc || !this.module._free || !this.module._rpcs3_wasm_load_iso) {
            return { ok: false, error: 'WASM ISO loader unavailable or not initialized' };
        }
        const ptr = this.module._malloc(uint8Bytes.byteLength);
        if (!ptr) {
            return { ok: false, error: 'WASM memory allocation failed for ISO buffer' };
        }
        this.module.HEAPU8.set(uint8Bytes, ptr);
        const rc = this.module._rpcs3_wasm_load_iso(ptr, uint8Bytes.byteLength);
        this.module._free(ptr);
        if (rc !== 0) {
            return {
                ok: false,
                code: rc,
                isEncryptedSelf: rc === -2,
                bootNotFound: rc === -3,
                error: this.getString(this.module._rpcs3_wasm_get_last_error())
            };
        }
        return { ok: true, code: 0 };
    }

    loadPrx(uint8Bytes, loadBase = 0x00100000) {
        if (!this.initialized || !this.module._malloc || !this.module._free) {
            return { ok: false, error: 'WASM module not initialized or malloc/free unavailable' };
        }
        const ptr = this.module._malloc(uint8Bytes.byteLength);
        this.module.HEAPU8.set(uint8Bytes, ptr);
        const rc = this.module._rpcs3_wasm_load_prx(ptr, uint8Bytes.byteLength, loadBase >>> 0);
        this.module._free(ptr);
        if (rc <= 0) {
            return {
                ok: false,
                isEncryptedSelf: rc === -2,
                error: this.getString(this.module._rpcs3_wasm_get_last_error())
            };
        }
        return { ok: true, handle: rc };
    }

    unloadPrx(handle) {
        if (!this.initialized) return false;
        return this.module._rpcs3_wasm_unload_prx(handle >>> 0) === 0;
    }

    getPrxLoadedCount() {
        return this.initialized ? this.module._rpcs3_wasm_prx_get_loaded_count() : 0;
    }

    getHleUnresolvedCount() {
        return this.initialized ? this.module._rpcs3_wasm_hle_get_unresolved_count() : 0;
    }

    getTty() {
        return this.initialized ? this.getString(this.module._rpcs3_wasm_get_tty()) : '';
    }

    clearTty() {
        if (this.initialized) this.module._rpcs3_wasm_clear_tty();
    }

    setAudioSampleRate(rate) {
        if (this.initialized) this.module._rpcs3_wasm_set_audio_sample_rate(rate >>> 0);
    }

    pullAudioFrames(frames = 256) {
        if (!this.initialized || !this.module._malloc || !this.module.HEAPF32) return null;
        const bytes = frames * 2 * 4;
        const ptr = this.module._malloc(bytes);
        const produced = this.module._rpcs3_wasm_pull_audio(ptr, frames);
        let copy = null;
        if (produced > 0) {
            const start = ptr >> 2;
            copy = this.module.HEAPF32.slice(start, start + produced * 2);
        }
        this.module._free(ptr);
        return copy;
    }

    mountVfsFile(vfsPath, uint8Bytes) {
        if (!this.initialized || !this.module._malloc || !this.module._free) return false;
        const enc = new TextEncoder();
        const pathBytes = enc.encode(vfsPath + '\0');
        const pathPtr = this.module._malloc(pathBytes.byteLength);
        this.module.HEAPU8.set(pathBytes, pathPtr);
        let dataPtr = 0;
        if (uint8Bytes && uint8Bytes.byteLength > 0) {
            dataPtr = this.module._malloc(uint8Bytes.byteLength);
            this.module.HEAPU8.set(uint8Bytes, dataPtr);
        }
        const rc = this.module._rpcs3_wasm_mount_vfs_file(pathPtr, dataPtr, uint8Bytes ? uint8Bytes.byteLength : 0);
        if (dataPtr) this.module._free(dataPtr);
        this.module._free(pathPtr);
        return rc === 0;
    }

    getRsxClearColor() {
        if (!this.initialized || !this.module._malloc || !this.module.HEAPF32) {
            return { r: 0.06, g: 0.09, b: 0.14, a: 1.0 };
        }
        const ptr = this.module._malloc(16);
        this.module._rpcs3_wasm_rsx_get_clear_color(ptr);
        const f = this.module.HEAPF32;
        const base = ptr >> 2;
        const color = { r: f[base], g: f[base + 1], b: f[base + 2], a: f[base + 3] };
        this.module._free(ptr);
        return color;
    }

    consumeRsxDraws() {
        if (!this.initialized || !this.module._malloc || !this.module.HEAPU32) return [];
        const count = this.module._rpcs3_wasm_rsx_get_recorded_draw_count();
        if (count === 0) return [];
        const ptr = this.module._malloc(40);
        const u = this.module.HEAPU32;
        const base = ptr >> 2;
        const draws = [];
        for (let i = 0; i < count; i++) {
            if (this.module._rpcs3_wasm_rsx_get_recorded_draw(i, ptr) === 0) {
                const flags = u[base + 8];
                draws.push({
                    primitive: u[base + 0],
                    firstVertex: u[base + 1],
                    vertexCount: u[base + 2],
                    indexed: u[base + 3] !== 0,
                    viewport: { x: u[base + 4], y: u[base + 5], width: u[base + 6], height: u[base + 7] },
                    depthTest: (flags & 1) !== 0,
                    depthWrite: (flags & 2) !== 0,
                    stencilTest: (flags & 4) !== 0,
                    blendEnable: (flags & 8) !== 0,
                    indexOffset: u[base + 9]
                });
            }
        }
        this.module._free(ptr);
        this.module._rpcs3_wasm_rsx_clear_recorded_draws();
        return draws;
    }

    reset() {
        if (this.initialized) this.module._rpcs3_wasm_reset();
    }
}
