# gm_pulp_binary_data(<target> [NAMESPACE <ns>] [HEADER_NAME <header>] SOURCES <file>...)
#
# Embeds files as a static library with the interface of juce_add_binary_data (same identifiers, sizes and lookup
# functions) without framework or its code-generation tool: PulpBinaryDataGenerate.cmake runs as a build step.
#
# GM_PULP_NOJUCE_BINARYDATA (ON by default when framework is not part of the build) makes juce_add_binary_data itself
# resolve here, so upstream CMake files that call it configure without the framework tree.

set(_gmBdGenerator "${CMAKE_CURRENT_LIST_DIR}/PulpBinaryDataGenerate.cmake")

function(gm_pulp_binary_data target)
	cmake_parse_arguments(ARG "" "NAMESPACE;HEADER_NAME" "SOURCES" ${ARGN})
	list(LENGTH ARG_SOURCES _count)
	if(_count LESS 1)
		message(FATAL_ERROR "gm_pulp_binary_data must be passed at least one file to encode")
	endif()
	if(NOT ARG_NAMESPACE)
		set(ARG_NAMESPACE BinaryData)
	endif()
	if(NOT ARG_HEADER_NAME)
		set(ARG_HEADER_NAME BinaryData.h)
	endif()

	set(_dir "${CMAKE_CURRENT_BINARY_DIR}/pulp_binarydata_${target}/JuceLibraryCode")
	file(MAKE_DIRECTORY "${_dir}")

	set(_list "")
	set(_absolute "")
	foreach(_f IN LISTS ARG_SOURCES)
		if(NOT IS_ABSOLUTE "${_f}")
			set(_f "${CMAKE_CURRENT_SOURCE_DIR}/${_f}")
		endif()
		list(APPEND _absolute "${_f}")
		string(APPEND _list "${_f}\n")
	endforeach()
	set(_listFile "${_dir}/input_file_list")
	file(WRITE "${_listFile}" "${_list}")

	add_custom_command(
		OUTPUT "${_dir}/${ARG_HEADER_NAME}" "${_dir}/BinaryData1.cpp"
		COMMAND ${CMAKE_COMMAND}
			-DGM_BD_NAMESPACE=${ARG_NAMESPACE} -DGM_BD_HEADER=${ARG_HEADER_NAME}
			-DGM_BD_OUT_DIR=${_dir} -DGM_BD_LIST=${_listFile}
			-P "${_gmBdGenerator}"
		DEPENDS "${_listFile}" ${_absolute} "${_gmBdGenerator}"
		VERBATIM)

	add_library(${target} STATIC "${_dir}/BinaryData1.cpp" "${_dir}/${ARG_HEADER_NAME}")
	set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
	target_include_directories(${target} INTERFACE "${_dir}")
	target_compile_features(${target} PRIVATE cxx_std_17)
	if(ARG_HEADER_NAME STREQUAL "BinaryData.h")
		target_compile_definitions(${target} INTERFACE JUCE_TARGET_HAS_BINARY_DATA=1)
	endif()
endfunction()
