// Memory Monitor for rpcs3-wasm enforcing visibility into the 2,300,000,000 byte budget.
export const MEMORY_LIMIT_BYTES = 2_300_000_000;
export const MEMORY_WARN_BYTES = Math.floor(MEMORY_LIMIT_BYTES * 0.80);     // 1,840,000,000
export const MEMORY_EVICT_BYTES = Math.floor(MEMORY_LIMIT_BYTES * 0.90);    // 2,070,000,000
export const MEMORY_THROTTLE_BYTES = Math.floor(MEMORY_LIMIT_BYTES * 0.95); // 2,185,000,000

export class MemoryMonitor {
    constructor(host) {
        this.host = host;
        this.gpuBudgetBytes = 0;
        this.cacheBytes = 0;
        this.timer = null;
        this.onWarning = null;
    }

    getJsMemoryBytes() {
        if (typeof performance !== 'undefined' && performance.memory && typeof performance.memory.usedJSHeapSize === 'number') {
            return performance.memory.usedJSHeapSize;
        }
        return null;
    }

    sample() {
        const wasmBytes = this.host?.getWasmHeapBytes?.() ?? 0;
        const jsBytes = this.getJsMemoryBytes();
        if (jsBytes !== null && this.host?.reportJsBytes) {
            this.host.reportJsBytes(jsBytes);
        }
        const totalTracked = Math.max(
            this.host?.getTotalTrackedBytes?.() ?? 0,
            wasmBytes + (jsBytes ?? 0) + this.gpuBudgetBytes + this.cacheBytes
        );
        const ratio = totalTracked / MEMORY_LIMIT_BYTES;
        let status = 'NORMAL';
        let warning = 'OK (< 80%)';
        if (totalTracked >= MEMORY_LIMIT_BYTES) {
            status = 'CRITICAL';
            warning = 'HARD LIMIT REACHED — SAFE STOP';
        } else if (totalTracked >= MEMORY_THROTTLE_BYTES) {
            status = 'THROTTLE';
            warning = '>= 95% — Throttling allocations';
        } else if (totalTracked >= MEMORY_EVICT_BYTES) {
            status = 'EVICTING';
            warning = '>= 90% — Evicting caches';
        } else if (totalTracked >= MEMORY_WARN_BYTES) {
            status = 'WARNING';
            warning = '>= 80% — High memory usage';
        }

        return {
            wasmBytes,
            jsBytes,
            gpuBudgetBytes: this.gpuBudgetBytes,
            cacheBytes: this.cacheBytes,
            totalTracked,
            limitBytes: MEMORY_LIMIT_BYTES,
            percent: Math.min(100, ratio * 100),
            status,
            warning
        };
    }

    start(callback, intervalMs = 1000) {
        this.stop();
        const tick = () => {
            const snap = this.sample();
            callback(snap);
            if (snap.status === 'WARNING' || snap.status === 'EVICTING' || snap.status === 'CRITICAL') {
                if (this.onWarning) this.onWarning(snap);
            }
        };
        tick();
        this.timer = setInterval(tick, intervalMs);
    }

    stop() {
        if (this.timer) {
            clearInterval(this.timer);
            this.timer = null;
        }
    }
}

export function formatMB(bytes) {
    return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}
