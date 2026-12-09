# Native JE8086 Metal: JE-8086's processor and editor sources, unchanged, as a Pulp AU v2 instrument
# (aumu Njpv PImp) through the format adapter. SDK lane only. Built in place and validated by path; the
# build never installs it (auval runs against a per-user copy that is removed afterwards). Its editor is the product's
# own, served through the editor-host contract (UI gmPulpEditorUi, the AU v2 contract view factory).

gm_pulp_product_platform(_je)
set(_jeMissing "")
foreach(_t gmPulpFormat pulpEditorLib jeLib jeJucePlugin_BinaryData ${_je_NEEDS})
	if(NOT TARGET ${_t})
		list(APPEND _jeMissing ${_t})
	endif()
endforeach()
if(NOT COMMAND pulp_add_plugin OR _jeMissing)
	message(STATUS "NativeJE8086Metal: needs pulp_add_plugin and ${_jeMissing}; not built")
	return()
endif()

set(GM_JE_PULP_VERSION "2.2.29")

file(GLOB jeSources ${CMAKE_SOURCE_DIR}/source/ronaldo/je8086/jeJucePlugin/*.cpp)
list(FILTER jeSources EXCLUDE REGEX "serverPlugin\\.cpp$")

pulp_add_plugin(NativeJE8086Metal
	FORMATS ${_je_FORMATS}
	${_je_UI}
	ACCEPTS_MIDI
	PLUGIN_NAME "JE8086 (Pulp)"
	BUNDLE_ID "com.pulp.importer.native-je8086-metal"
	MANUFACTURER "${GM_PULP_VENDOR}"
	VERSION "${GM_JE_PULP_VERSION}"
	CATEGORY Instrument
	PLUGIN_CODE "Njpv"
	MANUFACTURER_CODE "PImp"
	SOURCES ${jeSources}
)

set(_jeDefines JucePlugin_Name="JE8086" JucePlugin_Manufacturer="The Usual Suspects"
	JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
	Plugin4CC="Tjpv" JucePlugin_Lv2Uri="" GM_JE_PULP_VERSION="${GM_JE_PULP_VERSION}" ${_je_DEFINES})
set(_jeLibs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore jeLib jeJucePlugin_BinaryData ${_je_SYSLIBS})
foreach(t NativeJE8086Metal_Core NativeJE8086Metal_AU NativeJE8086Metal_VST3 NativeJE8086Metal_CLAP)
	if(TARGET ${t})
		# skins.h: upstream generates it into the product's build folder (buildSkinHeader)
		target_include_directories(${t} PRIVATE "${CMAKE_BINARY_DIR}/source/ronaldo/je8086/jeJucePlugin")
		target_compile_definitions(${t} PRIVATE ${_jeDefines})
		target_link_libraries(${t} PRIVATE ${_jeLibs})
	endif()
endforeach()
foreach(f AU VST3 CLAP)
	if(NOT TARGET NativeJE8086Metal_${f})
		continue()
	endif()
	string(TOLOWER ${f} _f)
	gm_pulp_no_unresolved_symbols(pulp_nativeje8086metal_${_f}_no_unresolved_symbols NativeJE8086Metal_${f})
	if(f STREQUAL "CLAP" AND COMMAND gm_pulp_descriptor_facts_test)
		gm_pulp_descriptor_facts_test(pulp_nativeje8086metal_descriptor_facts NativeJE8086Metal_CLAP)
	endif()
	if(GM_PULP_EDITOR_TEST_HOOKS)
		# a test build: the plug-in exports the editor's capture and dump entry points as well
		if(APPLE)
			target_link_options(NativeJE8086Metal_${f} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
		endif()
	else()
		# a build that may ship: the plug-in carries neither the test entry points nor their names
		gm_pulp_release_lacks_test_hooks(pulp_nativeje8086metal_${_f}_release_lacks_test_hooks NativeJE8086Metal_${f})
	endif()
endforeach()
# the editor test over the product's processor and skin (gmEditorTest.mm: create, attach, resize, close, settings)
if(COMMAND gm_pulp_editor_test)
	gm_pulp_editor_test(pulpGmEditorTest_NativeJE8086Metal pulp_gm_editor_nativeje8086metal
		DATA_NAME JE8086 PLUGIN_NAME "JE8086 (Pulp)" BUNDLE_ID com.pulp.importer.native-je8086-metal
		SKIN_FILE jeTrancy.rml SKIN_SOURCE "${CMAKE_SOURCE_DIR}/source/ronaldo/je8086/jeJucePlugin/skins/jeTrancy"
		SOURCES ${jeSources} LIBS jeLib jeJucePlugin_BinaryData gmRmlPluginCore
		DEFINES ${_jeDefines})
	if(TARGET pulpGmEditorTest_NativeJE8086Metal)
		target_include_directories(pulpGmEditorTest_NativeJE8086Metal PRIVATE "${CMAKE_BINARY_DIR}/source/ronaldo/je8086/jeJucePlugin")	# skins.h, as for the AU
	endif()
endif()
message(STATUS "NativeJE8086Metal: ${_je_FORMATS} through the format adapter")

# JE8086FX: the same processor as an effect (aumf Njpf PImp)
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeJE8086FXMetal
	NAME "JE8086FX (Pulp)" BUNDLE "com.pulp.importer.native-je8086fx-metal" CODE Njpf
	UID "0x9b52d7e3,0x0c4f81a6,0xe7a39d15,0x5f28b0c9"
	PRODUCT "JE8086FX" FOURCC Tjpf LIB jeLib DATA jeJucePlugin_BinaryData
	DIRS source/ronaldo/je8086/jeJucePlugin IN "Input" OUT "Out AB" TAIL 0.0
	SURFACE kGmSynthFxAuSurface)
