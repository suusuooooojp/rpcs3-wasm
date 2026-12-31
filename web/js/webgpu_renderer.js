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
            if (this.device.lost) {
                this.device.lost.then((info) => {
                    this.capabilities.available = false;
                    this.capabilities.warnings.push(`WebGPU device lost: ${info?.message || info?.reason || 'unknown'}`);
                    this.destroy();
                });
            }

            if (this.canvas && this.canvas.getContext) {
                this.context = this.canvas.getContext('webgpu');
                this.format = navigator.gpu.getPreferredCanvasFormat
                    ? navigator.gpu.getPreferredCanvasFormat()
                    : 'bgra8unorm';
                if (this.context) {
                    this.context.configure({
                        device: this.device,
                        format: this.format,
                        alphaMode: 'opaque',
                        usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC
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

    initPipeline(vsWgsl, fsWgsl, state = {}) {
        if (!this.device) return { ok: false, error: 'WebGPU device not initialized' };
        const vs = this.compileWgslModule(vsWgsl);
        const fs = this.compileWgslModule(fsWgsl);
        if (!vs.ok || !fs.ok) {
            return { ok: false, error: vs.error || fs.error };
        }
        this.vsModule = vs.module;
        this.fsModule = fs.module;
        this.pipelineCache = this.pipelineCache || new Map();

        const hasTexSampler = Boolean(
            state.useTextureLayout ||
            (/@group\s*\(\s*0\s*\)\s*@binding\s*\(\s*0\s*\)\s*var\s+\w+\s*:\s*texture_2d/.test(fsWgsl) &&
             /@group\s*\(\s*0\s*\)\s*@binding\s*\(\s*1\s*\)\s*var\s+\w+\s*:\s*sampler/.test(fsWgsl))
        );
        if (hasTexSampler) {
            this.textureBindGroupLayout = this.device.createBindGroupLayout({
                entries: [
                    { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: { sampleType: 'float' } },
                    { binding: 1, visibility: GPUShaderStage.FRAGMENT, sampler: { type: 'filtering' } }
                ]
            });
            this.sharedPipelineLayout = this.device.createPipelineLayout({
                bindGroupLayouts: [this.textureBindGroupLayout]
            });
        } else {
            this.textureBindGroupLayout = null;
            this.sharedPipelineLayout = null;
        }

        const res = this.getOrCreatePipeline(state);
        if (res.ok) this.pipeline = res.pipeline;
        return res;
    }

    getOrCreatePipeline(state = {}) {
        if (!this.device || !this.vsModule || !this.fsModule) {
            return { ok: false, error: 'Shaders not initialized' };
        }
        const depthTest = Boolean(state.depthTest);
        const depthWrite = state.depthWrite !== false;
        const blendEnable = Boolean(state.blendEnable);
        const key = `${depthTest ? 1 : 0}_${depthWrite ? 1 : 0}_${blendEnable ? 1 : 0}_${state.stencilTest ? 1 : 0}_${state.topology || 'triangle-list'}_${state.cullMode || 'none'}_${state.frontFace || 'ccw'}_${state.depthCompare || 'less'}_${state.colorWriteMask ?? 'all'}`;
        this.pipelineCache = this.pipelineCache || new Map();
        if (this.pipelineCache.has(key)) {
            return { ok: true, pipeline: this.pipelineCache.get(key) };
        }
        try {
            const target = { format: this.format };
            if (blendEnable) {
                target.blend = {
                    color: { srcFactor: 'src-alpha', dstFactor: 'one-minus-src-alpha', operation: 'add' },
                    alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' }
                };
            }
            const desc = {
                layout: this.sharedPipelineLayout || 'auto',
                vertex: {
                    module: this.vsModule,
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
                    module: this.fsModule,
                    entryPoint: 'fs_main',
                    targets: [{
                        ...target,
                        writeMask: state.colorWriteMask ?? GPUColorWrite.ALL
                    }]
                },
                primitive: {
                    topology: state.topology || 'triangle-list',
                    cullMode: state.cullMode || 'none',
                    frontFace: state.frontFace || 'ccw',
                    ...((state.topology === 'triangle-strip' || state.topology === 'line-strip')
                        ? { stripIndexFormat: state.stripIndexFormat || 'uint16' }
                        : {})
                }
            };
            if (depthTest || state.stencilTest) {
                desc.depthStencil = {
                    format: 'depth24plus-stencil8',
                    depthWriteEnabled: depthTest ? depthWrite : false,
                    depthCompare: depthTest ? (state.depthCompare || 'less') : 'always'
                };
                if (state.stencilTest) {
                    const stencilFace = {
                        compare: state.stencilCompare || 'always',
                        failOp: state.stencilFailOp || 'keep',
                        depthFailOp: state.stencilDepthFailOp || 'keep',
                        passOp: state.stencilPassOp || 'replace'
                    };
                    desc.depthStencil.stencilFront = stencilFace;
                    desc.depthStencil.stencilBack = stencilFace;
                    desc.depthStencil.stencilReadMask = state.stencilReadMask ?? 0xFF;
                    desc.depthStencil.stencilWriteMask = state.stencilWriteMask ?? 0xFF;
                }
            }
            const pipeline = this.device.createRenderPipeline(desc);
            this.pipelineCache.set(key, pipeline);
            return { ok: true, pipeline };
        } catch (err) {
            return { ok: false, error: String(err) };
        }
    }

    createSampler(opts = {}) {
        if (!this.device) return null;
        return this.device.createSampler({
            magFilter: opts.magFilter || 'linear',
            minFilter: opts.minFilter || 'linear',
            addressModeU: opts.addressModeU || 'repeat',
            addressModeV: opts.addressModeV || 'repeat'
        });
    }

    createTextureBindGroup(texture, sampler, groupIndex = 0) {
        if (!this.device || !texture || !sampler) return null;
        const layout = (groupIndex === 0 && this.textureBindGroupLayout)
            ? this.textureBindGroupLayout
            : (this.pipeline ? this.pipeline.getBindGroupLayout(groupIndex) : null);
        if (!layout) return null;
        return this.device.createBindGroup({
            layout,
            entries: [
                { binding: 0, resource: texture.createView() },
                { binding: 1, resource: sampler }
            ]
        });
    }

    createUniformBuffer(dataOrByteSize) {
        if (!this.device) return null;
        const isNumber = typeof dataOrByteSize === 'number';
        const rawLen = isNumber ? dataOrByteSize : dataOrByteSize.byteLength;
        const size = Math.max(256, (rawLen + 255) & ~255); // WebGPU 256-byte uniform alignment
        const buf = this.device.createBuffer({
            size,
            usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST
        });
        if (!isNumber && rawLen > 0) {
            const bytes = dataOrByteSize instanceof Uint8Array
                ? dataOrByteSize
                : new Uint8Array(dataOrByteSize.buffer, dataOrByteSize.byteOffset, dataOrByteSize.byteLength);
            this.device.queue.writeBuffer(buf, 0, bytes);
        }
        this.trackedBuffers = (this.trackedBuffers || []);
        this.trackedBuffers.push({ buf, size });
        this.estimatedGpuBytes = (this.estimatedGpuBytes || 0) + size;
        return buf;
    }

    updateUniformBuffer(buf, data, offset = 0) {
        if (!this.device || !buf || !data) return false;
        const bytes = data instanceof Uint8Array
            ? data
            : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        this.device.queue.writeBuffer(buf, offset, bytes);
        return true;
    }

    createVertexBuffer(data) {
        if (!this.device) return null;
        const bytes = data instanceof Uint8Array ? data : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        const size = (bytes.byteLength + 3) & ~3;
        const buf = this.device.createBuffer({
            size,
            usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST
        });
        this.device.queue.writeBuffer(buf, 0, bytes);
        this.trackedBuffers = (this.trackedBuffers || []);
        this.trackedBuffers.push({ buf, size });
        this.estimatedGpuBytes = (this.estimatedGpuBytes || 0) + size;
        return buf;
    }

    createIndexBuffer(data) {
        if (!this.device) return null;
        const bytes = data instanceof Uint8Array ? data : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        const size = (bytes.byteLength + 3) & ~3;
        const buf = this.device.createBuffer({
            size,
            usage: GPUBufferUsage.INDEX | GPUBufferUsage.COPY_DST
        });
        this.device.queue.writeBuffer(buf, 0, bytes);
        this.trackedBuffers = (this.trackedBuffers || []);
        this.trackedBuffers.push({ buf, size });
        this.estimatedGpuBytes = (this.estimatedGpuBytes || 0) + size;
        return buf;
    }

    createRgbaTexture(width, height, rgbaBytes) {
        if (!this.device) return null;
        const tex = this.device.createTexture({
            size: { width, height, depthOrArrayLayers: 1 },
            format: 'rgba8unorm',
            usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST
        });
        if (rgbaBytes) {
            this.device.queue.writeTexture(
                { texture: tex },
                rgbaBytes,
                { bytesPerRow: width * 4 },
                { width, height, depthOrArrayLayers: 1 }
            );
        }
        const size = width * height * 4;
        this.trackedTextures = (this.trackedTextures || []);
        this.trackedTextures.push({ tex, size });
        this.estimatedGpuBytes = (this.estimatedGpuBytes || 0) + size;
        return tex;
    }

    ensureDepthTexture(width, height) {
        if (!this.device) return null;
        if (this.depthTexture && this.depthWidth === width && this.depthHeight === height) {
            return this.depthTexture;
        }
        if (this.depthTexture) {
            this.depthTexture.destroy();
            this.estimatedGpuBytes = Math.max(0, (this.estimatedGpuBytes || 0) - this.depthWidth * this.depthHeight * 4);
        }
        this.depthTexture = this.device.createTexture({
            size: { width, height, depthOrArrayLayers: 1 },
            format: 'depth24plus-stencil8',
            usage: GPUTextureUsage.RENDER_ATTACHMENT
        });
        this.depthWidth = width;
        this.depthHeight = height;
        this.estimatedGpuBytes = (this.estimatedGpuBytes || 0) + width * height * 4;
        return this.depthTexture;
    }

    getEstimatedGpuBytes() {
        return this.estimatedGpuBytes || 0;
    }

    renderFrame(vertexBuffer = null, vertexCount = 0, clear = { r: 0.06, g: 0.09, b: 0.14, a: 1.0 }) {
        return this.renderDraws(
            vertexBuffer && vertexCount > 0 ? [{ vertexBuffer, vertexCount }] : [],
            clear
        );
    }

    renderDraws(draws = [], clear = { r: 0.06, g: 0.09, b: 0.14, a: 1.0 }) {
        if (!this.device || !this.context) return false;
        const tex = this.context.getCurrentTexture();
        return this.renderDrawsToTarget(tex, draws, clear);
    }

    renderDrawsToTarget(tex, draws = [], clear = { r: 0.06, g: 0.09, b: 0.14, a: 1.0 }) {
        if (!this.device || !tex) return false;
        const encoder = this.device.createCommandEncoder();
        const view = tex.createView();
        const needsDepth = draws.some((d) => d.depthTest || d.stencilTest);
        const passDesc = {
            colorAttachments: [{
                view,
                clearValue: clear,
                loadOp: 'clear',
                storeOp: 'store'
            }]
        };
        if (needsDepth) {
            const depthTex = this.ensureDepthTexture(tex.width || 1280, tex.height || 720);
            if (depthTex) {
                passDesc.depthStencilAttachment = {
                    view: depthTex.createView(),
                    depthClearValue: 1.0,
                    depthLoadOp: 'clear',
                    depthStoreOp: 'store',
                    stencilClearValue: 0,
                    stencilLoadOp: 'clear',
                    stencilStoreOp: 'store'
                };
            }
        }
        const pass = encoder.beginRenderPass(passDesc);
        let activePipeline = null;
        for (const d of draws) {
            const pr = this.getOrCreatePipeline({
                depthTest: Boolean(d.depthTest && passDesc.depthStencilAttachment),
                depthWrite: d.depthWrite,
                blendEnable: d.blendEnable,
                stencilTest: Boolean(d.stencilTest && passDesc.depthStencilAttachment),
                topology: d.topology,
                cullMode: d.cullMode,
                frontFace: d.frontFace,
                depthCompare: d.depthCompare,
                colorWriteMask: d.colorWriteMask
            });
            const pipe = pr.ok ? pr.pipeline : this.pipeline;
            if (!pipe) continue;
            if (pipe !== activePipeline) {
                pass.setPipeline(pipe);
                activePipeline = pipe;
            }
            if (d.bindGroup) {
                pass.setBindGroup(0, d.bindGroup);
            }
            if (d.viewport) {
                pass.setViewport(d.viewport.x, d.viewport.y, d.viewport.width, d.viewport.height, 0, 1);
            }
            if (d.scissor) {
                pass.setScissorRect(d.scissor.x, d.scissor.y, d.scissor.width, d.scissor.height);
            }
            if (d.vertexBuffer) pass.setVertexBuffer(0, d.vertexBuffer);
            if (d.indexBuffer && d.indexCount > 0) {
                pass.setIndexBuffer(d.indexBuffer, d.indexFormat || 'uint16');
                pass.drawIndexed(d.indexCount, d.instanceCount || 1, d.firstIndex || 0, 0, 0);
            } else if (d.vertexCount > 0) {
                pass.draw(d.vertexCount, d.instanceCount || 1, d.firstVertex || 0, 0);
            }
        }
        pass.end();
        this.device.queue.submit([encoder.finish()]);
        return true;
    }

    destroy() {
        for (const item of (this.trackedBuffers || [])) item.buf.destroy();
        for (const item of (this.trackedTextures || [])) item.tex.destroy();
        if (this.depthTexture) this.depthTexture.destroy();
        this.trackedBuffers = [];
        this.trackedTextures = [];
        this.depthTexture = null;
        if (this.pipelineCache) this.pipelineCache.clear();
        this.pipeline = null;
        this.estimatedGpuBytes = 0;
    }
}
