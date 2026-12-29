cmake_minimum_required(VERSION 3.28)
project(BlueMeowEngineShowcase LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BLUEMEOW_ENABLE_FRAME_ALLOC_GUARD
       "Interpose global operator new/delete to assert on heap allocations inside frame guards" OFF)

# ---------------------------------------------------------------------------
# Core Memory & Heterogeneous Threading Library (zero external dependencies)
# ---------------------------------------------------------------------------
set(BLUEMEOW_CORE_SOURCES
    engine/core/src/MemoryBudgetArbiter.cpp
    engine/core/src/memory/FrameLinearAllocator.cpp
    engine/core/src/threading/TopologyScheduler.cpp
)
if (NOT BLUEMEOW_ENABLE_FRAME_ALLOC_GUARD)
    list(APPEND BLUEMEOW_CORE_SOURCES engine/core/src/memory/FrameAllocGuard.cpp)
endif()
add_library(bluemeow_showcase_core STATIC ${BLUEMEOW_CORE_SOURCES})
target_include_directories(bluemeow_showcase_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/engine/include
        ${CMAKE_CURRENT_SOURCE_DIR}/engine/core/include
)
if (MSVC)
    target_compile_options(bluemeow_showcase_core PRIVATE /W4 /WX /permissive- /utf-8 /std:c++latest)
    target_compile_definitions(bluemeow_showcase_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
elseif (ANDROID)
    target_compile_options(bluemeow_showcase_core PRIVATE -Wall -Wextra -Werror -std=c++23 -fPIC)
else()
    target_compile_options(bluemeow_showcase_core PRIVATE -Wall -Wextra -Werror -std=c++23)
endif()

if (BLUEMEOW_ENABLE_FRAME_ALLOC_GUARD)
    # The global operator new/delete replacements only interpose when their object
    # file is linked into the final binary; inside a static library they are never
    # pulled in unless a guard symbol is referenced, silently disabling the guard.
    add_library(bluemeow_frame_alloc_guard OBJECT engine/core/src/memory/FrameAllocGuard.cpp)
    target_include_directories(bluemeow_frame_alloc_guard
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/engine/core/include
    )
    target_compile_definitions(bluemeow_frame_alloc_guard PRIVATE ENABLE_FRAME_ALLOC_GUARD=1)
    if (MSVC)
        target_compile_options(bluemeow_frame_alloc_guard PRIVATE /W4 /WX /permissive- /utf-8)
    elseif (ANDROID)
        target_compile_options(bluemeow_frame_alloc_guard PRIVATE -Wall -Wextra -Werror -std=c++23 -fPIC)
    else()
        target_compile_options(bluemeow_frame_alloc_guard PRIVATE -Wall -Wextra -Werror -std=c++23)
    endif()
endif()

# ---------------------------------------------------------------------------
# Liquid Glass Optical & Interaction Physics Library
# ---------------------------------------------------------------------------
add_library(bluemeow_showcase_glass STATIC
    engine/glass/src/VisionOSGlassPhysics.cpp
)
target_include_directories(bluemeow_showcase_glass
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/engine/glass/include
)
if (MSVC)
    target_compile_options(bluemeow_showcase_glass PRIVATE /W4 /wd4324 /permissive- /utf-8 /std:c++latest)
    target_compile_definitions(bluemeow_showcase_glass PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
elseif (ANDROID)
    target_compile_options(bluemeow_showcase_glass PRIVATE -Wall -Wextra -Wno-unused-parameter -std=c++23 -fPIC)
else()
    target_compile_options(bluemeow_showcase_glass PRIVATE -Wall -Wextra -Wno-unused-parameter -std=c++23)
endif()

# ---------------------------------------------------------------------------
# 60 FPS Zero-Allocation Audio Lip-Sync Analyzer
# ---------------------------------------------------------------------------
add_library(bluemeow_showcase_audio STATIC
    engine/audio/src/AudioVisemeAnalyzer.cpp
)
target_include_directories(bluemeow_showcase_audio
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/engine/audio/include
)
if (MSVC)
    target_compile_options(bluemeow_showcase_audio PRIVATE /W4 /wd4201 /wd4244 /wd4245 /wd4267 /permissive- /utf-8 /std:c++latest)
    target_compile_definitions(bluemeow_showcase_audio PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
elseif (ANDROID)
    target_compile_options(bluemeow_showcase_audio PRIVATE -Wall -Wextra -std=c++23 -fPIC)
else()
    target_compile_options(bluemeow_showcase_audio PRIVATE -Wall -Wextra -std=c++23)
endif()

# ---------------------------------------------------------------------------
# Standalone Minimal Sandbox (pure geometry + synthetic audio + mock stream)
# ---------------------------------------------------------------------------
if (NOT ANDROID)
    add_executable(minimal_sandbox
        samples/minimal_sandbox/main.cpp
    )
    target_link_libraries(minimal_sandbox
        PRIVATE
            bluemeow_showcase_core
            bluemeow_showcase_glass
            bluemeow_showcase_audio
    )
    if (BLUEMEOW_ENABLE_FRAME_ALLOC_GUARD)
        target_link_libraries(minimal_sandbox PRIVATE bluemeow_frame_alloc_guard)
    endif()
    if (MSVC)
        target_compile_options(minimal_sandbox PRIVATE /W4 /permissive- /utf-8 /std:c++latest)
        target_compile_definitions(minimal_sandbox PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        target_compile_options(minimal_sandbox PRIVATE -Wall -Wextra -std=c++23)
    endif()
endif()
