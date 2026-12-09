# gmPulpFormat: a product's pluginLib::Processor as a pulp::format::Processor (the format adapter the
# Pulp-lane plug-ins build on). Needs Pulp's format and state libraries, which only the installed
# SDK provides.

if(NOT TARGET gmPluginLibCore OR NOT TARGET Pulp::format)
	message(STATUS "gmPulpFormat: no Pulp::format (source fallback), the format adapter is not built")
	return()
endif()

add_library(gmPulpFormat STATIC gmFormatProcessor.cpp gmFormatProcessor.h gmStateValues.h)
target_include_directories(gmPulpFormat PUBLIC ${CMAKE_CURRENT_LIST_DIR} ${GM_PULP_DIR}/pulpPluginLib)
target_link_libraries(gmPulpFormat PUBLIC gmPluginLibCore Pulp::format)
# the adapter tests host and text values for NaN (an unparsable text is NaN); -Ofast would fold that to false
if(NOT MSVC)
	target_compile_options(gmPulpFormat PRIVATE -fno-finite-math-only)
endif()
set_property(TARGET gmPulpFormat PROPERTY FOLDER "Pulp")
message(STATUS "gmPulpFormat: format adapter over Pulp::format")

# the system frameworks the Pulp lane links on macOS; nothing elsewhere
set(GM_PULP_CF "")
if(APPLE)
	set(GM_PULP_CF "-framework CoreFoundation")
endif()

add_executable(pulpGmFormatProcessorTest gmFormatProcessorTest.cpp)
target_link_libraries(pulpGmFormatProcessorTest PRIVATE gmPulpFormat ${GM_PULP_CF})
set_property(TARGET pulpGmFormatProcessorTest PROPERTY FOLDER "Pulp")
# the measured surface rows are data of the fork's receipts folder, which a published tree does not carry
set(GM_PULP_SURFACE_ROWS ${CMAKE_SOURCE_DIR}/receipts/p0/param-surface/host-surface-rows.json)
if(EXISTS ${GM_PULP_SURFACE_ROWS})
	add_test(NAME pulp_gm_format_processor COMMAND pulpGmFormatProcessorTest
		${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/parameterDescriptions_n2x.json
		${GM_PULP_SURFACE_ROWS})
else()
	message(STATUS "gmPulpFormat: the measured surface rows are not in this tree, pulp_gm_format_processor is not defined")
endif()

# An effect through the adapter: the layouts it offers, and a stereo or mono input reaching the device (in place too).
add_executable(pulpGmEffectInputTest gmEffectInputTest.cpp)
target_link_libraries(pulpGmEffectInputTest PRIVATE gmPulpFormat ${GM_PULP_CF})
set_property(TARGET pulpGmEffectInputTest PROPERTY FOLDER "Pulp")
add_test(NAME pulp_gm_effect_input COMMAND pulpGmEffectInputTest
	${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/parameterDescriptions_n2x.json)

# The AU entry macros of gmAuInstrument.h, each expanded once as a product does (built with everything, never linked): a
# change to the shared host-surface class that breaks a macro fails here. AU: macOS only, with the SDK's AU library.
if(APPLE AND TARGET Pulp::ausdk)
	add_library(pulpGmAuMacroGuard OBJECT gmAuMacroGuardInstrument.cpp gmAuMacroGuardSurface.cpp gmAuMacroGuardEffect.cpp)
	target_link_libraries(pulpGmAuMacroGuard PRIVATE gmPulpFormat Pulp::ausdk)
	set_property(TARGET pulpGmAuMacroGuard PROPERTY FOLDER "Pulp")
	# what a host reads from an AU and renders through it, loaded from its bundle path (tools/pulp/effects/au_effect_probe.cpp)
	if(GM_PULP_HOST_TOOLS)
		add_executable(gmAuEffectProbe ${CMAKE_SOURCE_DIR}/tools/pulp/effects/au_effect_probe.cpp)
		target_link_libraries(gmAuEffectProbe PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
		set_property(TARGET gmAuEffectProbe PROPERTY FOLDER "Pulp")
		# the input channel layout a host reads back as it changes the input format and sets layouts (tools/pulp/au-surface/auLayoutProbe.cpp)
		add_executable(gmAuLayoutProbe ${CMAKE_SOURCE_DIR}/tools/pulp/au-surface/auLayoutProbe.cpp)
		target_link_libraries(gmAuLayoutProbe PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
		set_property(TARGET gmAuLayoutProbe PROPERTY FOLDER "Pulp")
	endif()
endif()

# The unit and flags the AU adapter reports for a host-surface parameter (gmAuParameterInfo.h). AU: macOS only.
if(APPLE)
add_executable(pulpGmAuParameterInfoTest gmAuParameterInfoTest.cpp)
target_link_libraries(pulpGmAuParameterInfoTest PRIVATE "-framework AudioToolbox")
set_property(TARGET pulpGmAuParameterInfoTest PROPERTY FOLDER "Pulp")
add_test(NAME pulp_gm_au_parameter_info COMMAND pulpGmAuParameterInfoTest)

# The same rules on a built product AU, read the way a host reads them (kAudioUnitProperty_ParameterInfo). Each
# expectation is <id>:<meta 0|1>:<AU unit>, taken from the original AU's measured surface. ROM-free.
#   gm_pulp_au_parameter_traits_test(<AU target> <factory symbol> <subtype> <expectation> ...)
add_executable(pulpGmAuParameterTraitsProbe gmAuParameterTraitsProbe.cpp)
target_link_libraries(pulpGmAuParameterTraitsProbe PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
set_property(TARGET pulpGmAuParameterTraitsProbe PROPERTY FOLDER "Pulp")
function(gm_pulp_au_parameter_traits_test _target _factory _subtype)
	if(NOT TARGET ${_target}_AU)
		return()
	endif()
	set(data "${CMAKE_CURRENT_BINARY_DIR}/${_target}-traits-data")
	add_test(NAME ${_target}_au_parameter_traits
		COMMAND pulpGmAuParameterTraitsProbe "$<TARGET_BUNDLE_DIR:${_target}_AU>/Contents/MacOS/$<TARGET_FILE_NAME:${_target}_AU>" ${_factory} ${_subtype} ${ARGN})
	set_tests_properties(${_target}_au_parameter_traits PROPERTIES TIMEOUT 120
		ENVIRONMENT "GEARMULATOR_HEADLESS_DIALOGS=1;TUS_DATA_FOLDER=${data}/")
	file(MAKE_DIRECTORY "${data}")
endfunction()
else()
	function(gm_pulp_au_parameter_traits_test)
	endfunction()
endif()

# The real Nodal processor behind the adapter: n2xJucePlugin's sources unchanged, through the Pulp
# shadows, with the Pulp editor library (N6b-2c). The product's own JucePlugin_* defines.
if(TARGET pulpEditorLib AND TARGET n2xLib AND TARGET n2xJucePlugin_BinaryData)
	file(GLOB gmN2xSources ${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/*.cpp)
	list(FILTER gmN2xSources EXCLUDE REGEX "serverPlugin\\.cpp$")
	# 2.2.27 generates skins.h into n2xJucePlugin's build folder (cmake/skins.cmake), not next to the sources
	set_property(SOURCE ${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/n2xPluginProcessor.cpp APPEND PROPERTY
		INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/source/claudia/n2x/n2xJucePlugin")
	add_executable(pulpGmN2xSurfaceTest gmN2xSurfaceTest.cpp ${gmN2xSources})
	target_link_libraries(pulpGmN2xSurfaceTest PRIVATE gmPulpFormat pulpEditorLib pulpRmlUiNative gmRmlUiCore n2xLib n2xJucePlugin_BinaryData ${GM_PULP_CF})
	target_compile_definitions(pulpGmN2xSurfaceTest PRIVATE JucePlugin_Name="NodalRed2x" JucePlugin_Manufacturer="The Usual Suspects"
		JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
		Plugin4CC="Tn2x" JucePlugin_Lv2Uri="")
	set_property(TARGET pulpGmN2xSurfaceTest PROPERTY FOLDER "Pulp")
	if(EXISTS ${GM_PULP_SURFACE_ROWS})
		add_test(NAME pulp_gm_n2x_surface COMMAND pulpGmN2xSurfaceTest ${GM_PULP_SURFACE_ROWS})
	else()
		message(STATUS "gmPulpFormat: the measured surface rows are not in this tree, pulp_gm_n2x_surface is not defined")
	endif()
else()
	message(STATUS "gmPulpFormat: no Pulp editor library or n2x targets, the Nodal surface test is not defined")
endif()

# The product's editor behind Pulp's editor-host contract (pulp_add_plugin ... UI gmPulpEditorUi): the AU v2
# contract view factory serves it through kAudioUnitProperty_CocoaUI. It needs a native surface: macOS only so far.
# Linux: the same editor over Pulp's X11 GlSurface, when GM_PULP_LINUX_EDITOR is ON and the SDK has Pulp::native.
if(TARGET pulpEditorLib AND (APPLE OR GM_PULP_NATIVE_SURFACE_ENABLED))
	if(APPLE)
		add_library(gmPulpEditorUi STATIC gmEditorFactory.cpp gmEditorFactory.h gmEditorView.mm gmEditorView.h)
	else()
		add_library(gmPulpEditorUi STATIC gmEditorFactory.cpp gmEditorFactory.h gmEditorView.cpp gmEditorView.h)
		target_link_libraries(gmPulpEditorUi PUBLIC gmPulpNative gmPulpRmlGl3)
	endif()
	target_include_directories(gmPulpEditorUi PUBLIC ${CMAKE_CURRENT_LIST_DIR})
	target_link_libraries(gmPulpEditorUi PUBLIC gmPulpFormat pulpEditorLib)
	set_target_properties(gmPulpEditorUi PROPERTIES
		PULP_EDITOR_FACTORY_FUNCTION "::pulpPluginLib::gmEditorFactory"
		PULP_EDITOR_FACTORY_HEADER "gmEditorFactory.h"
		FOLDER "Pulp")
	# Test builds only: the editor's capture and dump entry points for host-side probes (gmEditorFactory.cpp). Never
	# on in a build that ships; pulp_au_release_lacks_test_hooks checks the AU of every build without it.
	option(GM_PULP_EDITOR_TEST_HOOKS "test builds: export the editor's capture and dump entry points from the plug-ins" OFF)
	if(GM_PULP_EDITOR_TEST_HOOKS AND (APPLE OR WIN32))
		target_compile_definitions(gmPulpEditorUi PRIVATE GM_PULP_EDITOR_TEST_HOOKS=1)
		if(APPLE)
			target_link_libraries(gmPulpEditorUi PUBLIC "-framework CoreGraphics" "-framework ImageIO")
		endif()
		message(WARNING "gmPulpEditorUi: TEST HOOKS ON (gmTestEditorCapture): a test build, never ship it")
	endif()
	message(STATUS "gmPulpEditorUi: the product's editor as a contract editor")

	# A product's editor through the contract, as the AU view factory opens it, on an offscreen host view
	# (gmEditorTest.mm): the editor rows, and the settings row across processes (written by one, read by a fresh one;
	# a root without the file, a second empty root and the same root with its settings file deleted, opens at the
	# defaults). One test binary per product:
	#   gm_pulp_editor_test(<target> <test name> DATA_NAME <JucePlugin_Name> PLUGIN_NAME <name> BUNDLE_ID <id>
	#       SKIN_FILE <root rml> SKIN_SOURCE <skin folder in the source tree> SOURCES ... LIBS ... DEFINES ...)
	function(gm_pulp_editor_test _target _test)
		cmake_parse_arguments(T "" "DATA_NAME;PLUGIN_NAME;BUNDLE_ID;SKIN_FILE;SKIN_SOURCE" "SOURCES;LIBS;DEFINES" ${ARGN})
		add_executable(${_target} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/gmEditorTest.mm ${T_SOURCES})
		target_link_libraries(${_target} PRIVATE gmPulpEditorUi pulpEditorLib pulpRmlUiNative gmRmlUiCore ${T_LIBS}
			"-framework CoreFoundation" "-framework CoreAudio" "-framework CoreMIDI" "-framework AppKit")
		foreach(t gmRmlPluginCore gmPulpXmlProperties)
			if(TARGET ${t})
				target_link_libraries(${_target} PRIVATE ${t})
			endif()
		endforeach()
		target_compile_definitions(${_target} PRIVATE ${T_DEFINES} JucePlugin_Name="${T_DATA_NAME}"
			GM_EDITOR_TEST_PLUGIN_NAME="${T_PLUGIN_NAME}" GM_EDITOR_TEST_BUNDLE_ID="${T_BUNDLE_ID}"
			GM_EDITOR_TEST_SKIN_FILE="${T_SKIN_FILE}" GM_EDITOR_TEST_SKIN_SOURCE="${T_SKIN_SOURCE}"
			GM_PULP_SHARE_ORIGINAL_SETTINGS=$<BOOL:${GM_PULP_SHARE_ORIGINAL_SETTINGS}>)
		set_property(TARGET ${_target} PROPERTY FOLDER "Pulp")
		# the editor test opens a real window on the host: labelled window, left out of unattended runs (ctest -LE window)
		add_test(NAME ${_test} COMMAND ${_target})
		set_tests_properties(${_test} PROPERTIES LABELS "window")
		set_tests_properties(${_test} PROPERTIES TIMEOUT 300)
		# the product's folder under the data root: its own (<name>.pulp), or the original's in a build that shares its settings
		if(GM_PULP_SHARE_ORIGINAL_SETTINGS)
			set(_product_folder ${T_DATA_NAME})
		else()
			set(_product_folder ${T_DATA_NAME}.pulp)
		endif()
		add_test(NAME ${_test}_settings
			COMMAND sh -c "set -e; r=$(mktemp -d); t=\"$<TARGET_FILE:${_target}>\"; \
\"$t\" --settings write \"$r/a\"; \"$t\" --settings read \"$r/a\" persisted; \"$t\" --settings read \"$r/a\" fitted; \"$t\" --settings read \"$r/a\" persisted; \
mkdir -p \"$r/empty\"; cp \"$r/a/default-width.txt\" \"$r/empty/\"; \"$t\" --settings read \"$r/empty\" default; \
\"$t\" --settings write \"$r/b\"; rm \"$r/b/The Usual Suspects/${_product_folder}/config/${T_DATA_NAME}.xml\"; \"$t\" --settings read \"$r/b\" default")
		set_tests_properties(${_test}_settings PROPERTIES TIMEOUT 600 LABELS "window")
	endfunction()

	if(TARGET n2xLib AND TARGET n2xJucePlugin_BinaryData)
		gm_pulp_editor_test(pulpGmEditorTest pulp_gm_editor
			DATA_NAME NodalRed2x PLUGIN_NAME "Native Nodal Metal" BUNDLE_ID com.pulp.importer.native-nodal-metal
			SKIN_FILE n2xTrancy.rml SKIN_SOURCE "${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/skins/n2xTrancy"
			SOURCES ${gmN2xSources} LIBS n2xLib n2xJucePlugin_BinaryData
			DEFINES JucePlugin_Manufacturer="The Usual Suspects" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
				JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0 Plugin4CC="Tn2x" JucePlugin_Lv2Uri=""
				GM_EDITOR_TEST_PRESET_STEP=1)
	endif()
endif()
