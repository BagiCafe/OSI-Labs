cmake_minimum_required(VERSION 3.14)
project(lab5 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(impl1 SHARED impl1.c)
add_library(impl2 SHARED impl2.c)
set_target_properties(impl1 impl2 PROPERTIES SUFFIX ".so")
target_link_libraries(impl1 PRIVATE m)
target_link_libraries(impl2 PRIVATE m)

add_executable(program1 program1.c)
set_target_properties(program1 PROPERTIES BUILD_RPATH_USE_ORIGIN TRUE)
target_link_libraries(program1 PRIVATE impl1)

add_executable(program2 program2.c)
target_link_libraries(program2 PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(program2 impl1 impl2)
