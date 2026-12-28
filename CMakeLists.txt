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
    wasm/lv2/lv2_bridge.cpp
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
        "-sEXPORTED_RUNTIME_METHODS=['UTF8ToString','ccall','cwrap']"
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
