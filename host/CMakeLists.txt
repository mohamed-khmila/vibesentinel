# Host build: unit tests + simulator for the hardware-independent core.
#   cmake -S host -B build-host -DVS_SANITIZE=ON && cmake --build build-host
#   ctest --test-dir build-host --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(vibesentinel_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
option(VS_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(VS_COVERAGE "Build with gcov instrumentation" OFF)

if(VS_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
endif()
if(VS_COVERAGE)
    add_compile_options(--coverage -O0)
    add_link_options(--coverage)
endif()

add_subdirectory(../components/vs_core vs_core)

enable_testing()
foreach(t features autoencoder health policy telemetry pipeline)
    add_executable(test_${t} tests/test_${t}.c)
    target_include_directories(test_${t} PRIVATE tests)
    target_link_libraries(test_${t} PRIVATE vs_core)
    add_test(NAME ${t} COMMAND test_${t})
endforeach()

add_executable(vs_sim sim/vs_sim.c)
target_link_libraries(vs_sim PRIVATE vs_core)
add_test(NAME sim_bearing_scenario COMMAND vs_sim --scenario bearing --quiet --expect-alarm)
add_test(NAME sim_healthy_no_false_alarm COMMAND vs_sim --scenario healthy --windows 600 --quiet --expect-normal)
