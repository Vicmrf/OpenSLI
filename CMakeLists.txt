cmake_minimum_required(VERSION 3.20)
project(OpenSLI VERSION 0.3.0 LANGUAGES CXX)

find_package(Vulkan QUIET)
set(OPENSLI_VULKAN_LIB "")
if(NOT Vulkan_FOUND AND WIN32)
    set(OPENSLI_VULKAN_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/Vulkan-Headers/include")
    set(OPENSLI_VULKAN_LIB "${CMAKE_CURRENT_BINARY_DIR}/vulkan-1.lib")
    add_custom_command(
        OUTPUT "${OPENSLI_VULKAN_LIB}"
        COMMAND lib /nologo /machine:x64
                "/def:${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/vulkan-1.def"
                "/out:${OPENSLI_VULKAN_LIB}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/vulkan-1.def"
        VERBATIM)
    add_custom_target(opensli_vulkan_import DEPENDS "${OPENSLI_VULKAN_LIB}")
    add_library(OpenSLIVulkan INTERFACE)
    target_include_directories(OpenSLIVulkan INTERFACE "${OPENSLI_VULKAN_INCLUDE}")
    target_link_libraries(OpenSLIVulkan INTERFACE "${OPENSLI_VULKAN_LIB}")
    add_dependencies(OpenSLIVulkan opensli_vulkan_import)
    add_library(Vulkan::Vulkan ALIAS OpenSLIVulkan)
elseif(NOT Vulkan_FOUND)
    message(FATAL_ERROR "Vulkan was not found. Install libvulkan-dev or the Vulkan SDK.")
endif()

find_program(GLSLANG NAMES glslangValidator glslang
    HINTS "$ENV{VULKAN_SDK}/Bin" "${CMAKE_CURRENT_SOURCE_DIR}/.tools/glslang/bin")
if(NOT GLSLANG)
    message(FATAL_ERROR "glslangValidator or glslang was not found")
endif()

function(opensli_cxx target)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    elseif(MINGW)
        target_link_options(${target} PRIVATE -static)
    endif()
endfunction()

add_executable(OpenSLI src/main.cpp src/bench.hpp src/gpu.hpp src/report.hpp)
opensli_cxx(OpenSLI)
target_link_libraries(OpenSLI PRIVATE Vulkan::Vulkan)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(OpenSLI opensli_vulkan_import)
endif()
set(OUT "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
set_target_properties(OpenSLI PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")
add_custom_target(scene ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT}"
    COMMAND "${GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/src/orbit.comp" -o "${OUT}/orbit.spv"
    COMMAND "${GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/src/post.comp" -o "${OUT}/post.spv"
    VERBATIM)
add_dependencies(OpenSLI scene)
enable_testing()
add_test(NAME split_frame COMMAND OpenSLI --self-test WORKING_DIRECTORY "$<TARGET_FILE_DIR:OpenSLI>")
set_tests_properties(split_frame PROPERTIES LABELS gpu)

add_executable(LogicTests src/tests.cpp)
opensli_cxx(LogicTests)
target_link_libraries(LogicTests PRIVATE Vulkan::Vulkan)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(LogicTests opensli_vulkan_import)
endif()
if(MSVC)
    target_link_options(LogicTests PRIVATE "/DELAYLOAD:vulkan-1.dll")
    target_link_libraries(LogicTests PRIVATE delayimp)
endif()
add_test(NAME logic COMMAND LogicTests)
set_tests_properties(logic PROPERTIES LABELS cpu)

add_library(opensli_sdk STATIC src/sdk/opensli.cpp src/sdk/backend.cpp)
opensli_cxx(opensli_sdk)
target_include_directories(opensli_sdk PUBLIC include)
set(RUNTIME_SOURCES src/tests/runtime_tests.cpp)
if(WIN32)
    list(APPEND RUNTIME_SOURCES src/manage/http.cpp src/service/process.cpp)
endif()
add_executable(RuntimeTests ${RUNTIME_SOURCES})
opensli_cxx(RuntimeTests)
target_link_libraries(RuntimeTests PRIVATE opensli_sdk)
if(WIN32)
    target_link_libraries(RuntimeTests PRIVATE ws2_32 bcrypt)
endif()
add_test(NAME runtime COMMAND RuntimeTests)
set_tests_properties(runtime PROPERTIES LABELS cpu)

if(WIN32)
add_executable(opensli-runtime src/runtime_main.cpp src/manage/http.cpp)
add_dependencies(opensli-runtime scene)
opensli_cxx(opensli-runtime)
target_include_directories(opensli-runtime PRIVATE include src)
if(WIN32)
    target_link_libraries(opensli-runtime PRIVATE ws2_32)
endif()
target_sources(opensli-runtime PRIVATE src/vk/paths.cpp src/vk/present.cpp src/vk/matched.cpp src/dx12/probe.cpp src/service/process.cpp src/transport/stock_nvidia.cpp)
target_link_libraries(opensli-runtime PRIVATE Vulkan::Vulkan d3d12 dxgi user32 cfgmgr32)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(opensli-runtime opensli_vulkan_import)
endif()
set_target_properties(opensli-runtime PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")
add_test(NAME runtime_version COMMAND ${CMAKE_COMMAND} -Dexe=$<TARGET_FILE:opensli-runtime> -Dargs=--version -Dexpect=0 -P ${CMAKE_SOURCE_DIR}/cmake/expect_exit.cmake)
add_test(NAME runtime_help COMMAND ${CMAKE_COMMAND} -Dexe=$<TARGET_FILE:opensli-runtime> -Dargs=--help -Dexpect=0 -P ${CMAKE_SOURCE_DIR}/cmake/expect_exit.cmake)
add_test(NAME runtime_unknown COMMAND ${CMAKE_COMMAND} -Dexe=$<TARGET_FILE:opensli-runtime> -Dargs=--not-a-flag -Dexpect=1 -P ${CMAKE_SOURCE_DIR}/cmake/expect_exit.cmake)
add_test(NAME runtime_link COMMAND ${CMAKE_COMMAND} -Dexe=$<TARGET_FILE:opensli-runtime> -Dargs=--link -Dexpect=0 -Dcwd=$<TARGET_FILE_DIR:opensli-runtime> -P ${CMAKE_SOURCE_DIR}/cmake/expect_exit.cmake)
set_tests_properties(runtime_version runtime_help runtime_unknown runtime_link PROPERTIES LABELS gpu)

add_executable(GpuTests
    src/tests/gpu_tests.cpp
    src/vk/paths.cpp
    src/vk/present.cpp
    src/vk/matched.cpp
    src/dx12/probe.cpp
    src/transport/stock_nvidia.cpp)
opensli_cxx(GpuTests)
target_link_libraries(GpuTests PRIVATE Vulkan::Vulkan d3d12 dxgi user32 cfgmgr32)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(GpuTests opensli_vulkan_import)
endif()
add_dependencies(GpuTests scene)
set_target_properties(GpuTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")
add_test(NAME gpu_checks COMMAND GpuTests WORKING_DIRECTORY "$<TARGET_FILE_DIR:GpuTests>")
set_tests_properties(gpu_checks PROPERTIES LABELS gpu)

add_executable(opensli-worker src/worker_main.cpp)
opensli_cxx(opensli-worker)
target_link_libraries(opensli-worker PRIVATE Vulkan::Vulkan ws2_32 bcrypt)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(opensli-worker opensli_vulkan_import)
endif()
add_dependencies(opensli-worker scene)
set_target_properties(opensli-worker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")

add_executable(WorkerSpawn src/tests/worker_spawn.cpp)
opensli_cxx(WorkerSpawn)
target_include_directories(WorkerSpawn PRIVATE include)
target_link_libraries(WorkerSpawn PRIVATE ws2_32 bcrypt)
add_dependencies(WorkerSpawn opensli-worker)
set_target_properties(WorkerSpawn PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")
add_test(NAME worker_once COMMAND WorkerSpawn WORKING_DIRECTORY "$<TARGET_FILE_DIR:WorkerSpawn>")
set_tests_properties(worker_once PROPERTIES LABELS gpu)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME presentation_policy_py
        COMMAND ${Python3_EXECUTABLE} -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/experimental" -v)
    set_tests_properties(presentation_policy_py PROPERTIES LABELS cpu)
endif()

foreach(mode IN ITEMS adaptive fixed-pixels strips gvulkan link-columns)
    add_test(NAME audit_${mode} COMMAND OpenSLI --self-test --${mode} --audit
             WORKING_DIRECTORY "$<TARGET_FILE_DIR:OpenSLI>")
endforeach()
set_tests_properties(split_frame audit_adaptive audit_fixed-pixels audit_strips audit_gvulkan audit_link-columns PROPERTIES RUN_SERIAL TRUE)
add_library(observe SHARED layer/observe.cpp)
if(WIN32)
    target_sources(observe PRIVATE layer/observe.def)
endif()
target_compile_features(observe PRIVATE cxx_std_17)
target_include_directories(observe PRIVATE $<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(observe PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${OUT}/layers" RUNTIME_OUTPUT_DIRECTORY "${OUT}/layers")
if(MINGW)
    target_link_options(observe PRIVATE -static)
endif()
# A relative library_path makes the Windows loader call LoadLibraryEx on a relative
# name, which returns ERROR_INVALID_PARAMETER (87). The build writes an absolute
# forward-slash path into this generated manifest only.
file(GENERATE OUTPUT "${OUT}/layers/observe.json" CONTENT [=[
{
  "file_format_version": "1.2.0",
  "layer": {
    "name": "VK_LAYER_OPENSLI_observe",
    "type": "GLOBAL",
    "library_path": "$<PATH:CMAKE_PATH,$<TARGET_FILE:observe>>",
    "api_version": "1.3.0",
    "implementation_version": "1",
    "description": "OpenSLI opt-in command counters"
  }
}
]=])
add_test(NAME observer COMMAND OpenSLI --self-test --transport staged WORKING_DIRECTORY "$<TARGET_FILE_DIR:OpenSLI>")
set_tests_properties(observer PROPERTIES RUN_SERIAL TRUE ENVIRONMENT
   "VK_LAYER_PATH=${OUT}/layers;VK_INSTANCE_LAYERS=VK_LAYER_OPENSLI_observe"
   PASS_REGULAR_EXPRESSION "OpenSLI observe dispatch=[1-9][0-9]*")

if(WIN32)
    target_link_libraries(OpenSLI PRIVATE d3d12 dxgi user32)
endif()
foreach(mode IN ITEMS solo afr sfr post auto)
    add_test(NAME play_${mode} COMMAND OpenSLI --self-test --play ${mode} --frames 5 --audit
        --blend --temporal --contrast --denoise --sharpen --scale 2
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:OpenSLI>")
    set_tests_properties(play_${mode} PROPERTIES RUN_SERIAL TRUE)
endforeach()

set_tests_properties(observer audit_adaptive audit_fixed-pixels audit_strips audit_gvulkan
    audit_link-columns play_solo play_afr play_sfr play_post play_auto PROPERTIES LABELS gpu)
if(Python3_FOUND)
    add_test(NAME ai_bench_py
        COMMAND ${Python3_EXECUTABLE} -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/tools" -v)
    set_tests_properties(ai_bench_py PROPERTIES LABELS cpu)
endif()
if(Python3_FOUND)
    add_test(NAME stream_pixels
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_stream.py" "$<TARGET_FILE:OpenSLI>"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:OpenSLI>")
    set_tests_properties(stream_pixels PROPERTIES LABELS gpu RUN_SERIAL TRUE)
endif()

add_executable(TransportTests src/tests/transport_tests.cpp src/vk/paths.cpp)
opensli_cxx(TransportTests)
target_link_libraries(TransportTests PRIVATE Vulkan::Vulkan)
add_dependencies(TransportTests scene)
if(OPENSLI_VULKAN_LIB)
    add_dependencies(TransportTests opensli_vulkan_import)
endif()
set_target_properties(TransportTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OUT}")
add_test(NAME transport_window COMMAND TransportTests WORKING_DIRECTORY "$<TARGET_FILE_DIR:TransportTests>")
set_tests_properties(transport_window PROPERTIES LABELS gpu RUN_SERIAL TRUE)

# Opt-in Starlight lighting experiment. Off by default: with the flag off no
# target or test below exists and the default build and CTest set are unchanged.
option(OPENSLI_STARLIGHT_EXPERIMENT "Build the opt-in offline Starlight lighting experiment tests" OFF)
if(OPENSLI_STARLIGHT_EXPERIMENT)
    foreach(starlight_test IN ITEMS replay replay_extended reference_scene transport_mock)
        if(starlight_test STREQUAL "replay")
            set(starlight_source replay_test.cpp)
        else()
            set(starlight_source ${starlight_test}_test.cpp)
        endif()
        add_executable(Starlight_${starlight_test} experimental/starlight/${starlight_source})
        opensli_cxx(Starlight_${starlight_test})
        target_include_directories(Starlight_${starlight_test} PRIVATE src experimental/starlight)
        add_test(NAME starlight_${starlight_test} COMMAND Starlight_${starlight_test})
        set_tests_properties(starlight_${starlight_test} PROPERTIES LABELS cpu)
    endforeach()
    if(Python3_FOUND)
        add_test(NAME starlight_bench_py
            COMMAND ${Python3_EXECUTABLE} -B -m unittest -v test_bench
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/experimental/starlight")
        set_tests_properties(starlight_bench_py PROPERTIES LABELS cpu)
    endif()
endif()
