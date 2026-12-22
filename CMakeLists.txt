cmake_minimum_required(VERSION 3.22)
project(dragon_city_offline_recomp C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

add_library(dc_offline SHARED
    src/recomp/dc_offline_shim.c
)

target_include_directories(dc_offline PUBLIC src/recomp)
target_link_libraries(dc_offline PRIVATE log android)
