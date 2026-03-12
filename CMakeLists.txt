cmake_minimum_required(VERSION 3.14)
project(audio_backend_benchmark VERSION 1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)

# ── MLT benchmark ──────────────────────────────────────────
pkg_search_module(MLT IMPORTED_TARGET mlt++-7 mlt++)

if(MLT_FOUND)
    message(STATUS "MLT found — building benchmark_mlt")
    add_executable(benchmark_mlt src/benchmark_mlt.cpp)
    target_link_libraries(benchmark_mlt PRIVATE PkgConfig::MLT)
    target_compile_definitions(benchmark_mlt PRIVATE MLT_FOUND)
else()
    message(WARNING "MLT not found — skipping benchmark_mlt")
endif()

# ── SDL2 benchmark ─────────────────────────────────────────
pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)

if(SDL2_FOUND)
    message(STATUS "SDL2 found — building benchmark_sdl2")
    add_executable(benchmark_sdl2 src/benchmark_sdl2.cpp)
    target_link_libraries(benchmark_sdl2 PRIVATE PkgConfig::SDL2)
else()
    message(WARNING "SDL2 not found — skipping benchmark_sdl2")
endif()

# ── Runner: builds both and runs them together ──────────────
if(MLT_FOUND AND SDL2_FOUND)
    message(STATUS "Both backends found — you can run: make run_all")
    add_custom_target(run_all
        COMMAND ./benchmark_mlt
        COMMAND ./benchmark_sdl2
        DEPENDS benchmark_mlt benchmark_sdl2
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Running both benchmarks..."
    )
endif()
