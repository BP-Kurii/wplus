# whisper.cpp and ggml for the speech plugin, as shared libraries next to it. The compute
# backends (CPU variants, CUDA, Vulkan) are separate libraries that ggml loads at run time:
# a GPU backend is used only where it was built and its driver/runtime is installed.

set(BUILD_SHARED_LIBS ON)
set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(WHISPER_ALL_WARNINGS OFF CACHE BOOL "" FORCE)

# The CPU code for every x86-64 CPU (SSE4.2 ... AVX-512): ggml picks the best variant at run
# time, so the plugin also runs on other computers.
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
set(GGML_CCACHE OFF CACHE BOOL "" FORCE)

# GPU backends: built when their SDK is found (or switched on/off by hand).
if(WPLUS_SPEECH_CUDA STREQUAL "AUTO")
    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        set(GGML_CUDA ON CACHE BOOL "" FORCE)
    endif()
else()
    set(GGML_CUDA ${WPLUS_SPEECH_CUDA} CACHE BOOL "" FORCE)
endif()
if(WPLUS_SPEECH_VULKAN STREQUAL "AUTO")
    find_package(Vulkan QUIET COMPONENTS glslc)
    if(Vulkan_FOUND AND Vulkan_glslc_FOUND)
        set(GGML_VULKAN ON CACHE BOOL "" FORCE)
    endif()
else()
    set(GGML_VULKAN ${WPLUS_SPEECH_VULKAN} CACHE BOOL "" FORCE)
endif()

# Recognition must be fast also in a Debug build of the plugin (it has to match w+'s
# configuration): optimize whisper and ggml always.
if(MSVC)
    foreach(lang C CXX)
        string(REPLACE "/RTC1" "" CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG}")
        string(REPLACE "/Od" "" CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG}")
        set(CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG} /O2 /Ob2")
    endforeach()
else()
    foreach(lang C CXX)
        set(CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG} -O2")
    endforeach()
endif()

add_subdirectory(whisper.cpp)

message(STATUS "speech plugin: CUDA ${GGML_CUDA}, Vulkan ${GGML_VULKAN}")
