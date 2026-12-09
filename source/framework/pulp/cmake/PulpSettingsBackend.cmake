# The Pulp lane's settings file backend: pulp::state::XmlPropertiesFile from the released SDK's Pulp::state.
# gm_pulp_settings_backend() defines gmPulpXmlProperties (an INTERFACE target over Pulp::state carrying
# GM_PULP_HAS_XML_PROPERTIES=1) and prints the backend it chose, so a receipt can name it. Every Pulp-lane build
# uses a released SDK, so an SDK without XmlPropertiesFile fails configure: there is no settings-in-memory fallback.

function(gm_pulp_settings_backend)
	set(header "")
	if(TARGET Pulp::state)
		get_target_property(includes Pulp::state INTERFACE_INCLUDE_DIRECTORIES)
		foreach(d IN LISTS includes)
			if(NOT header AND EXISTS "${d}/pulp/state/xml_properties_file.hpp")
				set(header "${d}/pulp/state/xml_properties_file.hpp")
			endif()
		endforeach()
	endif()
	if(NOT header)
		message(FATAL_ERROR "SETTINGS_BACKEND_MISSING pulpEditorLib: the Pulp SDK (${GM_PULP_SDK_DIR}) has no XmlPropertiesFile: Pulp::state "
			"must provide pulp/state/xml_properties_file.hpp. Use the released SDK recorded in "
			"source/framework/pulp/pulp-sdk.version.")
	endif()
	add_library(gmPulpXmlProperties INTERFACE)
	target_link_libraries(gmPulpXmlProperties INTERFACE Pulp::state)
	target_compile_definitions(gmPulpXmlProperties INTERFACE GM_PULP_HAS_XML_PROPERTIES=1)
	message(STATUS "pulpEditorLib: settings backend: XmlPropertiesFile from Pulp::state (SDK ${GM_PULP_SDK_EXPECTED_version}, ${header})")
endfunction()
