# Keep one copy of the debug information, compressed, beside the object files.
#
# With plain -g the linker copies it into every program: EnkiIntegration's build folder was 89 GB, 63 GB of that
# copies in the programs; with this it is 15 GB (dragon, 2026-12-23). -gsplit-dwarf leaves most of it in .dwo files
# next to the objects, -gz=zstd compresses it. gdb works as before in place; a program copied to another machine, or
# kept after its build folder is deleted, has only basic backtraces: configure with -DSPLIT_DEBUG_INFO=OFF for those.
#
# Include this straight after project(), before any dependency is fetched. It does something only on Linux with GCC
# (Apple clang gains nothing, and refuses -gz=zstd under -Werror) and only at the top level: a parent decides for its
# subprojects, which inherit these flags. The first build after it is switched on or off is a full rebuild.
#
# The same file is in each of our repositories; keep them alike.

if(PROJECT_IS_TOP_LEVEL AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  option(SPLIT_DEBUG_INFO "Keep debug information once, compressed, in .dwo files beside the objects" ON)
  if(SPLIT_DEBUG_INFO)
    include(CheckCXXSourceCompiles)
    # -gz=zstd needs an assembler and a linker built with zstd (binutils 2.40 on), so try both.
    set(CMAKE_REQUIRED_FLAGS "-g -gz=zstd")
    check_cxx_source_compiles("int main() { return 0; }" SPLIT_DEBUG_INFO_HAS_ZSTD)
    unset(CMAKE_REQUIRED_FLAGS)
    set(_split_debug_flags -gsplit-dwarf)
    if(SPLIT_DEBUG_INFO_HAS_ZSTD)
      list(APPEND _split_debug_flags -gz=zstd)
    endif()
    # Normal variables: they win over the cache's defaults and cover the subprojects added later.
    foreach(_language C CXX)
      foreach(_config DEBUG RELWITHDEBINFO)
        foreach(_flag ${_split_debug_flags})
          if(NOT " ${CMAKE_${_language}_FLAGS_${_config}} " MATCHES " ${_flag} ")
            string(APPEND CMAKE_${_language}_FLAGS_${_config} " ${_flag}")
          endif()
        endforeach()
      endforeach()
    endforeach()
    unset(_split_debug_flags)
  endif()
endif()
