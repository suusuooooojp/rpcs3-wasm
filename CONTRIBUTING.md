# Contributing to rpcs3-wasm

Thank you for contributing to `rpcs3-wasm`!

## Ground Rules
1. **License compliance**: All contributions are licensed under GPL-2.0 to match upstream RPCS3.
2. **Upstream preservation**: Do not modify files inside `rpcs3/` unnecessarily. Place browser/WASM adapters under `wasm/` and browser runtime/UI code under `web/`.
3. **No fake implementations**: Never claim an unimplemented PS3 feature works. Return explicit errors or log diagnostics for unsupported opcodes, syscalls, or WebGPU capabilities.
4. **Memory budget**: Any new cache, pool, or GPU buffer MUST register its byte usage with `wasm::MemoryBudget` and honor the **2,300,000,000 byte** limit (80% warning, 90% eviction).
5. **UI fidelity**: Keep `web/` visually and structurally faithful to RPCS3's desktop Qt UI.
6. **Legal notice**: Do not add code that bypasses DRM/copyright protection. Users must supply their own legally owned firmware and software.

## Development Workflow
```bash
# Build WASM (requires Emscripten SDK)
./scripts/build_wasm.sh

# Run C++ unit tests (in WASM via Node.js) and JS tests
./scripts/run_tests.sh

# Serve locally with COOP/COEP headers for SharedArrayBuffer / Pthreads
./scripts/serve.sh
```

## Pull Requests
- Keep commits focused and well-tested.
- Ensure CI workflows pass (Emscripten build, WASM C++ tests, JS tests).
- Update `docs/COMPATIBILITY.md` whenever instruction/syscall/RSX coverage changes.
