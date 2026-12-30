cmake_minimum_required(VERSION 3.20)
project(rpcs3_wasm VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(RPCS3_WASM_SIMD "Enable WebAssembly SIMD128" ON)
option(RPCS3_WASM_PTHREADS "Enable WebAssembly Pthreads (requires COOP/COEP)" OFF)
option(RPCS3_WASM_BUILD_TESTS "Build C++ unit tests" ON)

set(RPCS3_WASM_CORE_SOURCES
    wasm/platform/memory_budget.cpp
    wasm/platform/platform_runtime.cpp
    wasm/cpu/ppu_interpreter.cpp
    wasm/cpu/ppu_jit_ir.cpp
    wasm/cpu/spu_interpreter.cpp
    wasm/graphics/rsx_webgpu/rsx_webgpu.cpp
    wasm/graphics/rsx_webgpu/rsx_command_processor.cpp
    wasm/graphics/rsx_webgpu/rsx_shader_translator.cpp
    wasm/graphics/rsx_webgpu/rsx_pipeline_cache.cpp
    wasm/graphics/rsx_webgpu/rsx_texture_manager.cpp
    wasm/graphics/rsx_webgpu/rsx_buffer_manager.cpp
    wasm/graphics/rsx_webgpu/rsx_framebuffer.cpp
    wasm/graphics/rsx_webgpu/rsx_sync.cpp
    wasm/graphics/rsx_webgpu/rsx_render_target.cpp
    wasm/graphics/rsx_webgpu/rsx_query.cpp
    wasm/audio/audio_bridge.cpp
    wasm/input/input_bridge.cpp
    wasm/loader/elf_loader.cpp
    wasm/loader/iso9660_loader.cpp
    wasm/loader/prx_loader.cpp
    wasm/lv2/lv2_bridge.cpp
    wasm/lv2/lv2_scheduler.cpp
)

add_library(rpcs3_wasm_core STATIC ${RPCS3_WASM_CORE_SOURCES})
target_include_directories(rpcs3_wasm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/wasm)

if(EMSCRIPTEN)
    target_compile_options(rpcs3_wasm_core PUBLIC -O3 -Wall -Wextra)
    if(RPCS3_WASM_SIMD)
        target_compile_options(rpcs3_wasm_core PUBLIC -msimd128)
    endif()
    if(RPCS3_WASM_PTHREADS)
        target_compile_options(rpcs3_wasm_core PUBLIC -pthread)
    endif()
endif()

# Browser WASM module
add_executable(rpcs3_wasm wasm/wasm_exports.cpp)
target_link_libraries(rpcs3_wasm PRIVATE rpcs3_wasm_core)

if(EMSCRIPTEN)
    set(WASM_LINK_FLAGS
        "-sWASM=1"
        "-sMODULARIZE=1"
        "-sEXPORT_NAME=createRpcs3Wasm"
        "-sINITIAL_MEMORY=67108864"
        "-sMAXIMUM_MEMORY=2147483648"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sENVIRONMENT=web,worker,node"
        "-sEXPORTED_RUNTIME_METHODS=['UTF8ToString','ccall','cwrap','HEAPU8','HEAPU32','HEAPF32']"
        "-sEXPORTED_FUNCTIONS=['_malloc','_free','_rpcs3_wasm_init','_rpcs3_wasm_init_ps3_256mb','_rpcs3_wasm_get_main_ram_size','_rpcs3_wasm_get_rsx_vram_size','_rpcs3_wasm_rsx_vram_write_be32','_rpcs3_wasm_rsx_vram_read_be32','_rpcs3_wasm_reset','_rpcs3_wasm_get_memory_limit_bytes','_rpcs3_wasm_get_total_tracked_bytes','_rpcs3_wasm_get_memory_status','_rpcs3_wasm_report_js_bytes','_rpcs3_wasm_get_wasm_heap_bytes','_rpcs3_wasm_get_runtime_flags','_rpcs3_wasm_get_hw_concurrency','_rpcs3_wasm_step_ppu','_rpcs3_wasm_step_spu','_rpcs3_wasm_ppu_get_gpr','_rpcs3_wasm_ppu_get_cia','_rpcs3_wasm_ppu_get_trap_reason','_rpcs3_wasm_ppu_get_trap_info','_rpcs3_wasm_ppu_get_jit_insns','_rpcs3_wasm_ppu_get_jit_blocks','_rpcs3_wasm_ppu_write_be32','_rpcs3_wasm_ppu_read_be32','_rpcs3_wasm_update_pad','_rpcs3_wasm_get_default_vertex_wgsl','_rpcs3_wasm_get_default_fragment_wgsl','_rpcs3_wasm_rsx_end_frame','_rpcs3_wasm_load_elf','_rpcs3_wasm_load_iso','_rpcs3_wasm_load_prx','_rpcs3_wasm_unload_prx','_rpcs3_wasm_prx_get_loaded_count','_rpcs3_wasm_hle_get_registered_count','_rpcs3_wasm_hle_get_unresolved_count','_rpcs3_wasm_hle_register_stub','_rpcs3_wasm_scheduler_context_switches','_rpcs3_wasm_get_last_error','_rpcs3_wasm_get_tty','_rpcs3_wasm_clear_tty','_rpcs3_wasm_set_audio_sample_rate','_rpcs3_wasm_pull_audio','_rpcs3_wasm_push_test_tone','_rpcs3_wasm_get_audio_available','_rpcs3_wasm_get_audio_underruns','_rpcs3_wasm_get_audio_overruns','_rpcs3_wasm_mount_vfs_file','_rpcs3_wasm_rsx_submit_cmd','_rpcs3_wasm_rsx_get_draws_issued','_rpcs3_wasm_rsx_get_unhandled_count','_rpcs3_wasm_rsx_get_recorded_draw_count','_rpcs3_wasm_rsx_get_recorded_draw','_rpcs3_wasm_rsx_clear_recorded_draws','_rpcs3_wasm_rsx_get_clear_color','_rpcs3_wasm_ppu_get_executed','_rpcs3_wasm_spu_get_executed','_rpcs3_wasm_get_upstream_commit','_rpcs3_wasm_get_version']"
        "-sEXIT_RUNTIME=0"
    )
    if(RPCS3_WASM_SIMD)
        list(APPEND WASM_LINK_FLAGS "-msimd128")
    endif()
    if(RPCS3_WASM_PTHREADS)
        list(APPEND WASM_LINK_FLAGS "-pthread" "-sPTHREAD_POOL_SIZE=4")
    endif()
    string(JOIN " " WASM_LINK_FLAGS_STR ${WASM_LINK_FLAGS})
    set_target_properties(rpcs3_wasm PROPERTIES
        OUTPUT_NAME "rpcs3_wasm"
        SUFFIX ".js"
        LINK_FLAGS "${WASM_LINK_FLAGS_STR}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/web/wasm"
    )
endif()

if(RPCS3_WASM_BUILD_TESTS)
    add_executable(rpcs3_wasm_tests tests/cpp/test_suite.cpp)
    target_link_libraries(rpcs3_wasm_tests PRIVATE rpcs3_wasm_core)
    if(EMSCRIPTEN)
        set(TEST_LINK_FLAGS
            "-sWASM=1"
            "-sINITIAL_MEMORY=67108864"
            "-sMAXIMUM_MEMORY=2147483648"
            "-sALLOW_MEMORY_GROWTH=1"
            "-sENVIRONMENT=node"
        )
        if(RPCS3_WASM_SIMD)
            list(APPEND TEST_LINK_FLAGS "-msimd128")
        endif()
        if(RPCS3_WASM_PTHREADS)
            list(APPEND TEST_LINK_FLAGS "-pthread" "-sPTHREAD_POOL_SIZE=2")
        endif()
        string(JOIN " " TEST_LINK_FLAGS_STR ${TEST_LINK_FLAGS})
        set_target_properties(rpcs3_wasm_tests PROPERTIES
            SUFFIX ".js"
            LINK_FLAGS "${TEST_LINK_FLAGS_STR}"
        )
    endif()
endif()
