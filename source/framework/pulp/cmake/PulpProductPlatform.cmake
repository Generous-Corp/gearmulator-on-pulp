# Per-platform choices a product's CMakeLists shares: its formats and editor, its system frameworks, and the
# binary tests that read a built plug-in's exported or unresolved symbols.
#
# gm_pulp_product_platform(<prefix>) sets in the caller:
#   <prefix>_FORMATS  macOS: AU VST3 CLAP; elsewhere VST3 CLAP
#   <prefix>_UI       macOS: UI gmPulpEditorUi; Linux with GM_PULP_LINUX_EDITOR: the same; elsewhere empty (no editor)
#   <prefix>_NEEDS    the targets only macOS needs (Pulp::ausdk, gmPulpEditorUi)
#   <prefix>_SYSLIBS  the system frameworks the product links on macOS; empty elsewhere
#   <prefix>_DEFINES  GM_PULP_HAS_EDITOR=0/1 for the entry points
function(gm_pulp_product_platform _p)
	if(APPLE)
		set(${_p}_FORMATS AU VST3 CLAP PARENT_SCOPE)
		set(${_p}_UI UI gmPulpEditorUi PARENT_SCOPE)
		set(${_p}_NEEDS Pulp::ausdk gmPulpEditorUi PARENT_SCOPE)
		set(${_p}_SYSLIBS "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit" PARENT_SCOPE)
		set(${_p}_DEFINES GM_PULP_HAS_EDITOR=1 PARENT_SCOPE)
	elseif(GM_PULP_NATIVE_SURFACE_ENABLED)
		# Linux with GM_PULP_LINUX_EDITOR on and an SDK that has Pulp::native: the editor over the X11 surface
		set(${_p}_FORMATS VST3 CLAP PARENT_SCOPE)
		set(${_p}_UI UI gmPulpEditorUi PARENT_SCOPE)
		set(${_p}_NEEDS gmPulpEditorUi PARENT_SCOPE)
		set(${_p}_SYSLIBS "" PARENT_SCOPE)
		set(${_p}_DEFINES GM_PULP_HAS_EDITOR=1 PARENT_SCOPE)
	else()
		set(${_p}_FORMATS VST3 CLAP PARENT_SCOPE)
		set(${_p}_UI "" PARENT_SCOPE)
		set(${_p}_NEEDS "" PARENT_SCOPE)
		set(${_p}_SYSLIBS "" PARENT_SCOPE)
		set(${_p}_DEFINES GM_PULP_HAS_EDITOR=0 PARENT_SCOPE)
	endif()
endfunction()

# gm_pulp_release_lacks_test_hooks(<test name> <target>): a build that may ship exports no editor test entry point
function(gm_pulp_release_lacks_test_hooks _test _target)
	if(APPLE)
		set(_nm "nm -gU")
	else()
		set(_nm "nm -D --defined-only")
	endif()
	add_test(NAME ${_test}
		COMMAND sh -c "f=\"$<TARGET_FILE:${_target}>\"; test -f \"$f\" || exit 2; if ${_nm} \"$f\" | grep -q gmTestEditor || strings -a \"$f\" | grep -q -e gmTestEditor -e GM_PULP_RESIZE_; then echo 'test hooks present'; exit 1; fi; echo 'no test hooks'")
endfunction()

# gm_pulp_no_unresolved_symbols(<test name> <target>): ELF only. A plug-in is a shared module, linked with
# undefined symbols allowed, so one left unresolved fails only when a host loads it; ldd -r lists them.
function(gm_pulp_no_unresolved_symbols _test _target)
	if(NOT UNIX OR APPLE)
		return()
	endif()
	add_test(NAME ${_test}
		COMMAND sh -c "f=\"$<TARGET_FILE:${_target}>\"; test -f \"$f\" || exit 2; u=$(ldd -r \"$f\" 2>&1 | grep 'undefined symbol'); if [ -n \"$u\" ]; then echo \"$u\" | c++filt; exit 1; fi; echo 'all symbols resolve'")
endfunction()

# gm_pulp_descriptor_facts_test(<test name> <clap target>): the built CLAP is loaded as a host loads it and its plug-in created,
# which makes the product's processor; with GM_PULP_FACTS_STRICT=1 a difference between the entry point's descriptor facts
# (gmDescriptorFacts.h) and that processor's buses or MIDI flags aborts the probe. Runs on a scratch home and data folder.
function(gm_pulp_descriptor_facts_test _test _target)
	if(NOT GM_PULP_SDK_DIR OR NOT EXISTS "${GM_PULP_SDK_DIR}/include/clap/clap.h")
		return()
	endif()
	if(NOT TARGET gmClapFactsProbe)
		add_executable(gmClapFactsProbe ${GM_PULP_DIR}/pulpPluginFormat/gmClapFactsProbe.c)
		target_include_directories(gmClapFactsProbe PRIVATE "${GM_PULP_SDK_DIR}/include")
		target_link_libraries(gmClapFactsProbe PRIVATE ${CMAKE_DL_LIBS})
		set_property(TARGET gmClapFactsProbe PROPERTY FOLDER "Pulp")
	endif()
	set(_scratch "${CMAKE_BINARY_DIR}/test-scratch/${_test}")
	file(MAKE_DIRECTORY "${_scratch}/home" "${_scratch}/data")
	if(APPLE)
		set(_bundle "$<TARGET_BUNDLE_DIR:${_target}>")
	else()
		set(_bundle "$<TARGET_FILE:${_target}>")
	endif()
	add_test(NAME ${_test} COMMAND gmClapFactsProbe "$<TARGET_FILE:${_target}>" "${_bundle}")
	set_tests_properties(${_test} PROPERTIES TIMEOUT 120
		ENVIRONMENT "GM_PULP_FACTS_STRICT=1;GEARMULATOR_HEADLESS_DIALOGS=1;HOME=${_scratch}/home;TUS_DATA_FOLDER=${_scratch}/data/")
endfunction()
