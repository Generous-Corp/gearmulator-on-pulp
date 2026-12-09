# Native Jade Metal and Native JadeFX Metal: Jade's processor and editor sources (jadeJucePlugin), unchanged apart from
# the carried patch that takes them off the other framework's API, as two Pulp plug-ins through the format adapter:
#   Jade    (Pulp): instrument,  AU v2 aumu Njad PImp, VST3 and CLAP;
#   JadeFX  (Pulp): music effect, AU v2 aumf Njaf PImp, VST3 and CLAP, through the shared effect product function: the
#                   same device with its audio input playing through the patch's effects (jadeLib::g_deviceFlagAudioInput),
#                   and its own skin.
# The original types JadeFX as aumf (an effect that takes MIDI, for patch and control SysEx), measured from its
# Info.plist: the Pulp build keeps that type. Built in place and validated by path; the build never installs either.

if(APPLE)
	set(_jadeFormats AU VST3 CLAP)
	set(_jadeUi UI gmPulpEditorUi)
	set(_jadeNeeds Pulp::ausdk gmPulpEditorUi)
	set(_jadeHasEditor 1)
elseif(GM_PULP_NATIVE_SURFACE_ENABLED)
	set(_jadeFormats VST3 CLAP)
	set(_jadeUi UI gmPulpEditorUi)
	set(_jadeNeeds gmPulpEditorUi)
	set(_jadeHasEditor 1)
else()
	set(_jadeFormats VST3 CLAP)
	set(_jadeUi "")
	set(_jadeNeeds "")
	set(_jadeHasEditor 0)
endif()

# The product's resources (skins, parameter descriptions, init patch, skins.h): jadeJucePlugin_BinaryData, which the
# frontend adds from upstream's folder when the other framework's plug-in build is off.

set(_jadeMissing "")
foreach(_t gmPulpFormat pulpEditorLib jadeLib jadeJucePlugin_BinaryData ${_jadeNeeds})
	if(NOT TARGET ${_t})
		list(APPEND _jadeMissing ${_t})
	endif()
endforeach()
if(NOT COMMAND pulp_add_plugin OR _jadeMissing)
	message(STATUS "NativeJadeMetal: needs pulp_add_plugin and ${_jadeMissing}; not built")
	return()
endif()

set(GM_JADE_PULP_VERSION "2.2.29")

file(GLOB jadeSources ${CMAKE_SOURCE_DIR}/source/ronaldo/jade/jadeJucePlugin/*.cpp)
list(FILTER jadeSources EXCLUDE REGEX "serverPlugin\\.cpp$")

set(_jadeLibs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore jadeLib jadeJucePlugin_BinaryData)
if(APPLE)
	list(APPEND _jadeLibs "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit")
endif()

# gm_jade_plugin(<target> <name> <category> <code> <original 4CC> <original name> <is synth> <bundle suffix> <entry dir>)
# Each plug-in's entry points (au_v2_entry.cpp, clap_entry.cpp, vst3_entry.cpp) are in its own folder, <entry dir>.
function(gm_jade_plugin _target _name _category _code _fourcc _dataName _isSynth _bundleSuffix _entry)
	set(PULP_PLUGIN_ENTRY_DIR ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${_entry})
	pulp_add_plugin(${_target}
		FORMATS ${_jadeFormats}
		${_jadeUi}
		ACCEPTS_MIDI
		PLUGIN_NAME "${_name}"
		BUNDLE_ID "com.pulp.importer.${_bundleSuffix}"
		MANUFACTURER "${GM_PULP_VENDOR}"
		VERSION "${GM_JADE_PULP_VERSION}"
		CATEGORY ${_category}
		PLUGIN_CODE "${_code}"
		MANUFACTURER_CODE "PImp"
		SOURCES ${jadeSources}
	)
	set(_defines JucePlugin_Name="${_dataName}" PluginName="${_dataName}" JucePlugin_Manufacturer="The Usual Suspects"
		JucePlugin_IsSynth=${_isSynth} JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
		Plugin4CC="${_fourcc}" JucePlugin_Lv2Uri="" GM_JADE_PULP_VERSION="${GM_JADE_PULP_VERSION}"
		GM_JADE_PLUGIN_NAME="${_name}" GM_JADE_BUNDLE_ID="com.pulp.importer.${_bundleSuffix}"
		GM_PULP_HAS_EDITOR=${_jadeHasEditor})
	foreach(f Core AU VST3 CLAP)
		set(t ${_target}_${f})
		if(NOT TARGET ${t})
			continue()
		endif()
		# skins.h: upstream generates it into the product's build folder (buildSkinHeader)
		target_include_directories(${t} PRIVATE "${CMAKE_BINARY_DIR}/source/ronaldo/jade/jadeJucePlugin" ${CMAKE_CURRENT_FUNCTION_LIST_DIR})
		target_compile_definitions(${t} PRIVATE ${_defines})
		target_link_libraries(${t} PRIVATE ${_jadeLibs})
	endforeach()
	set(${_target}_DEFINES ${_defines} PARENT_SCOPE)
endfunction()

gm_jade_plugin(NativeJadeMetal "Jade (Pulp)" Instrument Njad Tjad Jade 1 native-jade-metal jade)
# JadeFX through the effect product function every effect shares (products/effects/PulpEffect.cmake): the same sources
# with JucePlugin_IsSynth 0, an AU music effect like the original's. Tail 0: Jade's processor keeps the base's.
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeJadeFxMetal
	NAME "JadeFX (Pulp)" BUNDLE "com.pulp.importer.native-jadefx-metal" CODE Njaf
	UID "0xb91807d3,0x4b362b5f,0xb6f27007,0x5a912922"
	PRODUCT "JadeFX" FOURCC Tjaf LIB jadeLib DATA jadeJucePlugin_BinaryData
	DIRS source/ronaldo/jade/jadeJucePlugin IN "Input" OUT "Out" TAIL 0.0)

include(${GM_PULP_DIR}/cmake/GmDescriptorFactsTest.cmake)

foreach(_p NativeJadeMetal NativeJadeFxMetal)
	string(TOLOWER ${_p} _pl)
	foreach(f AU VST3 CLAP)
		if(NOT TARGET ${_p}_${f})
			continue()
		endif()
		string(TOLOWER ${f} _f)
		if(GM_PULP_EDITOR_TEST_HOOKS)
			if(APPLE)
				target_link_options(${_p}_${f} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
			endif()
		else()
			# a build that may ship: the plug-in carries neither the test entry points nor their names
			if(APPLE)
				set(_nm "nm -gU")
			else()
				set(_nm "nm -D --defined-only")
			endif()
			add_test(NAME pulp_${_pl}_${_f}_release_lacks_test_hooks
				COMMAND sh -c "f=\"$<TARGET_FILE:${_p}_${f}>\"; test -f \"$f\" || exit 2; if ${_nm} \"$f\" | grep -q gmTestEditor || strings -a \"$f\" | grep -q -e gmTestEditor -e GM_PULP_RESIZE_; then echo 'test hooks present'; exit 1; fi; echo 'no test hooks'")
		endif()
		if(UNIX AND NOT APPLE AND NOT f STREQUAL "AU")
			add_test(NAME pulp_${_pl}_${_f}_no_unresolved_symbols
				COMMAND sh -c "f=\"$<TARGET_FILE:${_p}_${f}>\"; test -f \"$f\" || exit 2; u=$(ldd -r \"$f\" 2>&1 | grep 'undefined symbol'); if [ -n \"$u\" ]; then echo \"$u\" | c++filt; exit 1; fi; echo 'all symbols resolve'")
		endif()
	endforeach()
	# the entry point's descriptor facts against the made processor (gmClapFactsProbe, strict), ROM-free; gm_pulp_effect
	# adds JadeFX's
	if(_p STREQUAL "NativeJadeMetal" AND TARGET ${_p}_CLAP AND COMMAND gm_pulp_descriptor_facts_test)
		gm_pulp_descriptor_facts_test(pulp_${_pl}_descriptor_facts ${_p}_CLAP)
	endif()
endforeach()

# the editor test over the product's processor and skin (gmEditorTest.mm: create, attach, resize, close, settings)
if(COMMAND gm_pulp_editor_test)
	gm_pulp_editor_test(pulpGmEditorTest_NativeJadeMetal pulp_gm_editor_nativejademetal
		DATA_NAME Jade PLUGIN_NAME "Jade (Pulp)" BUNDLE_ID com.pulp.importer.native-jade-metal
		SKIN_FILE jadeBeely.rml SKIN_SOURCE "${CMAKE_SOURCE_DIR}/source/ronaldo/jade/jadeJucePlugin/skins/jadeBeely"
		SOURCES ${jadeSources} LIBS jadeLib jadeJucePlugin_BinaryData gmRmlPluginCore
		DEFINES JucePlugin_Manufacturer="The Usual Suspects" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
			JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0 Plugin4CC="Tjad" JucePlugin_Lv2Uri="" PluginName="Jade")
	if(TARGET pulpGmEditorTest_NativeJadeMetal)
		target_include_directories(pulpGmEditorTest_NativeJadeMetal PRIVATE "${CMAKE_BINARY_DIR}/source/ronaldo/jade/jadeJucePlugin")
	endif()
endif()
# The offscreen AU editor probe (tools/pulp/n6c-editor) opens an effect as well as an instrument with --type; its test
# refuses an unknown type and registers JadeFX as aumf (ROM-free)
if(APPLE AND GM_PULP_HOST_TOOLS AND TARGET NativeJadeFxMetal_AU)
	if(NOT TARGET gmAuEditorProbe)
		add_executable(gmAuEditorProbe ${CMAKE_SOURCE_DIR}/tools/pulp/n6c-editor/au_editor_probe.mm)
		target_compile_options(gmAuEditorProbe PRIVATE -fobjc-arc)
		target_link_libraries(gmAuEditorProbe PRIVATE "-framework AudioToolbox" "-framework AppKit" "-framework CoreFoundation"
			"-framework CoreAudioKit" "-framework QuartzCore" "-framework Metal")
		set_property(TARGET gmAuEditorProbe PROPERTY FOLDER "Pulp")
	endif()
	add_test(NAME pulp_au_editor_probe_type
		COMMAND ${CMAKE_SOURCE_DIR}/tools/pulp/n6c-editor/test_au_editor_probe_type.sh $<TARGET_FILE:gmAuEditorProbe>
			$<TARGET_FILE:NativeJadeFxMetal_AU> NativeJadeFxMetalAUFactory Njaf aumf)
	set_tests_properties(pulp_au_editor_probe_type PROPERTIES TIMEOUT 120)
endif()
# The CLAP probe's readback tolerance (tools/pulp/a7-clap): a planted wrong value on a normalised 0..1 parameter must
# not read as the value written (Jade's original publishes 0..1)
if(APPLE AND GM_PULP_HOST_TOOLS AND GM_PULP_SDK_DIR AND EXISTS "${GM_PULP_SDK_DIR}/include/clap/clap.h")
	if(NOT TARGET gmClapProbe)
		add_executable(gmClapProbe ${CMAKE_SOURCE_DIR}/tools/pulp/a7-clap/clap_probe.mm)
		target_compile_options(gmClapProbe PRIVATE -fobjc-arc)
		target_include_directories(gmClapProbe PRIVATE "${GM_PULP_SDK_DIR}/include")
		target_link_libraries(gmClapProbe PRIVATE "-framework AppKit")
		set_property(TARGET gmClapProbe PROPERTY FOLDER "Pulp")
	endif()
	add_test(NAME pulp_clap_probe_tolerance_selftest COMMAND gmClapProbe --selftest)
endif()
message(STATUS "NativeJadeMetal, NativeJadeFxMetal: ${_jadeFormats} through the format adapter")
