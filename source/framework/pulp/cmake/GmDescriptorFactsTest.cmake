# the facts probe: see the descriptor facts test in the other products (PulpProductPlatform.cmake there)
# gm_pulp_descriptor_facts_test(<test name> <clap target>): the built CLAP is loaded as a host loads it and its plug-in created,
# which makes the product's processor; with GM_PULP_FACTS_STRICT=1 a difference between the entry point's descriptor facts
# (gmDescriptorFacts.h) and that processor's buses or MIDI flags aborts the probe. Runs on a scratch home and data folder.
function(gm_pulp_descriptor_facts_test _test _target)
	if(NOT GM_PULP_SDK_DIR OR NOT EXISTS "${GM_PULP_SDK_DIR}/include/clap/clap.h")
		return()
	endif()
	if(NOT TARGET gmClapFactsProbe)
		add_executable(gmClapFactsProbe ${CMAKE_SOURCE_DIR}/source/framework/pulp/pulpPluginFormat/gmClapFactsProbe.c)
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

