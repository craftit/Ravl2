# Minimal finder for bgfx when fetched via CPM into _deps

# Common locations used by CPM packages:
#  - bgfx.cmake layout: <build>/_deps/bgfx.cmake-src/bgfx
#  - direct bgfx fetch: <build>/_deps/bgfx-src
set(_BGFX_HINT_DIR         "${CMAKE_BINARY_DIR}/_deps/bgfx-src"                   CACHE PATH "Hint path to bgfx sources (legacy)")
set(_BGFX_CMAKE_HINT_DIR   "${CMAKE_BINARY_DIR}/_deps/bgfx.cmake-src/bgfx"       CACHE PATH "Hint path to bgfx sources (bgfx.cmake)")

# Public include dir for C++ side
if(EXISTS "${_BGFX_CMAKE_HINT_DIR}/include")
  set(BGFX_INCLUDE_DIRS "${_BGFX_CMAKE_HINT_DIR}/include" "${_BGFX_CMAKE_HINT_DIR}/3dparty" )
elseif(EXISTS "${_BGFX_HINT_DIR}/include")
  set(BGFX_INCLUDE_DIRS "${_BGFX_HINT_DIR}/include" "${_BGFX_HINT_DIR}/3dparty" )
else()
  set(BGFX_INCLUDE_DIRS "${_BGFX_HINT_DIR}/include" "${_BGFX_HINT_DIR}/3dparty" )
endif()

# Shader include dir contains bgfx_shader.sh under <bgfx_root>/src. BGFX_DIR (set by bgfx.cmake) comes first: it
# is where the sources really are, also when FETCHCONTENT_SOURCE_DIR_BGFX.CMAKE puts them outside the build.
# A value given or found before is kept while it still holds bgfx_shader.sh; an empty or stale one is looked for again.
if(NOT BGFX_SHADER_INCLUDE_DIR OR NOT EXISTS "${BGFX_SHADER_INCLUDE_DIR}/bgfx_shader.sh")
  set(_bgfx_shader_dir "")
  foreach(_root "${BGFX_DIR}" "${_BGFX_CMAKE_HINT_DIR}" "${_BGFX_HINT_DIR}")
    if(_root AND EXISTS "${_root}/src/bgfx_shader.sh")
      set(_bgfx_shader_dir "${_root}/src")
      break()
    endif()
  endforeach()
  set(BGFX_SHADER_INCLUDE_DIR "${_bgfx_shader_dir}" CACHE PATH "bgfx shader include directory (contains bgfx_shader.sh)" FORCE)
endif()

# If a target named bgfx already exists (provided by a package), mark as found
if(TARGET bgfx)
  set(BGFX_FOUND TRUE)
else()
  # Leave BGFX_FOUND as FALSE; linking will be handled by caller if not present
  if(EXISTS "${BGFX_INCLUDE_DIRS}/bgfx/bgfx.h")
    set(BGFX_FOUND TRUE)
  else()
    set(BGFX_FOUND FALSE)
  endif()
endif()

# Export cache variables for consumers
set(BGFX_INCLUDE_DIRS "${BGFX_INCLUDE_DIRS}" CACHE PATH "bgfx public include directory")

mark_as_advanced(BGFX_INCLUDE_DIRS BGFX_SHADER_INCLUDE_DIR _BGFX_HINT_DIR _BGFX_CMAKE_HINT_DIR)
