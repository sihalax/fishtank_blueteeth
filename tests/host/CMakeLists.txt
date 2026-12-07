cmake_minimum_required(VERSION 3.16)
project(fish_tank_host_tests C)

enable_testing()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(APP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/app")
set(UNITY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/unity")

add_executable(host_tests
    "${UNITY_DIR}/src/unity.c"
    "${APP_DIR}/core/app_err.c"
    "${APP_DIR}/core/state_machine.c"
    "${APP_DIR}/core/manual_watchdog.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/fake_port.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_state_machine.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_manual_watchdog.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_main.c"
)

target_include_directories(host_tests PRIVATE
    "${UNITY_DIR}/src"
    "${APP_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(host_tests PRIVATE
    APP_LOG_DISABLE
)

target_compile_options(host_tests PRIVATE
    -Wall
    -Wextra
    -Werror
)

target_link_libraries(host_tests PRIVATE m)

add_test(NAME host_tests COMMAND host_tests)
