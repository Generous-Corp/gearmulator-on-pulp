# pulpRmlUiNative: Pulp counterparts of the framework-touching juceRmlUi files, for
# the native-renderer lane. No framework, no Pulp view/canvas, no Skia or Dawn.

set(GM_PULP_LODEPNG_DIR ${CMAKE_SOURCE_DIR}/source/3rdparty/RmlUi/Tests/Dependencies/lodepng)

add_library(gmPulpLodepng STATIC ${GM_PULP_LODEPNG_DIR}/lodepng.cpp)
target_include_directories(gmPulpLodepng PUBLIC ${GM_PULP_LODEPNG_DIR})
set_property(TARGET gmPulpLodepng PROPERTY FOLDER "Pulp")

add_library(pulpRmlUiNative STATIC
	pulpImageDecoder.cpp pulpImageDecoder.h
)
if(APPLE)
	target_sources(pulpRmlUiNative PRIVATE pulpSystemInterfaceClipboard.mm rmlHelperPulp.mm)
	target_link_libraries(pulpRmlUiNative PRIVATE "-framework AppKit" z)
else()
	target_sources(pulpRmlUiNative PRIVATE pulpSystemInterfaceHeadless.cpp)
endif()
target_include_directories(pulpRmlUiNative PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(pulpRmlUiNative PUBLIC gmRmlUiCore PRIVATE gmPulpLodepng)
# Test builds only: GM_PULP_RESIZE_HOLD=0 and GM_PULP_RESIZE_WARM=0 turn off the hold and the unseen draw on a skin's
# own size change, to compare the transition with and without them. A build that may ship has no such switch; the
# release_lacks_test_hooks tests check for the names.
if(GM_PULP_EDITOR_TEST_HOOKS)
	target_compile_definitions(pulpRmlUiNative PRIVATE GM_PULP_EDITOR_TEST_HOOKS=1)
endif()
# a document that loads with errors reports them through genericUI::MessageBox (pulpUiLib, defined later)
target_link_libraries(pulpRmlUiNative PUBLIC $<TARGET_NAME_IF_EXISTS:pulpUiLib>)
set_property(TARGET pulpRmlUiNative PROPERTY FOLDER "Pulp")

add_executable(pulpFiniteMathTest pulpFiniteMathTest.cpp)
target_link_libraries(pulpFiniteMathTest PRIVATE baseLib lua)
set_property(TARGET pulpFiniteMathTest PROPERTY FOLDER "Pulp")
add_test(NAME pulp_finite_math COMMAND pulpFiniteMathTest)

add_executable(pulpFrameChangeTrackerTest pulpFrameChangeTrackerTest.cpp)
target_link_libraries(pulpFrameChangeTrackerTest PRIVATE pulpRmlUiNative)
set_property(TARGET pulpFrameChangeTrackerTest PROPERTY FOLDER "Pulp")
add_test(NAME pulp_frame_change_tracker COMMAND pulpFrameChangeTrackerTest)

add_executable(pulpImageDecoderTest pulpImageDecoderTest.cpp)
target_link_libraries(pulpImageDecoderTest PRIVATE pulpRmlUiNative gmPulpLodepng)
set_property(TARGET pulpImageDecoderTest PROPERTY FOLDER "Pulp")

add_test(NAME pulp_image_decoder
	COMMAND pulpImageDecoderTest
		${CMAKE_SOURCE_DIR}/source/claudia/n2x/n2xJucePlugin/skins
		${CMAKE_SOURCE_DIR}/source/waldi/microq/mqJucePlugin/skins
		${CMAKE_SOURCE_DIR}/source/ronaldo/je8086/jeJucePlugin/skins
		${CMAKE_SOURCE_DIR}/source/axel/osirusJucePlugin
		${CMAKE_SOURCE_DIR}/source/axel/osTIrusJucePlugin
		${CMAKE_SOURCE_DIR}/source/framework/juce/jucePluginData)

# The component and the Metal backend over Pulp's native surface, and their tests. Off macOS the component builds with
# no default backend: it loads its document and renders only through a backend a test or tool sets.
set(GM_PULP_METAL_SURFACE OFF)
if(APPLE AND TARGET Pulp::native)
	set(GM_PULP_METAL_SURFACE ON)
endif()
if(TARGET gmPulpNative)
	target_sources(pulpRmlUiNative PRIVATE pulpCanvasSurface.cpp pulpCanvasRaster.h pulpCanvasGraphicsFactory.h
		pulpCanvasHelpers.cpp pulpPopupWindow.cpp pulpSystemFonts.cpp pulpSystemFontsLists.cpp pulpSystemFontsLists.h)
	add_executable(pulpSystemFontsTest pulpSystemFontsTest.cpp pulpSystemFontsLists.cpp)
	target_compile_features(pulpSystemFontsTest PRIVATE cxx_std_20)
	set_property(TARGET pulpSystemFontsTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_system_fonts COMMAND pulpSystemFontsTest)
	# the component (platform-neutral) and its render backends (pulpRenderBackend.h)
	target_sources(pulpRmlUiNative PRIVATE pulpRmlComponent.cpp pulpRenderBackend.h)
	if(GM_PULP_METAL_SURFACE)
		target_sources(pulpRmlUiNative PRIVATE pulpMetalContext.mm pulpMetalContext.h pulpMetalBackend.mm)
	endif()
	# the translation of the surface's pointer, wheel and key events into RmlUi's, for any native surface (Metal, X11)
	if(GM_PULP_METAL_SURFACE OR GM_PULP_NATIVE_SURFACE_ENABLED)
		target_sources(pulpRmlUiNative PRIVATE pulpRmlInput.cpp pulpRmlInput.h)
	endif()

	# the OpenGL 3 backend (offscreen so far): gearmulator's GL3 renderer, compiled in place from juceRmlUi, with RmlUi's
	# glad loader (pulpGl3Loader.h) instead of the original framework's. The context: Pulp's offscreen GlSurface (macOS) or EGL (Linux);
	# on Windows the windowed GlSurface (WGL, Pulp 1.124.0 or later) through createGl3WindowBackend.
	if(APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
		set(_gl3Ok TRUE)
		if(NOT APPLE AND NOT WIN32)
			find_library(GM_PULP_EGL EGL)
			if(NOT GM_PULP_EGL)
				set(_gl3Ok FALSE)
				message(STATUS "pulpRmlUiNative: no libEGL, the GL3 backend is not built")
			endif()
		endif()
		if(_gl3Ok)
			add_library(gmPulpRmlGl3 STATIC
				${CMAKE_SOURCE_DIR}/source/framework/juce/juceRmlUi/RmlUi_Renderer_GL3.cpp
				pulpGl3Loader.cpp pulpGl3Loader.h pulpGl3Backend.cpp pulpGl3Backend.h)
			target_include_directories(gmPulpRmlGl3 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
				PRIVATE ${CMAKE_SOURCE_DIR}/source/3rdparty/RmlUi/Backends)
			target_compile_definitions(gmPulpRmlGl3 PRIVATE RMLUI_GL3_CUSTOM_LOADER="pulpGl3Loader.h")
			target_link_libraries(gmPulpRmlGl3 PUBLIC pulpRmlUiNative gmRmlUiCore gmPulpNative ${CMAKE_DL_LIBS})
			if(APPLE)
				target_link_libraries(gmPulpRmlGl3 PUBLIC "-framework OpenGL")
			elseif(WIN32)
				target_link_libraries(gmPulpRmlGl3 PUBLIC opengl32)
			else()
				target_link_libraries(gmPulpRmlGl3 PUBLIC ${GM_PULP_EGL})
			endif()
			set_property(TARGET gmPulpRmlGl3 PROPERTY FOLDER "Pulp")
			if(WIN32)
				# the window backend's input path on Win32: handler, keyboard focus, cursor, pointer and key delivery
				add_executable(pulpGl3WindowInputTest pulpGl3WindowInputTest.cpp)
				target_link_libraries(pulpGl3WindowInputTest PRIVATE gmPulpRmlGl3 pulpRmlUiNative gmRmlUiCore)
				set_property(TARGET pulpGl3WindowInputTest PROPERTY FOLDER "Pulp")
				add_test(NAME pulp_gl3_window_input COMMAND pulpGl3WindowInputTest)
			endif()
		endif()
	endif()
	# canvas slice: its CanvasGraphics on CanvasRaster when present, else the placeholder
	file(GLOB GM_PULP_CANVAS_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/canvas/*.cpp)
	list(FILTER GM_PULP_CANVAS_SOURCES EXCLUDE REGEX "Test\\.cpp$")
	if(GM_PULP_CANVAS_SOURCES)
		target_sources(pulpRmlUiNative PRIVATE ${GM_PULP_CANVAS_SOURCES})
	else()
		target_sources(pulpRmlUiNative PRIVATE pulpCanvasGraphicsPlaceholder.cpp)
	endif()
	target_link_libraries(pulpRmlUiNative PUBLIC gmRmlUiCore)
	target_link_libraries(pulpRmlUiNative PUBLIC gmPulpNative)
	# gmRmlUiCore's upstream files call back into the Pulp counterparts here (the canvas surface, the popup window,
	# the fallback fonts, the clipboard): a cycle between two static libraries, which ld64 resolves in any order and
	# GNU ld only when the archives repeat. Declared, so CMake repeats them.
	cmake_policy(SET CMP0079 NEW)
	target_link_libraries(gmRmlUiCore INTERFACE pulpRmlUiNative)
endif()

if(GM_PULP_METAL_SURFACE)
	add_executable(pulpMetalContextTest pulpMetalContextTest.mm)
	target_link_libraries(pulpMetalContextTest PRIVATE pulpRmlUiNative gmRmlUiCore rmlui_core)
	set_property(TARGET pulpMetalContextTest PROPERTY FOLDER "Pulp")
	# opens a real window on the host: labelled window, left out of unattended runs (ctest -LE window), run only with the host's owner told
	add_test(NAME pulp_metal_context COMMAND pulpMetalContextTest)
	set_tests_properties(pulp_metal_context PROPERTIES TIMEOUT 120 LABELS "window")
endif()

if(GM_PULP_METAL_SURFACE)
	add_executable(pulpRmlComponentTest pulpRmlComponentTest.mm)
	target_link_libraries(pulpRmlComponentTest PRIVATE pulpRmlUiNative gmRmlUiCore)
	set_property(TARGET pulpRmlComponentTest PROPERTY FOLDER "Pulp")
	# opens a real window on the host: labelled window, left out of unattended runs (ctest -LE window), run only with the host's owner told
	add_test(NAME pulp_rml_component COMMAND pulpRmlComponentTest ${CMAKE_CURRENT_SOURCE_DIR}/fixture
		${CMAKE_SOURCE_DIR}/source/3rdparty/RmlUi/Samples/assets)
	set_tests_properties(pulp_rml_component PROPERTIES TIMEOUT 120 LABELS "window")
endif()

if(GM_PULP_METAL_SURFACE OR WIN32)
	add_executable(pulpRmlInputTest pulpRmlInputTest.cpp)
	target_link_libraries(pulpRmlInputTest PRIVATE pulpRmlUiNative gmRmlUiCore)
	set_property(TARGET pulpRmlInputTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_rml_input COMMAND pulpRmlInputTest)
endif()

# canvas slice: CanvasGraphics on CanvasRaster with plutovg (MIT, built by
# source/3rdparty/lunasvg; the sources are globbed from canvas/ above), its tests,
# and the original build's reference renders they compare against
if(TARGET gmPulpNative)
	# lunasvg's own plutovg target, not a second copy. When the build host has an installed plutovg
	# package (Homebrew puts one in /usr/local), lunasvg links that one instead of building its bundled
	# copy, and an installed package's imported target is not visible outside source/3rdparty; resolving
	# the same package here gives this directory the same library lunasvg uses.
	if(NOT TARGET plutovg::plutovg)
		find_package(plutovg 0.0.4 CONFIG QUIET)
	endif()
	if(NOT TARGET plutovg::plutovg)
		message(FATAL_ERROR "the canvas slice needs plutovg::plutovg from source/3rdparty/lunasvg")
	endif()
	target_link_libraries(pulpRmlUiNative PRIVATE plutovg::plutovg)

	set(GM_PULP_CANVAS_FIXTURE ${CMAKE_CURRENT_SOURCE_DIR}/canvas/fixture)
	set(GM_PULP_CANVAS_OUT ${CMAKE_CURRENT_BINARY_DIR}/canvas)

	add_executable(pulpCanvasGraphicsTest canvas/pulpCanvasGraphicsTest.cpp)
	target_link_libraries(pulpCanvasGraphicsTest PRIVATE pulpRmlUiNative gmRmlUiCore gmPulpLodepng)
	set_property(TARGET pulpCanvasGraphicsTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_canvas_graphics COMMAND pulpCanvasGraphicsTest ${GM_PULP_CANVAS_OUT}/ops)
	set_tests_properties(pulp_canvas_graphics PROPERTIES TIMEOUT 60)

	add_executable(pulpLuaCanvasTest canvas/pulpLuaCanvasTest.cpp)
	target_link_libraries(pulpLuaCanvasTest PRIVATE pulpRmlUiNative gmRmlUiCore gmPulpLodepng)
	set_property(TARGET pulpLuaCanvasTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_lua_canvas
		COMMAND pulpLuaCanvasTest ${GM_PULP_CANVAS_FIXTURE} ${GM_PULP_CANVAS_OUT}/pulp)
	set_tests_properties(pulp_lua_canvas PROPERTIES TIMEOUT 60)

	if(TARGET juceRmlUi)
		add_executable(canvasJuceReference canvas/juceReference/canvasJuceReference.cpp)
		target_link_libraries(canvasJuceReference PRIVATE juceRmlUi)
		target_compile_definitions(canvasJuceReference PRIVATE JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 JUCE_MAC=$<BOOL:${APPLE}>)
		set_property(TARGET canvasJuceReference PROPERTY FOLDER "Pulp")
		add_test(NAME pulp_canvas_juce_reference
			COMMAND canvasJuceReference ${GM_PULP_CANVAS_FIXTURE} ${GM_PULP_CANVAS_OUT}/juce)
		set_tests_properties(pulp_canvas_juce_reference PROPERTIES TIMEOUT 60 FIXTURES_SETUP pulp_canvas_reference)

		# per-operation pixels against the original build's. The original render's own repeat
		# floor is 0 (it is deterministic), so the threshold is an anti-aliasing
		# allowance: at most 1 % of pixels may differ by more than 16 levels. Every
		# operation's 1 px move control reads above it (the smallest, clearRect-clip,
		# at 1.17 %).
		add_test(NAME pulp_canvas_graphics_vs_juce
			COMMAND pulpCanvasGraphicsTest ${GM_PULP_CANVAS_OUT}/ops-vs-juce
				--reference ${GM_PULP_CANVAS_OUT}/juce --max-diff-share 0.01)
		set_tests_properties(pulp_canvas_graphics_vs_juce PROPERTIES TIMEOUT 60 FIXTURES_REQUIRED pulp_canvas_reference)

		# LUA-canvas: the script's pixels against the original build's render of it, with the
		# same anti-aliasing allowance
		add_test(NAME pulp_lua_canvas_vs_juce
			COMMAND pulpLuaCanvasTest ${GM_PULP_CANVAS_FIXTURE} ${GM_PULP_CANVAS_OUT}/lua-vs-juce
				--reference ${GM_PULP_CANVAS_OUT}/juce --max-diff-share 0.01)
		set_tests_properties(pulp_lua_canvas_vs_juce PROPERTIES TIMEOUT 60 FIXTURES_REQUIRED pulp_canvas_reference)

		# EL-canvas runs in pulpRmlComponentTest against fixture/canvas_el_reference.rgba;
		# that file must stay the original build's render of the script
		add_test(NAME pulp_canvas_el_reference_current
			COMMAND ${CMAKE_COMMAND} -E compare_files ${GM_PULP_CANVAS_OUT}/juce/juce.rgba ${CMAKE_CURRENT_SOURCE_DIR}/fixture/canvas_el_reference.rgba)
		set_tests_properties(pulp_canvas_el_reference_current PROPERTIES FIXTURES_REQUIRED pulp_canvas_reference)
	endif()
endif()

# conformance: rows of the skin and Lua conformance spec on this lane. Lua rows run
# on the RmlComponent with RmlUi's Lua plugin over conformance/fixture; SK-1 is a
# static asset-closure check of every registered built-in skin, with its own
# broken-skin control. The two missing references listed with --known are expected
# to fail until the references exist.
if(GM_PULP_METAL_SURFACE)
	set(GM_PULP_CONFORMANCE ${CMAKE_CURRENT_SOURCE_DIR}/conformance)

	add_executable(pulpLuaConformanceTest conformance/pulpLuaConformanceTest.mm)
	target_link_libraries(pulpLuaConformanceTest PRIVATE pulpRmlUiNative gmRmlUiCore)
	set_property(TARGET pulpLuaConformanceTest PROPERTY FOLDER "Pulp")
	# opens a real window on the host: labelled window, left out of unattended runs (ctest -LE window), run only with the host's owner told
	add_test(NAME pulp_conformance_lua COMMAND pulpLuaConformanceTest ${GM_PULP_CONFORMANCE}/fixture)
	# the LUA-doc control's deliberate script errors are document load errors, which raise the "Error loading RMLUI
	# document" dialog as the original build does; headless, the dialog is recorded instead of shown
	set_tests_properties(pulp_conformance_lua PROPERTIES TIMEOUT 120 ENVIRONMENT "GEARMULATOR_HEADLESS_DIALOGS=1" LABELS "window")
endif()

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
	add_test(NAME pulp_conformance_sk1
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/conformance/sk1_closure.py
			--source-root ${CMAKE_SOURCE_DIR}/source
			--out ${CMAKE_CURRENT_BINARY_DIR}/conformance/sk1
			--known folder-open.png --known button_white2_led.png
			--control ${CMAKE_CURRENT_SOURCE_DIR}/conformance/fixture-sk1
			--control-expect absent.rcss --control-expect absent.png --control-expect inline_gone.png
			--control-expect url_gone.png --control-expect undefined_sprite
			--control-expect template:no_such_template)
endif()

# Lua host: the only way the Pulp lane creates RmlInterfaces (createRmlInterfaces), with the Lua
# hardening it applies (B5, B6)
if(TARGET gmPulpNative)
	target_sources(pulpRmlUiNative PRIVATE pulpRmlInterfaces.cpp pulpRmlInterfaces.h pulpLuaHardening.cpp pulpLuaHardening.h)
endif()

if(GM_PULP_METAL_SURFACE)
	add_executable(pulpRmlLoadErrorTest rmlLoadErrorTest.mm)
	target_link_libraries(pulpRmlLoadErrorTest PRIVATE pulpRmlUiNative gmRmlUiCore "-framework AppKit")
	set_property(TARGET pulpRmlLoadErrorTest PROPERTY FOLDER "Pulp")
	add_test(NAME pulp_rml_load_error COMMAND pulpRmlLoadErrorTest ${CMAKE_CURRENT_SOURCE_DIR}/fixture)
endif()
