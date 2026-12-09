# The source view: the Pulp build's picture of an upstream library.
#
# Upstream files include their siblings with quoted includes, which the compiler
# resolves in the including file's own directory before any include path. So a
# Pulp header cannot take the place of an upstream one through include paths
# alone. Instead each library gets a directory in the build tree holding symbolic
# links: one to every upstream file the Pulp build may see, unchanged, and one to
# the Pulp shadow header for each upstream header that has to be replaced. The
# Framework-touching upstream files are absent, so including one by accident fails to
# compile instead of pulling framework in.
#
# gm_pulp_stage_view(<lib> FILES <upstream files...> SHADOWS <shadow headers...>
#                    [KEEP <generated files...>] OUT_SOURCES <var>)
# Upstream files come from source/framework/framework/<lib>/, shadows from
# source/framework/pulp/shadow/<lib>/. <var> receives the view paths of FILES.
# Staging an unchanged view changes nothing on disk: a link that already points where it should is left alone, so
# configuring again does not make every file of the view newer than the objects built from it. Entries that are no
# longer wanted are removed; KEEP names generated files (written into the view by configure_file) to leave in place.

function(gm_pulp_stage_view lib)
	cmake_parse_arguments(ARG "" "OUT_SOURCES" "FILES;SHADOWS;KEEP" ${ARGN})

	set(upstream "${CMAKE_SOURCE_DIR}/source/framework/juce/${lib}")
	set(shadow "${GM_PULP_DIR}/shadow/${lib}")
	set(view "${GM_PULP_VIEW_DIR}/${lib}")

	# the links the view is to hold: name -> target (a shadow replaces an upstream file of the same name)
	set(wanted "")
	set(sources "")
	foreach(name IN LISTS ARG_FILES)
		if(NOT EXISTS "${upstream}/${name}")
			message(FATAL_ERROR "source view ${lib}: upstream file ${name} does not exist; rerun tools/pulp/upstream/classify_upstream.py --lib ${lib} --write")
		endif()
		set(target_of_${name} "${upstream}/${name}")
		list(APPEND wanted "${name}")
		list(APPEND sources "${view}/${name}")
	endforeach()
	foreach(name IN LISTS ARG_SHADOWS)
		if(NOT EXISTS "${shadow}/${name}")
			message(FATAL_ERROR "source view ${lib}: shadow header ${name} does not exist")
		endif()
		set(target_of_${name} "${shadow}/${name}")
		list(APPEND wanted "${name}")
	endforeach()
	list(REMOVE_DUPLICATES wanted)

	file(MAKE_DIRECTORY "${view}")
	file(GLOB_RECURSE present LIST_DIRECTORIES false RELATIVE "${view}" "${view}/*")
	foreach(name IN LISTS present)
		if(NOT name IN_LIST wanted AND NOT name IN_LIST ARG_KEEP)
			file(REMOVE "${view}/${name}")
		endif()
	endforeach()
	foreach(name IN LISTS wanted)
		# files in subdirectories (patchdb/, patchmanager/) keep them, so their quoted includes resolve
		get_filename_component(dir "${view}/${name}" DIRECTORY)
		file(MAKE_DIRECTORY "${dir}")
		set(current "")
		if(IS_SYMLINK "${view}/${name}")
			file(READ_SYMLINK "${view}/${name}" current)
		endif()
		if(NOT current STREQUAL target_of_${name})
			file(REMOVE "${view}/${name}")
			file(CREATE_LINK "${target_of_${name}}" "${view}/${name}" SYMBOLIC)
		endif()
	endforeach()

	# the lists are generated into a .cmake file; changing it reconfigures and restages
	set(${ARG_OUT_SOURCES} ${sources} PARENT_SCOPE)
endfunction()
