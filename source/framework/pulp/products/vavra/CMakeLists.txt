# Native Vavra Metal: Vavra (microQ)'s processor and editor sources, unchanged, as a Pulp AU v2 instrument
# (aumu Nmqs PImp) through the format adapter. SDK lane only. Built in place and validated by path; the
# build never installs it (auval runs against a per-user copy that is removed afterwards). Its editor is the product's
# own, served through the editor-host contract (UI gmPulpEditorUi, the AU v2 contract view factory).

gm_pulp_product_platform(_vavra)
set(_vavraMissing "")
foreach(_t gmPulpFormat pulpEditorLib mqLib mqJucePlugin_BinaryData ${_vavra_NEEDS})
	if(NOT TARGET ${_t})
		list(APPEND _vavraMissing ${_t})
	endif()
endforeach()
if(NOT COMMAND pulp_add_plugin OR _vavraMissing)
	message(STATUS "NativeVavraMetal: needs pulp_add_plugin and ${_vavraMissing}; not built")
	return()
endif()

set(GM_VAVRA_PULP_VERSION "2.2.29")

file(GLOB vavraSources ${CMAKE_SOURCE_DIR}/source/waldi/microq/mqJucePlugin/*.cpp)
list(FILTER vavraSources EXCLUDE REGEX "serverPlugin\\.cpp$")

pulp_add_plugin(NativeVavraMetal
	FORMATS ${_vavra_FORMATS}
	${_vavra_UI}
	ACCEPTS_MIDI
	PLUGIN_NAME "Vavra (Pulp)"
	BUNDLE_ID "com.pulp.importer.native-vavra-metal"
	MANUFACTURER "${GM_PULP_VENDOR}"
	VERSION "${GM_VAVRA_PULP_VERSION}"
	CATEGORY Instrument
	PLUGIN_CODE "Nmqs"
	MANUFACTURER_CODE "PImp"
	SOURCES ${vavraSources}
)

set(_vavraDefines JucePlugin_Name="Vavra" JucePlugin_Manufacturer="The Usual Suspects"
	JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
	Plugin4CC="Tmqs" JucePlugin_Lv2Uri="" GM_VAVRA_PULP_VERSION="${GM_VAVRA_PULP_VERSION}" ${_vavra_DEFINES})
set(_mqLibs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore mqLib mqJucePlugin_BinaryData ${_vavra_SYSLIBS})
foreach(t NativeVavraMetal_Core NativeVavraMetal_AU NativeVavraMetal_VST3 NativeVavraMetal_CLAP)
	if(TARGET ${t})
		# skins.h: upstream generates it into the product's build folder (buildSkinHeader)
		target_include_directories(${t} PRIVATE "${CMAKE_BINARY_DIR}/source/waldi/microq/mqJucePlugin")
		target_compile_definitions(${t} PRIVATE ${_vavraDefines})
		target_link_libraries(${t} PRIVATE ${_mqLibs})
	endif()
endforeach()
foreach(f AU VST3 CLAP)
	if(NOT TARGET NativeVavraMetal_${f})
		continue()
	endif()
	string(TOLOWER ${f} _f)
	gm_pulp_no_unresolved_symbols(pulp_nativevavrametal_${_f}_no_unresolved_symbols NativeVavraMetal_${f})
	if(f STREQUAL "CLAP" AND COMMAND gm_pulp_descriptor_facts_test)
		gm_pulp_descriptor_facts_test(pulp_nativevavrametal_descriptor_facts NativeVavraMetal_CLAP)
	endif()
	if(GM_PULP_EDITOR_TEST_HOOKS)
		# a test build: the plug-in exports the editor's capture and dump entry points as well
		if(APPLE)
			target_link_options(NativeVavraMetal_${f} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
		endif()
	else()
		# a build that may ship: the plug-in carries neither the test entry points nor their names
		gm_pulp_release_lacks_test_hooks(pulp_nativevavrametal_${_f}_release_lacks_test_hooks NativeVavraMetal_${f})
	endif()
endforeach()
# the editor test over the product's processor and skin (gmEditorTest.mm: create, attach, resize, close, settings)
if(COMMAND gm_pulp_editor_test)
	gm_pulp_editor_test(pulpGmEditorTest_NativeVavraMetal pulp_gm_editor_nativevavrametal
		DATA_NAME Vavra PLUGIN_NAME "Vavra (Pulp)" BUNDLE_ID com.pulp.importer.native-vavra-metal
		SKIN_FILE mqDefault.rml SKIN_SOURCE "${CMAKE_SOURCE_DIR}/source/waldi/microq/mqJucePlugin/skins/mqDefault"
		SOURCES ${vavraSources} LIBS mqLib mqJucePlugin_BinaryData gmRmlPluginCore
		DEFINES ${_vavraDefines})
	if(TARGET pulpGmEditorTest_NativeVavraMetal)
		target_include_directories(pulpGmEditorTest_NativeVavraMetal PRIVATE "${CMAKE_BINARY_DIR}/source/waldi/microq/mqJucePlugin")	# skins.h, as for the AU
	endif()
endif()
# from the original's surface: Ch 1 O1Octave (16..112 in steps of 12) reads -1, 0 and +3 at these AU values, where a
# host value between two steps takes the nearest step from the minimum
if(COMMAND gm_pulp_au_parameter_traits_test)
	gm_pulp_au_parameter_traits_test(NativeVavraMetal NativeVavraMetalAUFactory Nmqs 47208275@0.433070868=-1 47208275@0.55905509=0 47208275@0.937007844=+3)
endif()
message(STATUS "NativeVavraMetal: ${_vavra_FORMATS} through the format adapter")

# VavraFX: the same processor as an effect (aumf Nmqf PImp)
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeVavraFXMetal
	NAME "VavraFX (Pulp)" BUNDLE "com.pulp.importer.native-vavrafx-metal" CODE Nmqf
	UID "0x2e7d94a8,0xb1306c5f,0x58f4a2d0,0xc9e17b63"
	PRODUCT "VavraFX" FOURCC Tmqf LIB mqLib DATA mqJucePlugin_BinaryData
	DIRS source/waldi/microq/mqJucePlugin IN "Input" OUT "Output" TAIL 0.0
	SURFACE kGmSynthFxAuSurface)
