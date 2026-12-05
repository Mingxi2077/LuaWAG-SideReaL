cmake_minimum_required(VERSION 3.28)
project(instance_batch_probe LANGUAGES CXX)

find_package(SDL3 CONFIG REQUIRED)
add_library(instance_batch_probe MODULE probe.cpp)
target_compile_features(instance_batch_probe PRIVATE cxx_std_17)
target_include_directories(instance_batch_probe PRIVATE "${WAG_LUAJIT_INCLUDE_DIR}/luajit-2.1")
target_link_libraries(instance_batch_probe PRIVATE SDL3::SDL3 "${WAG_LUAJIT_LIBRARY}")
if(WIN32)
    target_link_libraries(instance_batch_probe PRIVATE opengl32)
else()
    find_package(OpenGL REQUIRED)
    target_link_libraries(instance_batch_probe PRIVATE OpenGL::GL)
endif()
set_target_properties(instance_batch_probe PROPERTIES PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${PROBE_OUTPUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROBE_OUTPUT_DIR}")
