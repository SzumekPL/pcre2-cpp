# Uses the installed package the way other projects will. CI: cmake --install, then build and run this.
cmake_minimum_required(VERSION 3.24)
project(pcre2_cpp_consumer LANGUAGES CXX)

find_package(pcre2_cpp CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE pcre2_cpp::pcre2_cpp)

enable_testing()
add_test(NAME consumer COMMAND consumer)
