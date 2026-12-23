cmake_minimum_required(VERSION 3.20)
project(OpenXR-SimGoggles VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
    message(FATAL_ERROR "OpenXR-SimGoggles targets Windows x64 OpenXR runtimes.")
endif()

add_library(OpenXR-SimGoggles SHARED
    src/goggles_layer.cpp
    src/goggles_exports.def
)
target_include_directories(OpenXR-SimGoggles PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(OpenXR-SimGoggles PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(OpenXR-SimGoggles PRIVATE wintrust crypt32 advapi32)

add_executable(SimGoggles-CLI
    src/goggles_cli.cpp
)
target_include_directories(SimGoggles-CLI PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(SimGoggles-CLI PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(SimGoggles-CLI PRIVATE wintrust crypt32 advapi32)

enable_testing()
add_executable(test_goggles
    tests/test_goggles.cpp
)
target_include_directories(test_goggles PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(test_goggles PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(test_goggles PRIVATE wintrust crypt32 advapi32)
add_test(NAME goggles_unit_and_handshake COMMAND test_goggles $<TARGET_FILE:OpenXR-SimGoggles>)
