cmake_minimum_required(VERSION 3.24)
project(pcre2_cpp LANGUAGES C CXX)

include(FetchContent)
include(GNUInstallDirs)
FetchContent_Declare(pcre2
    GIT_REPOSITORY https://github.com/PCRE2Project/pcre2.git # with its submodule sljit, for the JIT
    GIT_TAG        pcre2-10.50 # .github/upstream-check.sh reads and bumps this line
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none # only downloads; added below, where EXCLUDE_FROM_ALL can be given
)
FetchContent_MakeAvailable(pcre2)

# The static 8-bit library only: no pcre2grep, no pcre2test.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_STATIC_LIBS ON)
set(PCRE2_BUILD_PCRE2_8 ON)
set(PCRE2_BUILD_PCRE2_16 OFF)
set(PCRE2_BUILD_PCRE2_32 OFF)
set(PCRE2_SUPPORT_JIT AUTO) # on where sljit knows the CPU
set(PCRE2_SUPPORT_UNICODE ON)
set(PCRE2_BUILD_PCRE2GREP OFF)
set(PCRE2_BUILD_TESTS OFF)
set(PCRE2_SHOW_REPORT OFF)
# EXCLUDE_FROM_ALL also drops PCRE2's own install rules (it has no option for that): ours below put
# PCRE2 where it cannot overwrite a system PCRE2.
add_subdirectory(${pcre2_SOURCE_DIR} ${pcre2_BINARY_DIR} EXCLUDE_FROM_ALL)
# The same objects as a library of our own: PCRE2 already exports pcre2-8-static, and CMake refuses to
# generate when a target is in two export sets.
find_package(Threads REQUIRED)
add_library(pcre2_cpp_c STATIC $<TARGET_OBJECTS:pcre2-8-static>)
set_target_properties(pcre2_cpp_c PROPERTIES LINKER_LANGUAGE C)
target_compile_definitions(pcre2_cpp_c INTERFACE PCRE2_STATIC) # no dllimport in pcre2.h
target_link_libraries(pcre2_cpp_c PRIVATE Threads::Threads)
target_include_directories(pcre2_cpp_c PUBLIC
    $<BUILD_INTERFACE:${pcre2_BINARY_DIR}/interface>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/pcre2_cpp>)

# C++17 stand-ins for std::expected and std::span (header-only; the header picks std:: when it can).
# SOURCE_SUBDIR points nowhere on purpose: we only need their headers, not their CMake projects.
FetchContent_Declare(tl_expected
    GIT_REPOSITORY https://github.com/TartanLlama/expected.git
    GIT_TAG        v1.3.1
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_Declare(span_lite
    GIT_REPOSITORY https://github.com/martinmoene/span-lite.git
    GIT_TAG        v0.11.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(tl_expected span_lite)

add_library(pcre2_cpp INTERFACE)
add_library(pcre2_cpp::pcre2_cpp ALIAS pcre2_cpp) # same name as after find_package
target_include_directories(pcre2_cpp INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${tl_expected_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${span_lite_SOURCE_DIR}/include>
    # pcre2_cpp/ first: our pcre2.h and stand-ins win over other copies in the same prefix
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/pcre2_cpp>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(pcre2_cpp INTERFACE pcre2_cpp_c)
target_compile_features(pcre2_cpp INTERFACE cxx_std_17)

# cmake --install, then find_package(pcre2_cpp CONFIG) + pcre2_cpp::pcre2_cpp.
install(FILES include/pcre2.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# pcre2.h and the stand-ins in a subdirectory, so they never overwrite another package's copy of the
# same files (a system PCRE2 installs pcre2.h too).
install(FILES ${pcre2_BINARY_DIR}/interface/pcre2.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pcre2_cpp)
install(FILES ${tl_expected_SOURCE_DIR}/include/tl/expected.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pcre2_cpp/tl)
install(FILES ${span_lite_SOURCE_DIR}/include/nonstd/span.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pcre2_cpp/nonstd)
install(TARGETS pcre2_cpp pcre2_cpp_c EXPORT pcre2_cpp-targets)
install(EXPORT pcre2_cpp-targets NAMESPACE pcre2_cpp:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pcre2_cpp)
install(FILES cmake/pcre2_cpp-config.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pcre2_cpp)

enable_testing()
add_executable(pcre2_test test/pcre2_test.cpp)
target_link_libraries(pcre2_test PRIVATE pcre2_cpp)
add_test(NAME pcre2_test COMMAND pcre2_test)
