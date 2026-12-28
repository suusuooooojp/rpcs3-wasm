// WebGPU host renderer for the RSX WebGPU backend.
// Explicitly reports missing WebGPU APIs/features instead of silently ignoring them.
export class WebGpuRenderer {
    constructor(canvas) {
        this.canvas = canvas;
        this.adapter = null;
        this.device = null;
        this.context = null;
        this.format = 'bgra8unorm';
        this.capabilities = {
            available: false,
            bcTextures: false,
            timestampQuery: false,
            float32Filterable: false,
            warnings: []
        };
    }

    async init() {
        if (typeof navigator === 'undefined' || !navigator.gpu) {
            this.capabilities.available = false;
            this.capabilities.warnings.push('navigator.gpu unavailable in this browser/context.');
            return this.capabilities;
        }

        try {
            this.adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
            if (!this.adapter) {
                this.capabilities.warnings.push('No suitable WebGPU adapter found.');
                return this.capabilities;
            }

            this.capabilities.bcTextures = this.adapter.features.has('texture-compression-bc');
            this.capabilities.timestampQuery = this.adapter.features.has('timestamp-query');
            this.capabilities.float32Filterable = this.adapter.features.has('float32-filterable');

            const requiredFeatures = [];
            if (this.capabilities.bcTextures) requiredFeatures.push('texture-compression-bc');
            if (this.capabilities.timestampQuery) requiredFeatures.push('timestamp-query');

            if (!this.capabilities.bcTextures) {
                this.capabilities.warnings.push('BC/DXT compression unavailable; CPU RGBA8 decode fallback enabled.');
            }
            if (!this.capabilities.timestampQuery) {
                this.capabilities.warnings.push('timestamp-query unavailable; RSX timestamp reports emulated.');
            }

            this.device = await this.adapter.requestDevice({ requiredFeatures });
            this.capabilities.available = true;

            if (this.canvas && this.canvas.getContext) {
                this.context = this.canvas.getContext('webgpu');
                this.format = navigator.gpu.getPreferredCanvasFormat
                    ? navigator.gpu.getPreferredCanvasFormat()
                    : 'bgra8unorm';
                if (this.context) {
                    this.context.configure({
                        device: this.device,
                        format: this.format,
                        alphaMode: 'opaque'
                    });
                }
            }
        } catch (err) {
            this.capabilities.available = false;
            this.capabilities.warnings.push(`WebGPU init failed: ${err}`);
        }
        return this.capabilities;
    }

    renderClear(r = 0.08, g = 0.12, b = 0.16, a = 1.0) {
        if (!this.device || !this.context) return false;
        const encoder = this.device.createCommandEncoder();
        const view = this.context.getCurrentTexture().createView();
        const pass = encoder.beginRenderPass({
            colorAttachments: [{
                view,
                clearValue: { r, g, b, a },
                loadOp: 'clear',
                storeOp: 'store'
            }]
        });
        pass.end();
        this.device.queue.submit([encoder.finish()]);
        return true;
    }

    compileWgslModule(wgslSource) {
        if (!this.device) {
            return { ok: false, error: 'WebGPU device not initialized' };
        }
        try {
            const mod = this.device.createShaderModule({ code: wgslSource });
            return { ok: true, module: mod };
        } catch (err) {
            return { ok: false, error: String(err) };
        }
    }

    initPipeline(vsWgsl, fsWgsl) {
        if (!this.device) return { ok: false, error: 'WebGPU device not initialized' };
        const vs = this.compileWgslModule(vsWgsl);
        const fs = this.compileWgslModule(fsWgsl);
        if (!vs.ok || !fs.ok) {
            return { ok: false, error: vs.error || fs.error };
        }
        try {
            this.pipeline = this.device.createRenderPipeline({
                layout: 'auto',
                vertex: {
                    module: vs.module,
                    entryPoint: 'vs_main',
                    buffers: [{
                        arrayStride: 48, // 3 * vec4<f32>
                        attributes: [
                            { shaderLocation: 0, offset: 0, format: 'float32x4' },
                            { shaderLocation: 1, offset: 16, format: 'float32x4' },
                            { shaderLocation: 2, offset: 32, format: 'float32x4' }
                        ]
                    }]
                },
                fragment: {
                    module: fs.module,
                    entryPoint: 'fs_main',
                    targets: [{ format: this.format }]
                },
                primitive: { topology: 'triangle-list' }
            });
            return { ok: true };
        } catch (err) {
            return { ok: false, error: String(err) };
        }
    }

    renderFrame(vertexBuffer = null, vertexCount = 0, clear = { r: 0.06, g: 0.09, b: 0.14, a: 1.0 }) {
        if (!this.device || !this.context) return false;
        const encoder = this.device.createCommandEncoder();
        const view = this.context.getCurrentTexture().createView();
        const pass = encoder.beginRenderPass({
            colorAttachments: [{
                view,
                clearValue: clear,
                loadOp: 'clear',
                storeOp: 'store'
            }]
        });
        if (this.pipeline && vertexBuffer && vertexCount > 0) {
            pass.setPipeline(this.pipeline);
            pass.setVertexBuffer(0, vertexBuffer);
            pass.draw(vertexCount);
        }
        pass.end();
        this.device.queue.submit([encoder.finish()]);
        return true;
    }
}
