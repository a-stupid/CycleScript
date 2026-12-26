cmake_minimum_required(VERSION 3.25)
project(CycleScript VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(CY_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" ON)

add_library(cyclescript STATIC
    src/value.c
    src/gc.c
    src/cy_string.c
    src/table.c
    src/object.c
    src/lexer.c
    src/parser.c
    src/compiler.c
    src/vm.c
    src/stdlib.c
    src/api.c
    src/checker.c
)

target_include_directories(cyclescript
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (UNIX)
    target_link_libraries(cyclescript PUBLIC m)
endif()

function(cy_apply_warnings target)
    if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Werror -Wpedantic
            -Wshadow -Wconversion -Wno-sign-conversion
        )
        if (CY_ENABLE_SANITIZERS)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endfunction()

cy_apply_warnings(cyclescript)

add_executable(cy src/main.c)
target_include_directories(cy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cy PRIVATE cyclescript)
cy_apply_warnings(cy)

enable_testing()

add_executable(test_gc_table tests/test_gc_table.c)
target_include_directories(test_gc_table PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_gc_table PRIVATE cyclescript)
cy_apply_warnings(test_gc_table)
add_test(NAME test_gc_table COMMAND test_gc_table)

add_executable(test_lexer tests/test_lexer.c)
target_include_directories(test_lexer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_lexer PRIVATE cyclescript)
cy_apply_warnings(test_lexer)
add_test(NAME test_lexer COMMAND test_lexer)

add_executable(test_vm tests/test_vm.c)
target_include_directories(test_vm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_vm PRIVATE cyclescript)
cy_apply_warnings(test_vm)
add_test(NAME test_vm COMMAND test_vm)

add_executable(test_m3 tests/test_m3.c)
target_include_directories(test_m3 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_m3 PRIVATE cyclescript)
cy_apply_warnings(test_m3)
add_test(NAME test_m3 COMMAND test_m3)

add_executable(test_m4 tests/test_m4.c)
target_link_libraries(test_m4 PRIVATE cyclescript)
cy_apply_warnings(test_m4)
add_test(NAME test_m4 COMMAND test_m4)

add_executable(test_m5 tests/test_m5.c)
target_link_libraries(test_m5 PRIVATE cyclescript)
cy_apply_warnings(test_m5)
add_test(NAME test_m5 COMMAND test_m5)

add_executable(test_edge_cases tests/test_edge_cases.c)
target_include_directories(test_edge_cases PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_edge_cases PRIVATE cyclescript)
cy_apply_warnings(test_edge_cases)
add_test(NAME test_edge_cases COMMAND test_edge_cases)

add_executable(test_bug_hunt tests/test_bug_hunt.c)
target_include_directories(test_bug_hunt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_bug_hunt PRIVATE cyclescript)
cy_apply_warnings(test_bug_hunt)
add_test(NAME test_bug_hunt COMMAND test_bug_hunt)
