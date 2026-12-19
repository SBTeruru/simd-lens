# simd-lens: write optimization records next to each object file, where
# simd-lens-cli --clean-yaml can tell whether they are current
# (docs/SPECIFICATION.md §5.6).
#
# Use it without editing the project:
#   cmake -DCMAKE_PROJECT_INCLUDE=<simd-lens>/cmake/simd-lens-records.cmake ...
# or include() it after project(). It adds the record options and, on Windows,
# line tables and a PDB; the optimization level and -march stay the project's
# choice.
#
#   Clang (GNU-style driver)  -fsave-optimization-record=yaml. Clang already
#                             names the record after the object.
#   icx / clang-cl (MSVC-style driver), icpx
#                             these write records to the working directory, so
#                             the compile rule names them <object>.opt.yaml and
#                             <object>.optrpt. icx/icpx also get -qopt-report=3:
#                             their loop vectorization results are only there.
#
# No -g is needed for the records: when it writes one, Clang turns on line
# tables by itself, and icx/icpx write the same report with or without -g. The
# executable needs line tables too, for the profilers:
#   Linux (perf)              the line tables Clang turned on are in the binary
#                             already (DWARF), so nothing is added.
#   Windows (VTune)           VTune reads source lines from the PDB, which only
#                             holds CodeView. Clang's own line tables are DWARF
#                             there, and icx writes none, so -gline-tables-only
#                             is added (it emits CodeView on Windows), except in
#                             Debug and RelWithDebInfo or when CMAKE_<LANG>_FLAGS
#                             already asks for debug info. The link gets /DEBUG
#                             to write the PDB, and /OPT:REF /OPT:ICF because
#                             /DEBUG would otherwise turn those release defaults
#                             off. Set SIMD_LENS_PDB=OFF to add none of this.
#
# Verified with Clang 23 and icx 2026.2 on Windows, and with icpx 2026.2 on
# Linux.

option(SIMD_LENS_PDB "simd-lens: on Windows, add line tables and link a PDB so that VTune finds source lines" ON)
get_property(_simd_lens_pdb_done GLOBAL PROPERTY SIMD_LENS_PDB_DONE)
if(SIMD_LENS_PDB AND NOT _simd_lens_pdb_done)
  get_property(_simd_lens_languages GLOBAL PROPERTY ENABLED_LANGUAGES)
  set(_simd_lens_pdb_langs "")
  foreach(_lang IN ITEMS C CXX)
    if(_lang IN_LIST _simd_lens_languages
       AND CMAKE_${_lang}_COMPILER_ID MATCHES "^(Clang|IntelLLVM)$"
       AND CMAKE_${_lang}_SIMULATE_ID STREQUAL "MSVC")
      list(APPEND _simd_lens_pdb_langs ${_lang})
      if(NOT CMAKE_${_lang}_FLAGS MATCHES "(^| )(-g[^ ]*|[-/]Z[7iI])( |$)")
        add_compile_options(
          "$<$<AND:$<COMPILE_LANGUAGE:${_lang}>,$<NOT:$<CONFIG:Debug,RelWithDebInfo>>>:-gline-tables-only>")
      endif()
    endif()
  endforeach()
  if(_simd_lens_pdb_langs)
    # CMAKE_PROJECT_INCLUDE runs for every project(); the first one is the top
    # directory, whose options every target below inherits.
    set_property(GLOBAL PROPERTY SIMD_LENS_PDB_DONE TRUE)
    add_link_options("LINKER:/DEBUG" "LINKER:/OPT:REF" "LINKER:/OPT:ICF")
  endif()
  unset(_simd_lens_pdb_langs)
endif()
unset(_simd_lens_pdb_done)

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
