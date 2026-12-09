# A Virus product (Osirus, OsTIrus) as a Pulp AU v2 instrument through the format adapter: virusJucePlugin and the
# product's processor sources, unchanged (the framework halves left out, the Pulp half of the menu seam added). SDK lane
# only; the caller's folder holds its au_v2_entry.cpp (the SDK's convention). Built in place and validated by path, never
# installed. Its editor is the product's own, served through the editor-host contract (UI gmPulpEditorUi, the AU v2
# contract view factory), with the editor test (gm_pulp_editor_test) over the product's skin.
#   gm_pulp_virus_au(<target> <plugin name> <subtype> <product dir> <binary data> <original 4CC> <original name> <bundle suffix>
#       <skin folder> <skin file>)
set(GM_VIRUS_PULP_VERSION "2.2.29")

function(gm_pulp_virus_au _target _pluginName _code _productDir _data _fourcc _productName _bundleSuffix _skinFolder _skinFile)
	gm_pulp_product_platform(_v)
	set(_missing "")
	foreach(_t gmPulpFormat pulpEditorLib virusLib ${_data} ${_v_NEEDS})
		if(NOT TARGET ${_t})
			list(APPEND _missing ${_t})
		endif()
	endforeach()
	if(NOT COMMAND pulp_add_plugin OR _missing)
		message(STATUS "${_target}: needs pulp_add_plugin and ${_missing}; not built")
		return()
	endif()

	file(GLOB virusSources ${CMAKE_SOURCE_DIR}/source/axel/virusJucePlugin/*.cpp)
	list(FILTER virusSources EXCLUDE REGEX "Juce\\.cpp$")
	file(GLOB productSources ${CMAKE_SOURCE_DIR}/${_productDir}/*.cpp)
	list(FILTER productSources EXCLUDE REGEX "serverPlugin\\.cpp$")

	pulp_add_plugin(${_target}
		FORMATS ${_v_FORMATS}
		${_v_UI}
		ACCEPTS_MIDI
		PLUGIN_NAME "${_pluginName}"
		BUNDLE_ID "com.pulp.importer.${_bundleSuffix}"
		MANUFACTURER "${GM_PULP_VENDOR}"
		VERSION "${GM_VIRUS_PULP_VERSION}"
		CATEGORY Instrument
		PLUGIN_CODE "${_code}"
		MANUFACTURER_CODE "PImp"
		SOURCES ${virusSources} ${GM_PULP_DIR}/products/virus/partsPulp.cpp ${productSources}
	)

	set(defines JucePlugin_Name="${_productName}" JucePlugin_Manufacturer="The Usual Suspects"
		JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1 JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0
		Plugin4CC="${_fourcc}" JucePlugin_Lv2Uri="" GM_VIRUS_AU_NAME="${_pluginName}" GM_VIRUS_PULP_VERSION="${GM_VIRUS_PULP_VERSION}" GM_VIRUS_AU_BUNDLE="com.pulp.importer.${_bundleSuffix}" ${_v_DEFINES})
	set(libs gmPulpFormat pulpEditorLib gmRmlPluginCore pulpRmlUiNative gmRmlUiCore virusLib ${_data} ${_v_SYSLIBS})
	foreach(t ${_target}_Core ${_target}_AU ${_target}_VST3 ${_target}_CLAP)
		if(TARGET ${t})
			target_compile_definitions(${t} PRIVATE ${defines})
			target_link_libraries(${t} PRIVATE ${libs})
			target_include_directories(${t} PRIVATE ${CMAKE_SOURCE_DIR}/source/axel
				"${CMAKE_BINARY_DIR}/${_productDir}")	# skins.h: upstream generates it into the product's build folder (buildSkinHeader)
		endif()
	endforeach()
	string(TOLOWER ${_target} _lowerTarget)
	foreach(f AU VST3 CLAP)
		if(NOT TARGET ${_target}_${f})
			continue()
		endif()
		string(TOLOWER ${f} _f)
		gm_pulp_no_unresolved_symbols(pulp_${_lowerTarget}_${_f}_no_unresolved_symbols ${_target}_${f})
		if(f STREQUAL "CLAP" AND COMMAND gm_pulp_descriptor_facts_test)
			gm_pulp_descriptor_facts_test(pulp_${_lowerTarget}_descriptor_facts ${_target}_CLAP)
		endif()
		if(GM_PULP_EDITOR_TEST_HOOKS)
			# a test build: the plug-in exports the editor's capture and dump entry points as well
			if(APPLE)
				target_link_options(${_target}_${f} PRIVATE "LINKER:-exported_symbol,_gmTestEditorCapture" "LINKER:-exported_symbol,_gmTestEditorDump")
			endif()
		else()
			# a build that may ship: the plug-in carries neither the test entry points nor their names
			gm_pulp_release_lacks_test_hooks(pulp_${_lowerTarget}_${_f}_release_lacks_test_hooks ${_target}_${f})
		endif()
	endforeach()
	# the editor test over the product's processor and skin (gmEditorTest.mm: create, attach, resize, close, settings)
	if(COMMAND gm_pulp_editor_test AND TARGET gmPulpEditorUi)
		string(TOLOWER ${_target} _lower)
		gm_pulp_editor_test(pulpGmEditorTest_${_target} pulp_gm_editor_${_lower}
			DATA_NAME ${_productName} PLUGIN_NAME "${_pluginName}" BUNDLE_ID com.pulp.importer.${_bundleSuffix}
			SKIN_FILE ${_skinFile} SKIN_SOURCE "${CMAKE_SOURCE_DIR}/${_productDir}/${_skinFolder}"
			SOURCES ${virusSources} ${GM_PULP_DIR}/products/virus/partsPulp.cpp ${productSources}
			LIBS virusLib ${_data} gmRmlPluginCore
			DEFINES ${defines})
		target_include_directories(pulpGmEditorTest_${_target} PRIVATE ${CMAKE_SOURCE_DIR}/source/axel
			"${CMAKE_BINARY_DIR}/${_productDir}")	# skins.h, as for the AU
	endif()
	message(STATUS "${_target}: ${_v_FORMATS} through the format adapter")
endfunction()
