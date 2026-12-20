cmake_minimum_required(VERSION 3.16)
project(fish_tank_host_tests C)

enable_testing()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(APP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/app")
set(UNITY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/unity")
set(F407_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/main_f407")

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
    "${F407_DIR}/IF"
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

# Member B's pure calculation and debounce functions use the same driver
# sources as firmware, with the GPIO/DMA/timer implementation disabled.
add_executable(member_b_driver_tests
    "${UNITY_DIR}/src/unity.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_member_b_drivers.c"
    "${F407_DIR}/SENSORS_ACT/bsp_ds18b20.c"
    "${F407_DIR}/SENSORS_ACT/bsp_hcsr04.c"
    "${F407_DIR}/SENSORS_ACT/bsp_safety_io.c"
    "${F407_DIR}/SENSORS_ACT/bsp_tds.c"
)
target_include_directories(member_b_driver_tests PRIVATE
    "${UNITY_DIR}/src"
    "${APP_DIR}"
    "${F407_DIR}/IF"
    "${F407_DIR}/SENSORS_ACT"
)
target_include_directories(member_b_driver_tests SYSTEM PRIVATE
    "${F407_DIR}/USER"
    "${F407_DIR}/CORE"
    "${F407_DIR}/FWLIB/Inc"
)
target_compile_definitions(member_b_driver_tests PRIVATE STM32F40_41xxx)
target_compile_options(member_b_driver_tests PRIVATE -Wall -Wextra -Werror)
target_link_libraries(member_b_driver_tests PRIVATE m)
add_test(NAME member_b_driver_tests COMMAND member_b_driver_tests)
