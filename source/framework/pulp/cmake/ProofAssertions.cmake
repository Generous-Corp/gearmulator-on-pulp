# Proof executables intentionally use assert() as a test oracle. Keep those
# checks live in Release, without changing production plugin/library flags.
function(pulp_enable_proof_assertions)
  get_property(proof_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  foreach(proof_target IN LISTS proof_targets)
    get_target_property(proof_type "${proof_target}" TYPE)
    if(proof_type STREQUAL "EXECUTABLE")
      if(MSVC)
        target_compile_options("${proof_target}" PRIVATE /UNDEBUG)
      else()
        target_compile_options("${proof_target}" PRIVATE -UNDEBUG)
      endif()
      # Fail compilation if later configuration accidentally cancels the
      # undefine; a green executable with erased assertions is not evidence.
      target_sources("${proof_target}" PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/proof_assertions_enabled.cpp")
    endif()
  endforeach()
endfunction()
