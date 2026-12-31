// Bridge from WASM RsxCommandProcessor (NV4097 recorded draw list + clear state)
// into the host WebGpuRenderer.

export const NV4097 = Object.freeze({
    SET_BLEND_ENABLE:        0x0310,
    SET_VIEWPORT_HORIZONTAL: 0x0A00,
    SET_VIEWPORT_VERTICAL:   0x0A04,
    SET_DEPTH_MASK:          0x0A70,
    SET_DEPTH_TEST_ENABLE:   0x0A74,
    SET_BEGIN_END:           0x1808,
    DRAW_ARRAYS:             0x1814,
    DRAW_INDEX_ARRAY:        0x1824,
    SET_COLOR_CLEAR_VALUE:   0x1D90,
});

// Matches rpcs3_wasm::rsx::RsxPrimitive
const PRIMITIVE_TO_TOPOLOGY = [
    'point-list',     // 0: Points
    'line-list',      // 1: Lines
    'line-strip',     // 2: LineLoop (closest WebGPU topology)
    'line-strip',     // 3: LineStrip
    'triangle-list',  // 4: Triangles
    'triangle-strip', // 5: TriangleStrip
    'triangle-list',  // 6: TriangleFan (closest WebGPU topology)
];

export function readRsxClearColor(mod) {
    const ptr = mod._malloc(16);
    try {
        mod._rpcs3_wasm_rsx_get_clear_color(ptr);
        const f = new Float32Array(mod.HEAPU8.buffer, ptr, 4);
        return { r: f[0], g: f[1], b: f[2], a: f[3] };
    } finally {
        mod._free(ptr);
    }
}

export function readRsxRecordedDraws(mod) {
    const count = mod._rpcs3_wasm_rsx_get_recorded_draw_count() >>> 0;
    if (count === 0) return [];
    const ptr = mod._malloc(10 * 4);
    const out = [];
    try {
        for (let i = 0; i < count; i++) {
            const rc = mod._rpcs3_wasm_rsx_get_recorded_draw(i, ptr);
            if (rc !== 0) continue;
            const u = new Uint32Array(mod.HEAPU8.buffer, ptr, 10);
            const prim = u[0];
            const flags = u[8];
            out.push({
                primitive: prim,
                topology: PRIMITIVE_TO_TOPOLOGY[prim] || 'triangle-list',
                first: u[1] >>> 0,
                count: u[2] >>> 0,
                indexed: u[3] !== 0,
                viewport: (u[6] > 0 && u[7] > 0)
                    ? { x: u[4] >>> 0, y: u[5] >>> 0, width: u[6] >>> 0, height: u[7] >>> 0 }
                    : null,
                depthTest: (flags & 1) !== 0,
                depthWrite: (flags & 2) !== 0,
                stencilTest: (flags & 4) !== 0,
                blendEnable: (flags & 8) !== 0,
                indexOffset: u[9] >>> 0,
            });
        }
    } finally {
        mod._free(ptr);
    }
    return out;
}

/**
 * Flush all NV4097 draw calls recorded inside WASM into WebGpuRenderer.
 * @param {object} mod - Emscripten rpcs3-wasm module
 * @param {import('./webgpu_renderer.js').WebGpuRenderer} renderer
 * @param {object} opts
 * @param {GPUTexture=} opts.target - Optional offscreen render target (defaults to canvas swapchain)
 * @param {GPUBuffer=} opts.vertexBuffer - Shared vertex buffer (48-byte stride: pos, col, uv)
 * @param {GPUBuffer=} opts.indexBuffer - Shared index buffer (uint16)
 * @param {GPUBindGroup=} opts.bindGroup - Optional texture/sampler bind group
 * @param {boolean=} opts.clearQueue - Clear recorded draws after flush (default: true)
 * @returns {{ ok: boolean, drawCount: number, clear: {r:number,g:number,b:number,a:number}, draws: object[] }}
 */
export function flushRsxFrameToWebGpu(mod, renderer, opts = {}) {
    const clear = readRsxClearColor(mod);
    const recorded = readRsxRecordedDraws(mod);
    const gpuDraws = recorded.map((d) => ({
        topology: d.topology,
        depthTest: d.depthTest,
        depthWrite: d.depthWrite,
        stencilTest: d.stencilTest,
        blendEnable: d.blendEnable,
        viewport: d.viewport,
        vertexBuffer: opts.vertexBuffer || null,
        indexBuffer: d.indexed ? (opts.indexBuffer || null) : null,
        indexFormat: 'uint16',
        firstIndex: d.indexed ? d.indexOffset : 0,
        indexCount: d.indexed ? d.count : 0,
        firstVertex: d.indexed ? 0 : d.first,
        vertexCount: d.indexed ? 0 : d.count,
        bindGroup: opts.bindGroup || null,
    }));

    const ok = opts.target
        ? renderer.renderDrawsToTarget(opts.target, gpuDraws, clear)
        : renderer.renderDraws(gpuDraws, clear);

    if (opts.clearQueue !== false) {
        mod._rpcs3_wasm_rsx_clear_recorded_draws();
    }
    return { ok, drawCount: recorded.length, clear, draws: recorded };
}
