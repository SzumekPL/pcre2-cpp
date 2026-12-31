include(CMakeFindDependencyMacro)
find_dependency(Threads) # PCRE2's JIT locks its executable memory
include("${CMAKE_CURRENT_LIST_DIR}/pcre2_cpp-targets.cmake")
