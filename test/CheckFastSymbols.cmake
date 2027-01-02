# Fails if the AVX2 object (src/Ravl2/LeastSquares/DenseCholeskyFast.cc) defines a function or object that other
# files could share: the linker keeps one copy of each, and a copy built for AVX2 would change the Repeatable
# results, or stop a processor without AVX2. Only its own steps (Ravl2::detail::avx2) and the renamed Eigen may be there.
# cmake -DNM=<nm> -DOBJECTS=<object files> -P CheckFastSymbols.cmake
execute_process(COMMAND ${NM} -C --defined-only ${OBJECTS} OUTPUT_VARIABLE symbols RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "nm failed on ${OBJECTS}")
endif()
string(REPLACE "\n" ";" lines "${symbols}")
set(shared "")
set(entry FALSE)
foreach(line IN LISTS lines)
  # Global, weak and unique definitions only (local ones can't be shared).
  if(NOT line MATCHES "^[0-9a-fA-F]+ [TWVuDBR] ")
    continue()
  endif()
  if(line MATCHES "Ravl2::detail::avx2::")
    set(entry TRUE)
  elseif(NOT line MATCHES "Ravl2EigenAvx2|DW\\.ref\\.__gxx_personality_v0")
    list(APPEND shared "${line}")
  endif()
endforeach()
if(NOT entry)
  message(FATAL_ERROR "Ravl2::detail::avx2 steps not found in ${OBJECTS} (built with link-time optimisation?)")
endif()
if(shared)
  string(REPLACE ";" "\n" shared "${shared}")
  message(FATAL_ERROR "The AVX2 object defines code other files could share:\n${shared}")
endif()
