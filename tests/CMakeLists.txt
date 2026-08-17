cmake_minimum_required(VERSION 3.16)
project(automesh_core_tests C)

enable_testing()

add_executable(automesh_core_test
    automesh_core_test.c
    ../main/automesh_core.c)

target_include_directories(automesh_core_test PRIVATE ../main)
target_compile_features(automesh_core_test PRIVATE c_std_11)
target_compile_options(automesh_core_test PRIVATE
    -Wall
    -Wextra
    -Werror
    -pedantic)

add_test(NAME automesh_core_test COMMAND automesh_core_test)
