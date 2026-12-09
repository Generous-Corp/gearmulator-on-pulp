# An effect product (CandyVerb, DigiSpace, OL-3S, the Triplex-330s, Jade FX) as Pulp plug-ins through the format adapter:
# the product's JucePlugin sources and its processor, unchanged (the upstream editor included, over the shadows), as an
# AU v2 music effect (aumf PImp, as the originals are aumf), a VST3 and a CLAP. SDK lane only. Built in place and validated
# by path; the build never installs it. Editor: macOS everywhere, Linux with the X11 surface.
#
#   gm_pulp_effect(<target>
#       NAME <plug-in name> BUNDLE <bundle id> CODE <AU subtype> UID <four words, comma separated>
#       PRODUCT <the original's name> FOURCC <the original's 4CC> LIB <device library> DATA <binary data target>
#       DIRS <folders of the product's plug-in sources> IN <input bus name> OUT <output bus name> TAIL <seconds>
#       [VERSION <version>] [EXCLUDE <regex of sources left out>] [DEFINES <more definitions>]
#       [SOURCES_EXTRA <more source files>] [INCLUDES <more include folders>]
#       [SURFACE <a GmAuChannelSurface constant of gmAuInstrument.h, when the original's AU differs from the effects' default>])

include(${GM_PULP_DIR}/cmake/GmDescriptorFactsTest.cmake)
set(GM_FX_PULP_VERSION "2.2.29")

function(gm_pulp_effect _target)
	cmake_parse_arguments(P "" "NAME;BUNDLE;CODE;UID;PRODUCT;FOURCC;LIB;DATA;IN;OUT;TAIL;VERSION;EXCLUDE;SURFACE" "DIRS;DEFINES;SOURCES_EXTRA;INCLUDES" ${ARGN})
	if(NOT P_VERSION)
		set(P_VERSION ${GM_FX_PULP_VERSION})
	endif()
	if(APPLE)
		set(_formats AU VST3 CLAP)
		set(_ui UI gmPulpEditorUi)
		set(_needs Pulp::ausdk gmPulpEditorUi)
		set(_hasEditor 1)
	elseif(GM_PULP_NATIVE_SURFACE_ENABLED)
		set(_formats VST3 CLAP)
		set(_ui UI gmPulpEditorUi)
		set(_needs gmPulpEditorUi)
		set(_hasEditor 1)
	else()
		set(_formats VST3 CLAP)
		set(_ui "")
		set(_needs "")
		set(_hasEditor 0)
	endif()
	set(_missing "")
	foreach(_t gmPulpFormat pulpEditorLib ${P_LIB} ${P_DATA} ${_needs})
		if(NOT TARGET ${_t})
			list(APPEND _missing ${_t})
		endif()
	endforeach()
	if(NOT COMMAND pulp_add_plugin OR _missing)
		message(STATUS "${_target}: needs pulp_add_plugin and ${_missing}; not built")
		return()
	endif()

	set(_sources "")
	foreach(_d ${P_DIRS})
		file(GLOB _s ${CMAKE_SOURCE_DIR}/${_d}/*.cpp)
		list(APPEND _sources ${_s})
	endforeach()
	list(FILTER _sources EXCLUDE REGEX "serverPlugin\\.cpp$")
	if(P_EXCLUDE)
		list(FILTER _sources EXCLUDE REGEX "${P_EXCLUDE}")
	endif()

	# A source that returns an infinity (an infinite tail) is built without finite-math-only: under it the compiler may treat
	# the constant as poison and return any value, which a host then reads as the tail (0 s, or garbage).
	if(NOT MSVC)
		foreach(_src ${_sources})
			file(READ "${_src}" _text)
			string(FIND "${_text}" "INFINITY" _inf)
			if(NOT _inf EQUAL -1)
				set_source_files_properties("${_src}" PROPERTIES COMPILE_OPTIONS "-fno-finite-math-only")
			endif()
		endforeach()
	endif()

	# the entry points are shared by every effect: this folder's, told apart by each target's definitions
	get_filename_component(_here "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" DIRECTORY)
	set(PULP_PLUGIN_ENTRY_DIR "${_here}")
	pulp_add_plugin(${_target}
		FORMATS ${_formats}
		${_ui}
		ACCEPTS_MIDI
		PLUGIN_NAME "${P_NAME}"
		BUNDLE_ID "${P_BUNDLE}"
		MANUFACTURER "${GM_PULP_VENDOR}"
		VERSION "${P_VERSION}"
		CATEGORY Effect
		PLUGIN_CODE "${P_CODE}"
		MANUFACTURER_CODE "PImp"
		SOURCES ${_sources} ${P_SOURCES_EXTRA}
	)

	set(_surfaceDefine "")
	if(P_SURFACE)
		set(_surfaceDefine GM_FX_AU_SURFACE=${P_SURFACE})
	endif()
	string(REPLACE "," ", " _uidWords "${P_UID}")
	set(_defines JucePlugin_Name="${P_PRODUCT}" JucePlugin_Manufacturer="The Usual Suspects"
		JucePlugin_IsSynth=0 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
		Plugin4CC="${P_FOURCC}" JucePlugin_Lv2Uri="" ${P_DEFINES}
		GM_FX_NAME="${P_NAME}" GM_FX_BUNDLE="${P_BUNDLE}" GM_FX_VERSION="${P_VERSION}" GM_FX_IN="${P_IN}" GM_FX_OUT="${P_OUT}" GM_FX_TAIL=${P_TAIL}
		GM_FX_AU_CLASS=${_target}AU ${_surfaceDefine} "GM_FX_UID=${_uidWords}" GM_PULP_HAS_EDITOR=${_hasEditor})
	set(_libs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore ${P_LIB} ${P_DATA})
	if(APPLE)
		list(APPEND _libs "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit")
	endif()
	foreach(t ${_target}_Core ${_target}_AU ${_target}_VST3 ${_target}_CLAP)
		if(TARGET ${t})
			# skins.h: upstream generates it into each product's build folder (buildSkinHeader)
			foreach(_d ${P_DIRS})
				target_include_directories(${t} PRIVATE "${CMAKE_BINARY_DIR}/${_d}")
			endforeach()
			target_include_directories(${t} PRIVATE ${_here} ${P_INCLUDES})
			target_compile_definitions(${t} PRIVATE ${_defines})
			target_link_libraries(${t} PRIVATE ${_libs})
		endif()
	endforeach()
	# a build that may ship carries no editor test entry points: the flag is off in every product of this lane
	if(TARGET ${_target}_CLAP AND COMMAND gm_pulp_descriptor_facts_test)
		gm_pulp_descriptor_facts_test(pulp_${_target}_descriptor_facts ${_target}_CLAP)
	endif()
	if(APPLE AND _hasEditor)
		if(GM_PULP_EDITOR_TEST_HOOKS)
			# a test build: the plug-ins export the editor's capture and dump entry points as well (the export list names only
			# the factory and the view factory class otherwise)
			foreach(f AU VST3 CLAP)
				if(TARGET ${_target}_${f})
					target_link_options(${_target}_${f} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
				endif()
			endforeach()
		else()
			# a build that may ship: no plug-in carries the test entry points or their names
			foreach(f AU VST3 CLAP)
				if(TARGET ${_target}_${f})
					add_test(NAME pulp_${_target}_${f}_release_lacks_test_hooks
						COMMAND sh -c "f=\"$<TARGET_FILE:${_target}_${f}>\"; test -f \"$f\" || exit 2; if nm -gU \"$f\" | grep -q gmTestEditor || strings -a \"$f\" | grep -q -e gmTestEditor -e GM_PULP_RESIZE_; then echo 'test hooks present'; exit 1; fi; echo 'no test hooks'")
				endif()
			endforeach()
		endif()
	endif()
	# the CLAP's tail as a host reads it after activation, at two rates: the original's seconds, or infinite
	if(APPLE AND GM_PULP_HOST_TOOLS AND TARGET ${_target}_CLAP AND GM_PULP_SDK_DIR AND EXISTS "${GM_PULP_SDK_DIR}/include/clap/clap.h")
		if(NOT TARGET gmClapEffectRender)
			add_executable(gmClapEffectRender ${CMAKE_SOURCE_DIR}/tools/pulp/effects/clap_effect_render.cpp)
			target_include_directories(gmClapEffectRender PRIVATE "${GM_PULP_SDK_DIR}/include")
			target_link_libraries(gmClapEffectRender PRIVATE ${CMAKE_DL_LIBS})
			set_property(TARGET gmClapEffectRender PROPERTY FOLDER "Pulp")
		endif()
		if(P_TAIL LESS 0)
			set(_clapTail infinite)
		else()
			string(REGEX REPLACE "\\..*$" "" _clapTail "${P_TAIL}")
		endif()
		set(_scratch "${CMAKE_BINARY_DIR}/test-scratch/${_target}_clap_tail")
		file(MAKE_DIRECTORY "${_scratch}/home" "${_scratch}/data")
		add_test(NAME pulp_${_target}_clap_tail
			COMMAND ${CMAKE_SOURCE_DIR}/tools/pulp/effects/clap_tail_check.sh $<TARGET_FILE:gmClapEffectRender> "$<TARGET_BUNDLE_DIR:${_target}_CLAP>" ${_clapTail} "${_scratch}")
		set_tests_properties(pulp_${_target}_clap_tail PROPERTIES TIMEOUT 120)
	endif()
	# the AU instantiated and rendered from its bundle path with no ROM, as a host does: it comes up as an aumf effect with the
	# original's channel capabilities, its programs as presets, and renders a block for each input width
	if(APPLE AND GM_PULP_HOST_TOOLS AND TARGET ${_target}_AU AND TARGET gmAuEffectProbe)
		# the tail in seconds the AU must report at any rate: a whole number, or inf for -1
		if(P_TAIL LESS 0)
			set(_tailText inf)
		else()
			string(REGEX REPLACE "\\..*$" "" _tailText "${P_TAIL}")
		endif()
		add_test(NAME pulp_${_target}_au_instantiate
			COMMAND ${CMAKE_SOURCE_DIR}/tools/pulp/effects/au_instantiate_check.sh $<TARGET_FILE:gmAuEffectProbe>
				"$<TARGET_BUNDLE_DIR:${_target}_AU>" ${_target}AUFactory ${P_CODE} "${CMAKE_BINARY_DIR}/test-scratch/${_target}_au_instantiate" ${_tailText})
		set_tests_properties(pulp_${_target}_au_instantiate PROPERTIES TIMEOUT 120)
		# the input layout follows the input format through every order a host sets them in (auval's layout checks)
		# (only a product with a measured surface publishes layouts)
		if(P_SURFACE AND TARGET gmAuLayoutProbe)
			add_test(NAME pulp_${_target}_au_layout
				COMMAND gmAuLayoutProbe "$<TARGET_BUNDLE_DIR:${_target}_AU>" ${_target}AUFactory aumf ${P_CODE} PImp)
			set_tests_properties(pulp_${_target}_au_layout PROPERTIES TIMEOUT 120)
		endif()
	endif()
	message(STATUS "${_target}: ${_formats} (aumf ${P_CODE} PImp) through the format adapter")
endfunction()
