# Applies the RmlUi backports in patches/rmlui/ to the source/3rdparty/RmlUi submodule at configure
# time, so both lanes (framework and Pulp) compile the fixed sources. Uses patch(1), not git apply: the
# submodule may be a plain copy inside the superproject, where git apply would resolve paths from the
# superproject's root. Idempotent: a patch already in the
# tree is left alone, and one that applies neither way stops the configure. See
# patches/rmlui/README.md for what each patch is and when it is dropped.
#
# GM_PULP_RMLUI_BACKPORTS=OFF leaves the submodule untouched (the B2 control builds with it off).

option(GM_PULP_RMLUI_BACKPORTS "Apply patches/rmlui/*.patch to the RmlUi submodule" ON)

set(_rmlui "${CMAKE_SOURCE_DIR}/source/3rdparty/RmlUi")
file(GLOB _rmlui_patches "${CMAKE_SOURCE_DIR}/patches/rmlui/*.patch")
list(SORT _rmlui_patches)

foreach(_p IN LISTS _rmlui_patches)
	get_filename_component(_name "${_p}" NAME)
	execute_process(COMMAND patch -p1 -R -s -f --dry-run -i "${_p}" WORKING_DIRECTORY "${_rmlui}"
		RESULT_VARIABLE _applied OUTPUT_QUIET ERROR_QUIET)
	if(GM_PULP_RMLUI_BACKPORTS)
		if(_applied EQUAL 0)
			message(STATUS "RmlUi backport ${_name}: present")
			continue()
		endif()
		execute_process(COMMAND patch -p1 -N -s -f -i "${_p}" WORKING_DIRECTORY "${_rmlui}" RESULT_VARIABLE _rc ERROR_VARIABLE _err OUTPUT_VARIABLE _err)
		if(NOT _rc EQUAL 0)
			message(FATAL_ERROR "RmlUi backport ${_name} does not apply to ${_rmlui}: ${_err}")
		endif()
		message(STATUS "RmlUi backport ${_name}: applied")
	elseif(_applied EQUAL 0)
		# backports off: take an applied patch out again
		execute_process(COMMAND patch -p1 -R -s -f -i "${_p}" WORKING_DIRECTORY "${_rmlui}" RESULT_VARIABLE _rc ERROR_VARIABLE _err OUTPUT_VARIABLE _err)
		if(NOT _rc EQUAL 0)
			message(FATAL_ERROR "RmlUi backport ${_name} could not be reverted: ${_err}")
		endif()
		message(STATUS "RmlUi backport ${_name}: reverted (GM_PULP_RMLUI_BACKPORTS=OFF)")
	else()
		message(STATUS "RmlUi backport ${_name}: not applied (GM_PULP_RMLUI_BACKPORTS=OFF)")
	endif()
endforeach()
