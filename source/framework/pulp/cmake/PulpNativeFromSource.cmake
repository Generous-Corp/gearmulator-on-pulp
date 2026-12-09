# gmPulpNative: Pulp's native surface (integrations/pulp-native, MIT).
#
# From the released Pulp SDK recorded in source/framework/pulp/pulp-sdk.version (GM_PULP_SDK_DIR,
# find_package(Pulp COMPONENTS native), Pulp::native). That is the only route: a Pulp source checkout
# (GM_PULP_SOURCE_DIR) is refused. The SDK version, commit and tarball sha are printed at configure time
# and belong in receipts.

set(GM_PULP_SOURCE_DIR "" CACHE PATH "Retired: a Pulp source checkout is refused; use the released SDK in pulp-sdk.version")
set(GM_PULP_SDK_DIR "" CACHE PATH "Installed Pulp SDK (the prefix holding lib/cmake/Pulp) with the native component")

# The retired hand workarounds: refuse them (a released SDK carries what they patched in)
if(GM_PULP_SOURCE_DIR)
	message(FATAL_ERROR "GM_PULP_SOURCE_DIR=${GM_PULP_SOURCE_DIR}: retired. The Pulp lane builds only against the released SDK recorded in source/framework/pulp/pulp-sdk.version; set GM_PULP_SDK_DIR to it and drop GM_PULP_SOURCE_DIR.")
endif()
if(GM_PULP_XML_PROPERTIES_DIR)
	message(FATAL_ERROR "GM_PULP_XML_PROPERTIES_DIR=${GM_PULP_XML_PROPERTIES_DIR}: retired. XmlPropertiesFile comes with the released SDK (source/framework/pulp/pulp-sdk.version); drop the option.")
endif()

# The released SDK the lane builds against, recorded in one place
# every platform reads the same pin file
set(GM_PULP_SDK_PIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../pulp-sdk.version")
get_filename_component(GM_PULP_SDK_PIN_NAME "${GM_PULP_SDK_PIN_FILE}" NAME)
message(STATUS "Pulp SDK pin file: source/framework/pulp/${GM_PULP_SDK_PIN_NAME}")
file(STRINGS "${GM_PULP_SDK_PIN_FILE}" _gmSdkLines REGEX "^[a-z_0-9]+=")
foreach(_l IN LISTS _gmSdkLines)
	string(REGEX MATCH "^([a-z_0-9]+)=(.*)$" _m "${_l}")
	set(GM_PULP_SDK_EXPECTED_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
if(NOT GM_PULP_SDK_EXPECTED_version OR NOT GM_PULP_SDK_EXPECTED_source)
	message(FATAL_ERROR "source/framework/pulp/${GM_PULP_SDK_PIN_NAME}: version= and source= are required")
endif()

# Preferred: the installed SDK's Pulp::native (find_package(Pulp COMPONENTS native)).
if(GM_PULP_SDK_DIR)
	# a released SDK only: its provenance must name the recorded version and commit, a release build, a clean
	# tree; a copied or hand-patched SDK (an overlay) fails here
	if(NOT EXISTS "${GM_PULP_SDK_DIR}/sdk-provenance.json")
		message(FATAL_ERROR "GM_PULP_SDK_DIR=${GM_PULP_SDK_DIR} has no sdk-provenance.json: not a released Pulp SDK")
	endif()
	file(READ "${GM_PULP_SDK_DIR}/sdk-provenance.json" _gmProv)
	string(JSON _gmProvVersion ERROR_VARIABLE _e1 GET "${_gmProv}" sdk_version)
	string(JSON _gmProvSource ERROR_VARIABLE _e2 GET "${_gmProv}" source_git_sha)
	string(JSON _gmProvKind ERROR_VARIABLE _e3 GET "${_gmProv}" kind)
	string(JSON _gmProvDirty ERROR_VARIABLE _e4 GET "${_gmProv}" source_git_dirty)
	if(NOT _gmProvVersion STREQUAL GM_PULP_SDK_EXPECTED_version OR NOT _gmProvSource STREQUAL GM_PULP_SDK_EXPECTED_source
		OR NOT _gmProvKind STREQUAL "release" OR NOT _gmProvDirty STREQUAL "OFF")
		message(FATAL_ERROR "GM_PULP_SDK_DIR=${GM_PULP_SDK_DIR} is Pulp ${_gmProvVersion} (source ${_gmProvSource}, kind ${_gmProvKind}, dirty ${_gmProvDirty}); "
			"this fork builds against the released Pulp ${GM_PULP_SDK_EXPECTED_version} (source ${GM_PULP_SDK_EXPECTED_source}) recorded in source/framework/pulp/${GM_PULP_SDK_PIN_NAME}")
	endif()
	# the files the release's own integrity list covers are as released
	string(JSON _gmIntegrity ERROR_VARIABLE _e5 GET "${_gmProv}" integrity files)
	if(NOT _e5)
		string(JSON _gmN LENGTH "${_gmIntegrity}")
		math(EXPR _gmLast "${_gmN} - 1")
		foreach(_i RANGE ${_gmLast})
			string(JSON _gmFile MEMBER "${_gmIntegrity}" ${_i})
			string(JSON _gmWant GET "${_gmIntegrity}" "${_gmFile}")
			file(SHA256 "${GM_PULP_SDK_DIR}/${_gmFile}" _gmHave)
			if(NOT _gmHave STREQUAL _gmWant)
				message(FATAL_ERROR "GM_PULP_SDK_DIR: ${_gmFile} differs from the released SDK's integrity record: a patched SDK")
			endif()
		endforeach()
	endif()
	# The native surface (Pulp::native) ships for macOS (and Windows from Pulp 1.124.0); the Linux SDK has none yet.
	# Without it the lane still builds: the processor, the formats and an editor with no surface (headless).
	# Linux: the editor over Pulp's X11 GlSurface, on the SDK's Pulp::native (a Linux SDK without it builds headless; OFF
	# builds headless against any SDK)
	option(GM_PULP_LINUX_EDITOR "Linux: build the editor over Pulp's X11 GlSurface (needs an SDK with Pulp::native for Linux)" ON)
	if(APPLE OR (GM_PULP_LINUX_EDITOR AND CMAKE_SYSTEM_NAME STREQUAL "Linux"))
		find_package(Pulp CONFIG QUIET COMPONENTS native PATHS "${GM_PULP_SDK_DIR}" NO_DEFAULT_PATH)
	else()
		find_package(Pulp CONFIG QUIET PATHS "${GM_PULP_SDK_DIR}" NO_DEFAULT_PATH)
	endif()
	if(Pulp_FOUND AND (TARGET Pulp::native OR (NOT APPLE AND TARGET Pulp::format)))
		add_library(gmPulpNative INTERFACE)
		target_compile_features(gmPulpNative INTERFACE cxx_std_20)
		if(TARGET Pulp::native AND (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR GM_PULP_LINUX_EDITOR))
			target_link_libraries(gmPulpNative INTERFACE Pulp::native)
			target_compile_definitions(gmPulpNative INTERFACE GM_PULP_NATIVE_SURFACE=1)
			set(GM_PULP_NATIVE_SURFACE_ENABLED ON)
			if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
				target_link_libraries(gmPulpNative INTERFACE Pulp::format Pulp::platform)
			endif()
		else()
			target_link_libraries(gmPulpNative INTERFACE Pulp::format Pulp::platform)
			target_compile_definitions(gmPulpNative INTERFACE GM_PULP_NATIVE_SURFACE=0)
			message(STATUS "Pulp native surface: this platform's SDK has no Pulp::native; editors build without a surface (headless)")
		endif()
		# The SDK's static Skia needs fontconfig and FreeType. Executables (the test programs) name both, after the SDK
		# libraries that need them; a plug-in names fontconfig below, and the pulp_*_no_unresolved_symbols tests check it.
		if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
			find_library(GM_PULP_FONTCONFIG fontconfig)
			find_library(GM_PULP_FREETYPE freetype)
			foreach(_lib GM_PULP_FONTCONFIG GM_PULP_FREETYPE)
				if(${_lib})
					target_link_libraries(gmPulpNative INTERFACE "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${${_lib}}>")
				endif()
			endforeach()
			# Skia's fontconfig calls stay unresolved in a plug-in unless the plug-in names the library: a host that has not
			# loaded fontconfig itself would fail the first font lookup. Naming it makes the dynamic loader bring it in
			# (--no-as-needed: Ubuntu's default would drop it before the archives that need it are seen). The library goes in one
			# linker option rather than as a separate item: the SDK's own link line already lists it, and CMake removes a repeated
			# library item, which left the flags with nothing between them.
			if(GM_PULP_FONTCONFIG)
				target_link_libraries(gmPulpNative INTERFACE "$<$<NOT:$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>>:-Wl,--no-as-needed,${GM_PULP_FONTCONFIG},--as-needed>")
			endif()
		endif()
		set(_sha "unknown")
		if(EXISTS "${GM_PULP_SDK_DIR}/sdk-provenance.json")
			file(READ "${GM_PULP_SDK_DIR}/sdk-provenance.json" _prov)
			string(JSON _sha ERROR_VARIABLE _err GET "${_prov}" source_git_sha)
		endif()
		message(STATUS "Pulp native surface: Pulp::native from the SDK at ${GM_PULP_SDK_DIR} (Pulp ${Pulp_VERSION}, source ${_sha})")
		message(STATUS "Pulp SDK: released ${GM_PULP_SDK_EXPECTED_version}, source ${GM_PULP_SDK_EXPECTED_source}, tarball ${GM_PULP_SDK_EXPECTED_tarball} sha256 ${GM_PULP_SDK_EXPECTED_tarball_sha256}")
		# MSVC: the SDK's libraries may call an STL entry point (__std_replace_2) that an older installed toolset lacks
		if(MSVC)
			include(CheckCXXSourceCompiles)
			check_cxx_source_compiles("extern \"C\" void __cdecl __std_replace_2(void*, void*, unsigned short, unsigned short) noexcept;\nint main() { unsigned short a[1] = {}; __std_replace_2(a, a, 1, 2); return 0; }" GM_PULP_STL_HAS_REPLACE_2)
			if(NOT GM_PULP_STL_HAS_REPLACE_2)
				message(STATUS "MSVC STL lacks __std_replace_2 (older toolset than the SDK's): linking the compat definition")
				add_library(gmPulpMsvcStlCompat STATIC ${CMAKE_CURRENT_LIST_DIR}/msvcStlCompat.cpp)
				set_property(TARGET gmPulpMsvcStlCompat PROPERTY FOLDER "Pulp")
				target_link_libraries(gmPulpNative INTERFACE gmPulpMsvcStlCompat)
			endif()
		endif()
		# Pulp's MIDI system (hardware ports for pluginLib::MidiPorts); only the SDK route has it
		if(TARGET Pulp::midi)
			add_library(gmPulpMidi INTERFACE)
			target_link_libraries(gmPulpMidi INTERFACE Pulp::midi)
		endif()
		return()
	endif()
	message(FATAL_ERROR "GM_PULP_SDK_DIR=${GM_PULP_SDK_DIR} has no Pulp SDK with the native component (or, off macOS, Pulp::format)")
endif()

message(STATUS "Pulp native surface: GM_PULP_SDK_DIR not set, the native lane is not built (released SDK: source/framework/pulp/pulp-sdk.version)")
