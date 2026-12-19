# simd-lens: write optimization records next to each object file, where
# simd-lens-cli --clean-yaml can tell whether they are current
# (docs/SPECIFICATION.md §5.6).
#
# Use it without editing the project:
#   cmake -DCMAKE_PROJECT_INCLUDE=<simd-lens>/cmake/simd-lens-records.cmake ...
# or include() it after project(). It only adds the record options: the
# optimization level, -march and -gline-tables-only stay the project's choice.
#
#   Clang (GNU-style driver)  -fsave-optimization-record=yaml. Clang already
#                             names the record after the object.
#   icx / clang-cl (MSVC-style driver), icpx
#                             these write records to the working directory, so
#                             the compile rule names them <object>.opt.yaml and
#                             <object>.optrpt. icx/icpx also get -qopt-report=3:
#                             their loop vectorization results are only there.
#
# Verified with Clang 23 and icx 2026.2 on Windows, and with icpx 2026.2 on
# Linux.

get_property(_simd_lens_languages GLOBAL PROPERTY ENABLED_LANGUAGES)
foreach(_lang IN ITEMS C CXX)
  if(NOT _lang IN_LIST _simd_lens_languages)
    continue()
  endif()
  set(_id "${CMAKE_${_lang}_COMPILER_ID}")
  set(_variant "${CMAKE_${_lang}_COMPILER_FRONTEND_VARIANT}")
  set(_rule "CMAKE_${_lang}_COMPILE_OBJECT")
  if(${_rule} MATCHES "optimization-record")
    continue()  # already applied (CMAKE_PROJECT_INCLUDE runs for every project())
  endif()

  if(_variant STREQUAL "MSVC" AND _id MATCHES "^(Clang|IntelLLVM)$")
    string(APPEND ${_rule} " \"/clang:-foptimization-record-file=<OBJECT>.opt.yaml\"")
    if(_id STREQUAL "IntelLLVM")
      string(APPEND ${_rule} " /Qopt-report:3 \"/Qopt-report-file:<OBJECT>.optrpt\"")
    endif()
  elseif(_id STREQUAL "IntelLLVM")
    string(APPEND ${_rule}
      " \"-foptimization-record-file=<OBJECT>.opt.yaml\" -qopt-report=3 \"-qopt-report-file=<OBJECT>.optrpt\"")
  elseif(_id MATCHES "Clang$")  # Clang, AppleClang
    string(APPEND ${_rule} " -fsave-optimization-record=yaml")
  else()
    message(WARNING "simd-lens: ${_lang} compiler ${_id} writes no optimization records")
  endif()
endforeach()
unset(_simd_lens_languages)
unset(_lang)
unset(_id)
unset(_variant)
unset(_rule)
