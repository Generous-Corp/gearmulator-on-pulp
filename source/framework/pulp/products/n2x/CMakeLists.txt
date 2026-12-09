# Native Nodal Metal (N6c): Nodal's processor and editor sources, unchanged, as a Pulp AU v2 instrument
# (aumu Nnmt PImp) and a CLAP instrument through the format adapter. SDK lane only. Built in place and validated by
# path; the build never installs it (auval, the CLAP probe and the A/B run against the build folder's bundles). Its
# editor is Nodal's own, served through the editor-host contract (UI gmPulpEditorUi: the AU v2 contract view factory,
# the CLAP contract GUI).

# macOS: AU, VST3 and CLAP with the editor. Elsewhere: VST3 and CLAP (and LV2 on Linux) without an editor until the
# platform's native surface exists (the editor state still builds, headless).
if(APPLE)
	set(_n2xFormats AU VST3 CLAP)
	set(_n2xUi UI gmPulpEditorUi)
	set(_n2xNeeds Pulp::ausdk gmPulpEditorUi)
elseif(GM_PULP_NATIVE_SURFACE_ENABLED)
	# Linux with GM_PULP_LINUX_EDITOR: the editor over the X11 surface
	set(_n2xFormats VST3 CLAP)
	set(_n2xUi UI gmPulpEditorUi)
	set(_n2xNeeds gmPulpEditorUi)
	set(_n2xHasEditor 1)
else()
	set(_n2xFormats VST3 CLAP)
	set(_n2xUi "")
	set(_n2xNeeds "")
endif()
if(APPLE)
	set(_n2xHasEditor 1)
endif()
set(_n2xMissing "")
foreach(_t gmPulpFormat pulpEditorLib n2xLib n2xJucePlugin_BinaryData ${_n2xNeeds})
	if(NOT TARGET ${_t})
		list(APPEND _n2xMissing ${_t})
	endif()
endforeach()
if(NOT COMMAND pulp_add_plugin OR _n2xMissing)
	message(STATUS "NativeNodalMetal: needs pulp_add_plugin and ${_n2xMissing}; not built")
	return()
endif()

set(GM_N2X_PULP_VERSION "2.2.29")

file(GLOB n2xSources ${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/*.cpp)
list(FILTER n2xSources EXCLUDE REGEX "serverPlugin\\.cpp$")

pulp_add_plugin(NativeNodalMetal
	FORMATS ${_n2xFormats}
	${_n2xUi}
	ACCEPTS_MIDI
	PLUGIN_NAME "NodalRed2x (Pulp)"
	BUNDLE_ID "com.pulp.importer.native-nodal-metal"
	MANUFACTURER "${GM_PULP_VENDOR}"
	VERSION "${GM_N2X_PULP_VERSION}"
	CATEGORY Instrument
	PLUGIN_CODE "Nnmt"
	MANUFACTURER_CODE "PImp"
	SOURCES ${n2xSources} ${CMAKE_CURRENT_LIST_DIR}/n2xPresetKeys.cpp
)

set(_n2xDefines JucePlugin_Name="NodalRed2x" JucePlugin_Manufacturer="The Usual Suspects"
	JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
	Plugin4CC="Tn2x" JucePlugin_Lv2Uri="" GM_N2X_PULP_VERSION="${GM_N2X_PULP_VERSION}"
	GM_PULP_HAS_EDITOR=$<BOOL:${_n2xHasEditor}>)
set(_n2xLibs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore n2xLib n2xJucePlugin_BinaryData)
if(APPLE)
	list(APPEND _n2xLibs "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation" "-framework AppKit")
endif()
foreach(t NativeNodalMetal_Core NativeNodalMetal_AU NativeNodalMetal_VST3 NativeNodalMetal_CLAP)
	if(TARGET ${t})
		target_include_directories(${t} PRIVATE
			"${CMAKE_BINARY_DIR}/source/claudia/n2x/n2xJucePlugin")
		target_compile_definitions(${t} PRIVATE ${_n2xDefines})
		target_link_libraries(${t} PRIVATE ${_n2xLibs})
	endif()
endforeach()
if(GM_PULP_EDITOR_TEST_HOOKS AND TARGET NativeNodalMetal_AU)
	# a test build: the plug-ins export the editor's capture and dump entry points as well (the export list names only the factory
	# and the view factory class otherwise)
	foreach(t NativeNodalMetal_AU NativeNodalMetal_VST3 NativeNodalMetal_CLAP)
		if(TARGET ${t})
			target_link_options(${t} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
		endif()
	endforeach()
else()
	# a build that may ship: neither plug-in carries the test entry points or their names
	foreach(f AU VST3 CLAP)
		if(TARGET NativeNodalMetal_${f})
			string(TOLOWER ${f} _lower)
			# nm -gU (Mach-O) / nm -D --defined-only (ELF): the exported symbols
			if(APPLE)
				set(_nm "nm -gU")
			else()
				set(_nm "nm -D --defined-only")
			endif()
			add_test(NAME pulp_${_lower}_release_lacks_test_hooks
				COMMAND sh -c "f=\"$<TARGET_FILE:NativeNodalMetal_${f}>\"; test -f \"$f\" || exit 2; if ${_nm} \"$f\" | grep -q gmTestEditor || strings -a \"$f\" | grep -q -e gmTestEditor -e GM_PULP_RESIZE_; then echo 'test hooks present'; exit 1; fi; echo 'no test hooks'")
		endif()
	endforeach()
endif()
# ELF: a plug-in is a shared module, which links with undefined symbols allowed; one left unresolved fails only when
# a host loads it. ldd -r lists them, and the test fails on any.
if(UNIX AND NOT APPLE)
	foreach(f VST3 CLAP)
		if(TARGET NativeNodalMetal_${f})
			string(TOLOWER ${f} _lower)
			add_test(NAME pulp_${_lower}_no_unresolved_symbols
				COMMAND sh -c "f=\"$<TARGET_FILE:NativeNodalMetal_${f}>\"; test -f \"$f\" || exit 2; u=$(ldd -r \"$f\" 2>&1 | grep 'undefined symbol'); if [ -n \"$u\" ]; then echo \"$u\" | c++filt; exit 1; fi; echo 'all symbols resolve'")
		endif()
	endforeach()
endif()
# the facts probe: gm_pulp_descriptor_facts_test (cmake/GmDescriptorFactsTest.cmake)
include(${GM_PULP_DIR}/cmake/GmDescriptorFactsTest.cmake)
if(TARGET NativeNodalMetal_CLAP)
	gm_pulp_descriptor_facts_test(pulp_nativenodalmetal_descriptor_facts NativeNodalMetal_CLAP)
endif()
# from the original's surface: A Distortion has two states but is continuous, so Generic
if(COMMAND gm_pulp_au_parameter_traits_test)
	gm_pulp_au_parameter_traits_test(NativeNodalMetal NativeNodalMetalAUFactory Nnmt 269997203:0:0)
endif()
message(STATUS "NativeNodalMetal: ${_n2xFormats} through the format adapter")
