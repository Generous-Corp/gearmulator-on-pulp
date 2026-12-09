# Native Xenia Metal: Xenia's processor and editor sources (xtJucePlugin), as a Pulp AU v2 instrument
# (aumu Nxen PImp) and a CLAP instrument through the format adapter. SDK lane only. Built in place and validated by
# path; the build never installs it (auval, the CLAP probe and the A/B run against the build folder's bundles). Its
# editor is Xenia's own, served through the editor-host contract (UI gmPulpEditorUi: the AU v2 contract view factory,
# the CLAP contract GUI).

# macOS: AU, VST3 and CLAP with the editor. Elsewhere: VST3 and CLAP (and LV2 on Linux) without an editor until the
# platform's native surface exists (the editor state still builds, headless).
if(APPLE)
	set(_xeniaFormats AU VST3 CLAP)
	set(_xeniaUi UI gmPulpEditorUi)
	set(_xeniaNeeds Pulp::ausdk gmPulpEditorUi)
elseif(GM_PULP_NATIVE_SURFACE_ENABLED)
	# Linux with GM_PULP_LINUX_EDITOR: the editor over the X11 surface
	set(_xeniaFormats VST3 CLAP)
	set(_xeniaUi UI gmPulpEditorUi)
	set(_xeniaNeeds gmPulpEditorUi)
	set(_xeniaHasEditor 1)
else()
	set(_xeniaFormats VST3 CLAP)
	set(_xeniaUi "")
	set(_xeniaNeeds "")
endif()
if(APPLE)
	set(_xeniaHasEditor 1)
endif()
set(_xeniaMissing "")
foreach(_t gmPulpFormat pulpEditorLib xtLib xtJucePlugin_BinaryData ${_xeniaNeeds})
	if(NOT TARGET ${_t})
		list(APPEND _xeniaMissing ${_t})
	endif()
endforeach()
if(NOT COMMAND pulp_add_plugin OR _xeniaMissing)
	message(STATUS "NativeXeniaMetal: needs pulp_add_plugin and ${_xeniaMissing}; not built")
	return()
endif()

set(GM_XENIA_PULP_VERSION "2.2.29")

file(GLOB xeniaSources ${CMAKE_SOURCE_DIR}/source/waldi/xt/xtJucePlugin/*.cpp)
list(FILTER xeniaSources EXCLUDE REGEX "serverPlugin\\.cpp$")

pulp_add_plugin(NativeXeniaMetal
	FORMATS ${_xeniaFormats}
	${_xeniaUi}
	ACCEPTS_MIDI
	PLUGIN_NAME "Xenia (Pulp)"
	BUNDLE_ID "com.pulp.importer.native-xenia-metal"
	MANUFACTURER "${GM_PULP_VENDOR}"
	VERSION "${GM_XENIA_PULP_VERSION}"
	CATEGORY Instrument
	PLUGIN_CODE "Nxen"
	MANUFACTURER_CODE "PImp"
	SOURCES ${xeniaSources}
)

set(_xeniaDefines JucePlugin_Name="Xenia" JucePlugin_Manufacturer="The Usual Suspects"
	JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
	Plugin4CC="Txts" JucePlugin_Lv2Uri="" GM_XENIA_PULP_VERSION="${GM_XENIA_PULP_VERSION}"
	GM_PULP_HAS_EDITOR=$<BOOL:${_xeniaHasEditor}>)
set(_xtLibs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore xtLib xtJucePlugin_BinaryData)
if(APPLE)
	list(APPEND _xtLibs "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit")
endif()
foreach(t NativeXeniaMetal_Core NativeXeniaMetal_AU NativeXeniaMetal_VST3 NativeXeniaMetal_CLAP)
	if(TARGET ${t})
		target_include_directories(${t} PRIVATE
			"${CMAKE_BINARY_DIR}/source/waldi/xt/xtJucePlugin")
		target_compile_definitions(${t} PRIVATE ${_xeniaDefines})
		target_link_libraries(${t} PRIVATE ${_xtLibs})
	endif()
endforeach()
if(GM_PULP_EDITOR_TEST_HOOKS AND TARGET NativeXeniaMetal_AU)
	# a test build: the plug-ins export the editor's capture and dump entry points as well (the export list names only the factory
	# and the view factory class otherwise)
	foreach(t NativeXeniaMetal_AU NativeXeniaMetal_VST3 NativeXeniaMetal_CLAP)
		if(TARGET ${t})
			target_link_options(${t} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
		endif()
	endforeach()
else()
	# a build that may ship: neither plug-in carries the test entry points or their names
	foreach(f AU VST3 CLAP)
		if(TARGET NativeXeniaMetal_${f})
			string(TOLOWER ${f} _lower)
			# nm -gU (Mach-O) / nm -D --defined-only (ELF): the exported symbols
			if(APPLE)
				set(_nm "nm -gU")
			else()
				set(_nm "nm -D --defined-only")
			endif()
			add_test(NAME pulp_${_lower}_release_lacks_test_hooks
				COMMAND sh -c "f=\"$<TARGET_FILE:NativeXeniaMetal_${f}>\"; test -f \"$f\" || exit 2; if ${_nm} \"$f\" | grep -q gmTestEditor || strings -a \"$f\" | grep -q -e gmTestEditor -e GM_PULP_RESIZE_; then echo 'test hooks present'; exit 1; fi; echo 'no test hooks'")
		endif()
	endforeach()
endif()
# ELF: a plug-in is a shared module, which links with undefined symbols allowed; one left unresolved fails only when
# a host loads it. ldd -r lists them, and the test fails on any.
if(UNIX AND NOT APPLE)
	foreach(f VST3 CLAP)
		if(TARGET NativeXeniaMetal_${f})
			string(TOLOWER ${f} _lower)
			add_test(NAME pulp_${_lower}_no_unresolved_symbols
				COMMAND sh -c "f=\"$<TARGET_FILE:NativeXeniaMetal_${f}>\"; test -f \"$f\" || exit 2; u=$(ldd -r \"$f\" 2>&1 | grep 'undefined symbol'); if [ -n \"$u\" ]; then echo \"$u\" | c++filt; exit 1; fi; echo 'all symbols resolve'")
		endif()
	endforeach()
endif()
if(TARGET NativeXeniaMetal_CLAP)
	if(COMMAND gm_pulp_descriptor_facts_test)
		gm_pulp_descriptor_facts_test(pulp_nativexeniametal_descriptor_facts NativeXeniaMetal_CLAP)
	endif()
endif()
message(STATUS "NativeXeniaMetal: ${_xeniaFormats} through the format adapter")

# the wave editor's spectrum (the transform and the graph data behind the frequency and phase graphs), without the editor
if(TARGET xtLib)
	add_executable(pulpXeniaGraphDataTest xeniaGraphDataTest.cpp
		${CMAKE_SOURCE_DIR}/source/waldi/xt/xtJucePlugin/weGraphData.cpp)
	target_include_directories(pulpXeniaGraphDataTest PRIVATE ${CMAKE_SOURCE_DIR}/source/waldi/xt)
	target_link_libraries(pulpXeniaGraphDataTest PRIVATE xtLib)
	set_property(TARGET pulpXeniaGraphDataTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_xenia_graph_data COMMAND pulpXeniaGraphDataTest)
endif()

# XeniaFX: the same processor as an effect (aumf Nxef PImp), as the original's FX build (JucePlugin_IsSynth 0: one stereo input,
# one stereo output), through the effect product function
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeXeniaFXMetal
	NAME "XeniaFX (Pulp)" BUNDLE "com.pulp.importer.native-xeniafx-metal" CODE Nxef
	UID "0x583c1754,0x12dd2ab1,0xf8dfa236,0xfc329d4d"
	PRODUCT "XeniaFX" FOURCC Txtf LIB xtLib DATA xtJucePlugin_BinaryData
	DIRS source/waldi/xt/xtJucePlugin IN "Input" OUT "Output" TAIL 0.0
	SURFACE kGmSynthFxAuSurface)
