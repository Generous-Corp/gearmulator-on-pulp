cmake_minimum_required(VERSION 3.24)
project(NativeNodalAdapterProof LANGUAGES CXX)

enable_testing()

find_package(Pulp CONFIG REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Fork layout: this directory is source/claudia/n2x/n2xPulpPlugin of
# gearmulator-pulp; the shared Pulp glue is under source/framework/pulp and the
# product tools under tools/pulp.
get_filename_component(NODAL_FORK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
# This project signs, audits and installs through the fork's host tools (tools/pulp: compliance, n2x-libs, the content
# installer); a tree without them cannot configure it. The product build is source/framework/pulp/products/n2x.
if(NOT EXISTS "${NODAL_FORK_ROOT}/tools/pulp")
  message(FATAL_ERROR "This Nodal project needs the fork's tools/pulp (signing, audits, core libraries); build the "
    "product through the top-level build instead (source/framework/pulp/products/n2x).")
endif()
set(NODAL_PULP_FRAMEWORK_DIR "${NODAL_FORK_ROOT}/source/framework/pulp")
set(NODAL_RML_RUNTIME_DIR "${NODAL_PULP_FRAMEWORK_DIR}/pulpRmlUi")
set(NODAL_PM_UI_DIR "${NODAL_PULP_FRAMEWORK_DIR}/pulpPatchManagerUi")
# Headers the adapter reached through its pulp_patchmanager_ui/ subfolder (header-only uses).
include_directories("${NODAL_PM_UI_DIR}")
set(NODAL_COMPLIANCE_DIR "${NODAL_FORK_ROOT}/tools/pulp/compliance")
find_library(NODAL_FREETYPE_DYLIB freetype
  PATHS /opt/homebrew/lib /usr/local/lib)
find_library(NODAL_LIBPNG_DYLIB png16
  PATHS /opt/homebrew/opt/libpng/lib /opt/homebrew/lib /usr/local/lib)

# The RmlUi font dependencies are rewritten to @loader_path install names in a
# staging directory OUTSIDE every bundle. Configure must never write into a
# built bundle: that changes signed bytes and leaves a signed-but-invalid
# component until the AU target happens to rebuild. The staged copies change
# only when their content changes (each is prepared in .incoming and copied
# with copy_if_different), so a reconfigure does not relink consumers. The AU
# copies them into its bundle in a PRE_LINK step below, which runs before the
# SDK's POST_BUILD relocatability validation and before signing.
if(APPLE AND NODAL_FREETYPE_DYLIB AND TARGET Freetype::Freetype)
  set(_nodal_runtime_stage "${CMAKE_BINARY_DIR}/nodal-runtime")
  set(_nodal_runtime_incoming "${_nodal_runtime_stage}/.incoming")
  file(MAKE_DIRECTORY "${_nodal_runtime_incoming}")
  set(_nodal_staged_freetype "${_nodal_runtime_stage}/libfreetype.6.dylib")
  set(_nodal_incoming_freetype "${_nodal_runtime_incoming}/libfreetype.6.dylib")
  execute_process(COMMAND ${CMAKE_COMMAND} -E copy
                  "${NODAL_FREETYPE_DYLIB}" "${_nodal_incoming_freetype}")
  execute_process(COMMAND install_name_tool -id "@loader_path/libfreetype.6.dylib"
                  "${_nodal_incoming_freetype}")
  set(_nodal_staged_libpng "")
  if(NODAL_LIBPNG_DYLIB)
    set(_nodal_staged_libpng "${_nodal_runtime_stage}/libpng16.16.dylib")
    set(_nodal_incoming_libpng "${_nodal_runtime_incoming}/libpng16.16.dylib")
    execute_process(COMMAND ${CMAKE_COMMAND} -E copy
                    "${NODAL_LIBPNG_DYLIB}" "${_nodal_incoming_libpng}")
    execute_process(COMMAND install_name_tool -id "@loader_path/libpng16.16.dylib"
                    "${_nodal_incoming_libpng}")
    execute_process(COMMAND install_name_tool -change "${NODAL_LIBPNG_DYLIB}"
                    "@loader_path/libpng16.16.dylib" "${_nodal_incoming_freetype}")
    execute_process(COMMAND install_name_tool -change "/opt/homebrew/opt/libpng/lib/libpng16.16.dylib"
                    "@loader_path/libpng16.16.dylib" "${_nodal_incoming_freetype}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_nodal_incoming_libpng}" "${_nodal_staged_libpng}")
  endif()
  execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_nodal_incoming_freetype}" "${_nodal_staged_freetype}")
  set_target_properties(Freetype::Freetype PROPERTIES
    IMPORTED_LOCATION "${_nodal_staged_freetype}"
    IMPORTED_LOCATION_RELEASE "${_nodal_staged_freetype}")
  # The staged FreeType's install name is @loader_path/libfreetype.6.dylib, and
  # the test executables sit in the build root, so place the staged copies
  # there: a plain ctest then needs no DYLD_* variable at all.
  set(_nodal_test_runtime_files "${_nodal_staged_freetype}")
  if(_nodal_staged_libpng)
    list(APPEND _nodal_test_runtime_files "${_nodal_staged_libpng}")
  endif()
  set(_nodal_test_runtime_commands)
  foreach(_nodal_runtime_file IN LISTS _nodal_test_runtime_files)
    get_filename_component(_nodal_runtime_name "${_nodal_runtime_file}" NAME)
    # install_name_tool invalidated the dylib's signature; macOS kills a
    # process that loads an invalid one, so seal the test copy ad hoc.
    list(APPEND _nodal_test_runtime_commands
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_nodal_runtime_file}"
              "${CMAKE_BINARY_DIR}"
      COMMAND codesign --force --sign - "${CMAKE_BINARY_DIR}/${_nodal_runtime_name}")
  endforeach()
  add_custom_target(nodal_test_runtime ALL ${_nodal_test_runtime_commands}
    COMMENT "Placing staged FreeType/libpng beside the test executables")
endif()

add_custom_target(nodal_ui_manifest_check ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_manifest.py --check
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  COMMENT "Checking declarative Nodal UI manifest generation")
add_custom_target(nodal_performance_manifest_check ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_performance_manifest.py --check
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  COMMENT "Checking declarative Nodal performance manifest generation")

# The plug-in builds against the gearmulator tree it lives in. N2X_ROOT may
# still name another checkout (an A/B against a pinned tree); N2X_BUILD names
# the build of that tree's core libraries (tools/pulp/n2x-libs).
set(N2X_ROOT "${NODAL_FORK_ROOT}" CACHE PATH "Gearmulator tree whose core this plug-in links")
set(N2X_BUILD "" CACHE PATH "Build directory of N2X_ROOT's core libraries")
set(NODAL_ROM "" CACHE FILEPATH
  "Operator-supplied 512 KiB Nord ROM. Used only as PULP_NODAL_ROM in test environments; never bundled unless NODAL_DEV_EMBED_ROM is ON")
# Test-only environment hooks (nodal_test_hooks.hpp): a polling-worker
# control, self-test logging, receipt files. OFF builds compile none of them
# and contain none of their names; package_audit.py rejects a bundle that
# does. Turn ON only in a test build that is never installed or packaged.
option(NODAL_TEST_HOOKS
  "TEST BUILDS ONLY: compile test-only environment hooks into the plug-ins" OFF)
if(NODAL_TEST_HOOKS)
  add_compile_definitions(NODAL_TEST_HOOKS=1)
endif()
option(NODAL_DEV_EMBED_ROM
  "LOCAL DEVELOPMENT ONLY: copy NODAL_ROM into the built bundles. Never enable for a release or packaged build" OFF)
if(NODAL_DEV_EMBED_ROM)
  if(NOT NODAL_ROM)
    message(FATAL_ERROR "NODAL_DEV_EMBED_ROM needs NODAL_ROM")
  endif()
  message(WARNING "NODAL_DEV_EMBED_ROM=ON: the ROM is copied into the bundles. They are for local use only; the sign and seal steps refuse a ROM unless the identity is ad hoc (-).")
endif()
set(NODAL_ROM_SIGN_ARGS)
if(NODAL_DEV_EMBED_ROM)
  list(APPEND NODAL_ROM_SIGN_ARGS --allow-dev-rom)
endif()
# Refuse stale checked-in source metadata when the authorized upstream changes.
set(NODAL_PARAMETER_SOURCE "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/parameterDescriptions_n2x.json")
add_custom_target(nodal_parameter_metadata_check ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_nodal_parameter_text.py
          "${NODAL_PARAMETER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/nodal_parameter_text.hpp" --check
  COMMENT "Checking source-derived Nodal parameter metadata")
add_test(NAME native_nodal_parameter_metadata_current
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_nodal_parameter_text.py
          "${NODAL_PARAMETER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/nodal_parameter_text.hpp" --check)
add_custom_target(nodal_host_surface_check ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_nodal_host_surface.py
          "${NODAL_PARAMETER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/nodal_host_surface.hpp" --check
  COMMENT "Checking source-derived Nodal host parameter surface")
add_test(NAME native_nodal_host_surface_current
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_nodal_host_surface.py
          "${NODAL_PARAMETER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/nodal_host_surface.hpp" --check)
add_test(NAME native_nodal_parameter_metadata_generation
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_parameter_metadata_generation.py)

# Development builds remain self-contained with an ad-hoc signature by
# default.  Release/host validation builds must provide a real Developer ID
# identity; this avoids silently producing the ad-hoc bundles that macOS hosts
# can reject while scanning nested dylibs.
set(NODAL_SIGN_IDENTITY "-" CACHE STRING
  "codesign identity hash for Nodal AU/CLAP bundles (use '-' only for local development)")
set(NODAL_SIGN_HELPER "${NODAL_COMPLIANCE_DIR}/sign_macos_bundle.py")
set(NODAL_BUILD_INFO_GEARMULATOR "${CMAKE_CURRENT_SOURCE_DIR}/nodal_build_info_gearmulator.py")
set(NODAL_SKIN_DIR "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/skins/n2xTrancy")
set(NODAL_RML_SHARED_DIR "${N2X_ROOT}/source/framework/juce/jucePluginData")
set(NODAL_RML_SHARED_FILES
  "tus_colorpicker.rml" "tus_patchmanager.rml"
  "tus_colorpicker.rcss" "tus_default.rcss" "tus_juceskin.rcss" "tus_patchmanager.rcss"
  "Roboto-VariableFont_wdth_wght.ttf" "Roboto-Italic-VariableFont_wdth_wght.ttf"
  "pm-add.png" "pm-add-folder.png" "pm-dot.png")
# Images tus_default.rcss references by name (menu check mark, submenu and tree
# arrows, combo arrow, link and lock glyphs). Each must ship beside the rcss or
# the decorator silently draws nothing.
set(NODAL_RML_DEFAULT_ICONS
  check.png chevron_right.png arrow_drop_down.png arrow_down.png arrow_right.png
  link.png lock.png)
# The original's Settings window: its templates and style sheets, unchanged
# (the shell and pages are nodal_settings.cpp). They ship beside the skin like
# the icons above.
set(NODAL_RML_SETTINGS_FILES
  tus_settings.rml tus_settings.rcss
  tus_settings_skin.rml tus_settings_skin.rcss
  tus_settings_gui.rml tus_settings_gui.rcss
  tus_settings_midi.rml tus_settings_midi.rcss
  tus_settings_midilearn.rml tus_settings_midilearn.rcss
  tus_settings_dspaudio.rml tus_settings_dspaudio.rcss
  tus_settings_dspbridge.rml tus_settings_dspbridge.rcss)
set(NODAL_ICON_EXTRA_ARGS)
set(NODAL_ICON_DEPENDS)
foreach(_icon IN LISTS NODAL_RML_DEFAULT_ICONS NODAL_RML_SETTINGS_FILES)
  list(APPEND NODAL_ICON_EXTRA_ARGS --extra "${NODAL_RML_SHARED_DIR}/${_icon}")
  list(APPEND NODAL_ICON_DEPENDS "${NODAL_RML_SHARED_DIR}/${_icon}")
endforeach()
foreach(_format IN ITEMS CLAP AU)
  set(NODAL_ICON_COPY_${_format})
  foreach(_icon IN LISTS NODAL_RML_DEFAULT_ICONS NODAL_RML_SETTINGS_FILES)
    list(APPEND NODAL_ICON_COPY_${_format}
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/${_icon}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_${_format}>/../Resources/rml/${_icon}")
  endforeach()
endforeach()
set(NODAL_SKIN_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_skin_svg.hpp")
add_custom_command(OUTPUT "${NODAL_SKIN_HEADER}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_skin_svg.py
          --skin-dir "${NODAL_SKIN_DIR}" --output "${NODAL_SKIN_HEADER}"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_skin_svg.py
          "${NODAL_SKIN_DIR}/background.png" "${NODAL_SKIN_DIR}/panel_1_main.png"
  COMMENT "Embedding authorized Nodal main skin assets into native SVG")
add_custom_target(nodal_skin_svg ALL DEPENDS "${NODAL_SKIN_HEADER}")
set(NODAL_KNOB_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_knob_sprite.hpp")
add_custom_command(OUTPUT "${NODAL_KNOB_HEADER}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_knob_sprite.py
          --input "${CMAKE_CURRENT_SOURCE_DIR}/assets/knob_big_atlas.png" --output "${NODAL_KNOB_HEADER}"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_knob_sprite.py
          "${CMAKE_CURRENT_SOURCE_DIR}/assets/knob_big_atlas.png"
  COMMENT "Embedding authorized Nodal knob sprite into native control")
add_custom_target(nodal_knob_sprite ALL DEPENDS "${NODAL_KNOB_HEADER}")
set(NODAL_BUTTON_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_button_sprite.hpp")
add_custom_command(OUTPUT "${NODAL_BUTTON_HEADER}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_button_sprite.py
          --input "${NODAL_SKIN_DIR}/button_round.png" --output "${NODAL_BUTTON_HEADER}"
          --black "${NODAL_SKIN_DIR}/button_black.png"
          --red "${NODAL_SKIN_DIR}/button_red.png"
          --panic "${NODAL_SKIN_DIR}/button_panic.png"
          --part-a "${NODAL_SKIN_DIR}/button_a.png"
          --part-b "${NODAL_SKIN_DIR}/button_b.png"
          --part-c "${NODAL_SKIN_DIR}/button_c.png"
          --part-d "${NODAL_SKIN_DIR}/button_d.png"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_button_sprite.py
          "${NODAL_SKIN_DIR}/button_round.png" "${NODAL_SKIN_DIR}/button_black.png"
          "${NODAL_SKIN_DIR}/button_red.png" "${NODAL_SKIN_DIR}/button_panic.png"
          "${NODAL_SKIN_DIR}/button_a.png" "${NODAL_SKIN_DIR}/button_b.png"
          "${NODAL_SKIN_DIR}/button_c.png" "${NODAL_SKIN_DIR}/button_d.png"
  COMMENT "Embedding authorized Nodal toggle sprite into native control")
add_custom_target(nodal_button_sprite ALL DEPENDS "${NODAL_BUTTON_HEADER}")
set(NODAL_PANEL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_panel_sprites.hpp")
add_custom_command(OUTPUT "${NODAL_PANEL_HEADER}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_panel_sprites.py
          --lfo2 "${NODAL_SKIN_DIR}/panel_1_main_lfo2.png"
          --arp "${NODAL_SKIN_DIR}/panel_1_main_arpeggiator.png"
          --arp-hold "${NODAL_SKIN_DIR}/arp_hold.png"
          --output "${NODAL_PANEL_HEADER}"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_panel_sprites.py
          "${NODAL_SKIN_DIR}/panel_1_main_lfo2.png"
          "${NODAL_SKIN_DIR}/panel_1_main_arpeggiator.png" "${NODAL_SKIN_DIR}/arp_hold.png"
  COMMENT "Embedding authorized Nodal conditional LFO2 panels")
add_custom_target(nodal_panel_sprites ALL DEPENDS "${NODAL_PANEL_HEADER}")
set(NODAL_PAGE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_page_assets.hpp")
add_custom_command(OUTPUT "${NODAL_PAGE_HEADER}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_page_assets.py
          --main-panel "${NODAL_SKIN_DIR}/panel_1_main.png"
          --browser-panel "${NODAL_SKIN_DIR}/panel_2_browser.png"
          --perf-panel "${NODAL_SKIN_DIR}/panel_3_perf.png"
          --main-tab "${NODAL_SKIN_DIR}/button_main.png"
          --browser-tab "${NODAL_SKIN_DIR}/button_browser.png"
          --perf-tab "${NODAL_SKIN_DIR}/button_perf.png"
          --h-slider "${NODAL_SKIN_DIR}/h_slider.png"
          --output "${NODAL_PAGE_HEADER}"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_page_assets.py
          "${NODAL_SKIN_DIR}/panel_1_main.png" "${NODAL_SKIN_DIR}/panel_2_browser.png"
          "${NODAL_SKIN_DIR}/panel_3_perf.png" "${NODAL_SKIN_DIR}/button_main.png"
          "${NODAL_SKIN_DIR}/button_browser.png" "${NODAL_SKIN_DIR}/button_perf.png"
          "${NODAL_SKIN_DIR}/h_slider.png"
  COMMENT "Embedding authorized Nodal page and tab assets")
add_custom_target(nodal_page_assets ALL DEPENDS "${NODAL_PAGE_HEADER}")
if(NOT N2X_ROOT OR NOT N2X_BUILD)
  message(FATAL_ERROR "Set N2X_ROOT and N2X_BUILD to an authorized Gearmulator build")
endif()
# The CPU emulators are submodules of the checkout; a fresh clone has them empty.
# Initialize only these submodules:
#   git submodule update --init source/cpu/dsp56300 source/cpu/mc68k
#   git -C source/cpu/dsp56300 submodule update --init source/asmjit
foreach(_nodal_submodule_file
    "source/cpu/dsp56300/source/dsp56kEmu/dsp.h"
    "source/cpu/dsp56300/source/asmjit/CMakeLists.txt"
    "source/cpu/mc68k/CMakeLists.txt")
  if(NOT EXISTS "${N2X_ROOT}/${_nodal_submodule_file}")
    message(FATAL_ERROR
      "N2X_ROOT (${N2X_ROOT}) lacks ${_nodal_submodule_file}: its CPU emulator submodules are not "
      "initialized. Run in N2X_ROOT: git submodule update --init source/cpu/dsp56300 source/cpu/mc68k "
      "&& git -C source/cpu/dsp56300 submodule update --init source/asmjit "
      "(initialize only these submodules). See NODAL_RMLUI_RELEASE_WORKFLOW.md.")
  endif()
endforeach()
file(STRINGS "${N2X_ROOT}/CMakeLists.txt" NODAL_SOURCE_VERSION_LINES
  REGEX "^project\\(gearmulator VERSION [0-9]+\\.[0-9]+\\.[0-9]+\\)$")
list(LENGTH NODAL_SOURCE_VERSION_LINES NODAL_SOURCE_VERSION_COUNT)
if(NOT NODAL_SOURCE_VERSION_COUNT EQUAL 1)
  message(FATAL_ERROR "Expected one Gearmulator project version in ${N2X_ROOT}/CMakeLists.txt")
endif()
string(REGEX REPLACE "^project\\(gearmulator VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)\\)$"
  "\\1" NODAL_PRODUCT_VERSION "${NODAL_SOURCE_VERSION_LINES}")
configure_file(nodal_product_version.hpp.in
  "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_product_version.hpp" @ONLY)

set(N2X_INC
  "${N2X_ROOT}/source/claudia"
  "${N2X_ROOT}/source/claudia/n2x"
  "${N2X_ROOT}/source/framework"
  "${N2X_ROOT}/source/framework/baseLib"
  "${N2X_ROOT}/source/framework/synthLib"
  "${N2X_ROOT}/source/cpu/dsp56300/source"
  "${N2X_ROOT}/source/cpu"
  "${N2X_ROOT}/source/cpu/mc68k"
  "${N2X_ROOT}/source/cpu/dsp56300/source/dsp56kBase"
  "${N2X_ROOT}/source/cpu/dsp56300/source/dsp56kEmu"
  "${N2X_ROOT}/source/cpu/dsp56300/source/asmjit/src"
)
# Gearmulator's normal superbuild places artifacts below gearmulator-build/;
# The framework-free core-only configuration writes directly below the build root.
# Accept both layouts so the native lane can be rebuilt from source without
# pulling the original frontend targets into the plugin build.
if(EXISTS "${N2X_BUILD}/gearmulator-build/source/claudia/n2x/n2xLib/libn2xLib.a")
  set(N2X_LIB "${N2X_BUILD}/gearmulator-build/source")
elseif(EXISTS "${N2X_BUILD}/source/claudia/n2x/n2xLib/libn2xLib.a")
  set(N2X_LIB "${N2X_BUILD}/source")
else()
  message(FATAL_ERROR "No Gearmulator core libraries found under ${N2X_BUILD}")
endif()

# baseLib: from source when the checkout carries the patches the patch database
# needs (its filesystem.cpp grew helpers the prebuilt archive lacks; mixing the
# two would link two copies of the same functions), the prebuilt archive otherwise.
if(EXISTS "${N2X_ROOT}/source/framework/baseLib/json.h")
  set(NODAL_BASELIB nodal_patchdb_baselib)
else()
  set(NODAL_BASELIB "${N2X_LIB}/framework/baseLib/libbaseLib.a")
endif()

add_executable(native_nodal_adapter_probe native_nodal_adapter_probe.cpp)
find_package(Threads REQUIRED)
if(APPLE)
  add_executable(native_nodal_au_audio_probe test_au_audio_probe.cpp)
  target_compile_features(native_nodal_au_audio_probe PRIVATE cxx_std_17)
  target_link_libraries(native_nodal_au_audio_probe PRIVATE
    "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation"
    ${CMAKE_DL_LIBS})
  # Times a Main/Browser/Performance tab click to the settled new page in
  # any AU that uses the Usual Suspects layout, so the original plug-in and
  # the port are measured by the same instrument.
  add_executable(nodal_page_switch_probe page_switch_probe.mm)
  target_compile_features(nodal_page_switch_probe PRIVATE cxx_std_20)
  set_property(TARGET nodal_page_switch_probe PROPERTY OBJCXX_STANDARD 20)
  target_link_libraries(nodal_page_switch_probe PRIVATE
    "-framework AudioToolbox" "-framework AudioUnit" "-framework Cocoa"
    "-framework CoreAudio" "-framework CoreFoundation" "-framework ImageIO" ${CMAKE_DL_LIBS})
  add_executable(native_nodal_au_param_surface_probe test_au_param_surface_probe.cpp)
  target_compile_features(native_nodal_au_param_surface_probe PRIVATE cxx_std_20)
  target_link_libraries(native_nodal_au_param_surface_probe PRIVATE
    "-framework AudioToolbox" "-framework CoreFoundation" ${CMAKE_DL_LIBS})
  add_executable(native_nodal_au_midi_input_probe test_au_midi_input_probe.cpp)
  target_compile_features(native_nodal_au_midi_input_probe PRIVATE cxx_std_20)
  target_link_libraries(native_nodal_au_midi_input_probe PRIVATE
    "-framework AudioToolbox" "-framework CoreFoundation" ${CMAKE_DL_LIBS})
  add_executable(native_nodal_au_sysex_state_probe test_au_sysex_state_probe.cpp)
  target_compile_features(native_nodal_au_sysex_state_probe PRIVATE cxx_std_20)
  target_link_libraries(native_nodal_au_sysex_state_probe PRIVATE
    "-framework AudioToolbox" "-framework CoreFoundation" ${CMAKE_DL_LIBS})
  add_executable(native_nodal_au_host_surface_probe test_au_host_surface_probe.cpp)
  target_compile_features(native_nodal_au_host_surface_probe PRIVATE cxx_std_20)
  target_link_libraries(native_nodal_au_host_surface_probe PRIVATE
    "-framework AudioToolbox" "-framework CoreFoundation" ${CMAKE_DL_LIBS})
  add_executable(native_nodal_au_browser_probe test_au_browser_probe.mm)
  target_include_directories(native_nodal_au_browser_probe PRIVATE ${N2X_INC})
  target_compile_features(native_nodal_au_browser_probe PRIVATE cxx_std_20)
  set_property(TARGET native_nodal_au_browser_probe PROPERTY OBJCXX_STANDARD 20)
  target_link_libraries(native_nodal_au_browser_probe PRIVATE
    "-framework AudioToolbox" "-framework AudioUnit" "-framework Cocoa"
    "-framework CoreAudio" "-framework CoreFoundation" "-framework ImageIO" ${CMAKE_DL_LIBS})
endif()
target_include_directories(native_nodal_adapter_probe PRIVATE ${N2X_INC})
target_compile_features(native_nodal_adapter_probe PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_adapter_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_adapter_probe PRIVATE
  "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
  "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
  "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
  "${N2X_LIB}/framework/synthLib/libsynthLib.a"
  "${N2X_LIB}/3rdparty/libresample/libresample.a"
  ${NODAL_BASELIB}
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
  "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
  ${CMAKE_DL_LIBS} Threads::Threads
)

add_executable(native_nodal_catalog_probe test_nodal_catalog.cpp)
add_test(NAME native_nodal_catalog_probe COMMAND native_nodal_catalog_probe)
add_executable(native_nodal_browser_preferences_test
  test_nodal_browser_preferences.cpp)
add_executable(native_nodal_rml_document_transform_test
  test_nodal_rml_document_transform.cpp)
target_compile_features(native_nodal_rml_document_transform_test PRIVATE cxx_std_17)
add_test(NAME native_nodal_rml_document_transform
  COMMAND native_nodal_rml_document_transform_test)
target_compile_features(native_nodal_browser_preferences_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_browser_preferences_test
  COMMAND native_nodal_browser_preferences_test)
add_executable(native_nodal_local_bank_store_test
  test_nodal_local_bank_store.cpp nodal_local_bank_store.cpp)
add_executable(native_nodal_store_service_test
  test_nodal_store_service.cpp nodal_store_service.cpp nodal_local_bank_store.cpp)
target_include_directories(native_nodal_store_service_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_store_service_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_store_service_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_store_service_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_executable(native_nodal_store_snapshot_test test_nodal_store_snapshot.cpp)
add_executable(native_nodal_product_model_test test_nodal_product_model.cpp)
target_include_directories(native_nodal_product_model_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_product_model_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_product_model_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_product_model_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_test(NAME native_nodal_product_model_test
  COMMAND native_nodal_product_model_test)

add_executable(native_nodal_rml_snapshot_bridge_test
  test_nodal_rml_snapshot_bridge.cpp)
target_include_directories(native_nodal_rml_snapshot_bridge_test PRIVATE
  ${N2X_INC} "${NODAL_RML_RUNTIME_DIR}")
target_compile_features(native_nodal_rml_snapshot_bridge_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_rml_snapshot_bridge_test PRIVATE
  SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_rml_snapshot_bridge_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_test(NAME native_nodal_rml_snapshot_bridge_test
  COMMAND native_nodal_rml_snapshot_bridge_test)
add_executable(native_nodal_product_binding_test test_nodal_product_binding.cpp)
target_include_directories(native_nodal_product_binding_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_product_binding_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_product_binding_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_product_binding_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_test(NAME native_nodal_product_binding_test
  COMMAND native_nodal_product_binding_test)
add_executable(native_nodal_store_parameter_patch_test test_nodal_store_parameter_patch.cpp)
target_include_directories(native_nodal_store_parameter_patch_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_store_parameter_patch_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_store_parameter_patch_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_store_parameter_patch_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_executable(native_nodal_param_regions_test test_nodal_param_regions.cpp)
target_include_directories(native_nodal_param_regions_test PRIVATE ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(native_nodal_param_regions_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_param_regions_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_param_regions_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES> Pulp::state)
add_test(NAME native_nodal_param_regions COMMAND native_nodal_param_regions_test)
# no framework in the regions, locks, links, clipboard and menus: no framework link, no framework namespace references in their sources, no framework symbol in the binary
add_test(NAME nodal_param_regions_juce_free
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
          "$<TARGET_FILE:native_nodal_param_regions_test>"
          --source ${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_param_regions.cpp
          --extra-source ${CMAKE_CURRENT_SOURCE_DIR}/nodal_param_regions.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/nodal_region_clipboard.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/nodal_region_menu.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/nodal_menu_model.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/nodal_regions.hpp
          --symbols)
set_tests_properties(nodal_param_regions_juce_free PROPERTIES TIMEOUT 60)
# MIDI Learn rules as plain data and pure functions
add_executable(native_nodal_midi_learn_test test_nodal_midi_learn.cpp)
target_include_directories(native_nodal_midi_learn_test PRIVATE ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(native_nodal_midi_learn_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_compile_features(native_nodal_midi_learn_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_midi_learn_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES> Pulp::state)
add_test(NAME native_nodal_midi_learn COMMAND native_nodal_midi_learn_test)
add_test(NAME nodal_midi_learn_juce_free
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
          "$<TARGET_FILE:native_nodal_midi_learn_test>"
          --source ${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_midi_learn.cpp
          --extra-source ${CMAKE_CURRENT_SOURCE_DIR}/nodal_midi_learn.hpp
          --symbols)
set_tests_properties(nodal_midi_learn_juce_free PROPERTIES TIMEOUT 60)
add_executable(native_nodal_midi_learn_runtime_test test_nodal_midi_learn_runtime.cpp)
target_include_directories(native_nodal_midi_learn_runtime_test PRIVATE ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(native_nodal_midi_learn_runtime_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_compile_features(native_nodal_midi_learn_runtime_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_midi_learn_runtime_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES> Pulp::state)
add_test(NAME native_nodal_midi_learn_runtime COMMAND native_nodal_midi_learn_runtime_test)
add_test(NAME nodal_midi_learn_runtime_juce_free
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
          "$<TARGET_FILE:native_nodal_midi_learn_runtime_test>"
          --source ${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_midi_learn_runtime.cpp
          --extra-source ${CMAKE_CURRENT_SOURCE_DIR}/nodal_midi_learn_runtime.hpp
          --extra-source ${CMAKE_CURRENT_SOURCE_DIR}/nodal_midi_learn.hpp
          --symbols)
set_tests_properties(nodal_midi_learn_runtime_juce_free PROPERTIES TIMEOUT 60)
add_test(NAME native_nodal_upstream_region_sources
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_upstream_region_sources.py "${N2X_ROOT}")
add_test(NAME native_nodal_regions_current
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_nodal_regions.py
          "${NODAL_PARAMETER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/nodal_regions.hpp" --check)
add_executable(native_nodal_store_capture_test test_nodal_store_capture.cpp)
target_compile_features(native_nodal_store_capture_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_store_capture_test PRIVATE Pulp::state)
target_include_directories(native_nodal_store_snapshot_test PRIVATE ${N2X_INC})
target_include_directories(native_nodal_store_parameter_patch_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_store_snapshot_test PRIVATE cxx_std_20)
target_compile_features(native_nodal_store_parameter_patch_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_store_snapshot_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_compile_definitions(native_nodal_store_parameter_patch_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_store_snapshot_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
target_link_libraries(native_nodal_store_parameter_patch_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)
add_executable(native_nodal_browser_selection_scroll_test test_browser_selection_scroll.cpp)
target_compile_features(native_nodal_browser_selection_scroll_test PRIVATE cxx_std_20)
target_include_directories(native_nodal_catalog_probe PRIVATE ${N2X_INC})
target_compile_features(native_nodal_catalog_probe PRIVATE cxx_std_17)
target_compile_definitions(native_nodal_catalog_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_catalog_probe PRIVATE
  "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
  "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
  "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
  "${N2X_LIB}/framework/synthLib/libsynthLib.a"
  "${N2X_LIB}/3rdparty/libresample/libresample.a"
  ${NODAL_BASELIB}
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
  "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
  ${CMAKE_DL_LIBS} Threads::Threads
)
target_include_directories(native_nodal_local_bank_store_test PRIVATE ${N2X_INC})
target_compile_features(native_nodal_local_bank_store_test PRIVATE cxx_std_20)
target_compile_definitions(native_nodal_local_bank_store_test PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(native_nodal_local_bank_store_test PRIVATE
  "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
  "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
  "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
  "${N2X_LIB}/framework/synthLib/libsynthLib.a"
  "${N2X_LIB}/3rdparty/libresample/libresample.a"
  ${NODAL_BASELIB}
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
  "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
  ${CMAKE_DL_LIBS} Threads::Threads
)

add_executable(native_nodal_panel_protocol_probe test_nodal_panel_protocol.cpp)
add_test(NAME native_nodal_panel_protocol COMMAND native_nodal_panel_protocol_probe)
target_include_directories(native_nodal_panel_protocol_probe PRIVATE ${N2X_INC})
target_compile_features(native_nodal_panel_protocol_probe PRIVATE cxx_std_20)

add_executable(native_nodal_rom_selector_test test_nodal_rom_selector.cpp)
target_compile_features(native_nodal_rom_selector_test PRIVATE cxx_std_20)

add_executable(native_nodal_default_patch_name_test test_nodal_default_patch_name.cpp)
target_compile_features(native_nodal_default_patch_name_test PRIVATE cxx_std_20)

add_executable(native_nodal_sens_id_test test_nodal_sens_id.cpp)
target_compile_features(native_nodal_sens_id_test PRIVATE cxx_std_20)

add_executable(native_nodal_store_menu_test test_nodal_store_menu.cpp nodal_store_menu.cpp)
target_compile_features(native_nodal_store_menu_test PRIVATE cxx_std_20)

add_executable(native_nodal_admission_test test_nodal_admission.cpp)
add_executable(native_nodal_feedback_test test_nodal_feedback.cpp)
add_executable(native_nodal_feedback_queue_test test_nodal_feedback_queue.cpp)
target_compile_features(native_nodal_feedback_queue_test PRIVATE cxx_std_20)
target_compile_features(native_nodal_feedback_test PRIVATE cxx_std_20)
target_compile_features(native_nodal_admission_test PRIVATE cxx_std_20)

set(NODAL_EXTRA_FORMATS "" CACHE STRING
  "Additional open plugin formats to build (for example: AU;AUv3;VST3)")
option(NODAL_RML_HOST_PROBE
  "Build the private, default-off native processor/RmlUi handoff probe" OFF)
option(NODAL_PULP_RMLUI_SDK_CONSUMER
  "Build the opt-in consumer proof against Pulp's exported RmlUi backend" OFF)
option(NODAL_PULP_RMLUI_PRODUCTION
  "Build the opt-in AU/CLAP candidate using the unchanged RmlUi/Lua skin" OFF)
set(NODAL_FORMATS CLAP ${NODAL_EXTRA_FORMATS})
if("AU" IN_LIST NODAL_FORMATS AND NOT TARGET Pulp::ausdk)
  message(FATAL_ERROR
    "NODAL_EXTRA_FORMATS includes AU, but the selected Pulp SDK does not export "
    "Pulp::ausdk. Install or rebuild Pulp with AudioUnitSDK before requesting AU.")
endif()
pulp_add_plugin(NativeNodalProof
  FORMATS ${NODAL_FORMATS}
  NATIVE_UI
  PLUGIN_NAME "Native Nodal Proof"
  BUNDLE_ID "com.pulp.importer.native-nodal-proof"
  MANUFACTURER "Pulp Importer Proof"
  VERSION "${NODAL_PRODUCT_VERSION}"
  CATEGORY Instrument
  PLUGIN_CODE "Nnpr"
  MANUFACTURER_CODE "PImp"
  SOURCES native_nodal_processor.cpp nodal_store_button.cpp nodal_store_menu.cpp
          nodal_store_service.cpp nodal_local_bank_store.cpp
)

# The original Nodal panel uses the OFL-licensed DSEG7 display face. Embed and
# register it once in each native format so LCD text resolves without a host
# font install or per-frame file lookup. The source Gearmulator checkout is an
# explicit, authorized input alongside the ROM and skin assets above.
set(NODAL_DSEG7_FONT "${NODAL_SKIN_DIR}/DSEG7Classic-BoldItalic.ttf")
if(EXISTS "${NODAL_DSEG7_FONT}")
  if(TARGET NativeNodalProof_CLAP)
    pulp_register_font(NativeNodalProof_CLAP NAME "${NODAL_DSEG7_FONT}" FAMILY "DSEG7 Classic")
  endif()
  if(TARGET NativeNodalProof_AU)
    pulp_register_font(NativeNodalProof_AU NAME "${NODAL_DSEG7_FONT}" FAMILY "DSEG7 Classic")
  endif()
  if(TARGET NativeNodalProof_VST3)
    pulp_register_font(NativeNodalProof_VST3 NAME "${NODAL_DSEG7_FONT}" FAMILY "DSEG7 Classic")
  endif()
endif()
add_dependencies(NativeNodalProof_Core nodal_ui_manifest_check nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite nodal_button_sprite nodal_panel_sprites nodal_page_assets)
target_include_directories(NativeNodalProof_Core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_dependencies(NativeNodalProof_CLAP nodal_ui_manifest_check nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite nodal_button_sprite nodal_panel_sprites nodal_page_assets)
target_include_directories(NativeNodalProof_CLAP PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(NativeNodalProof_CLAP PRIVATE ${N2X_INC})
target_compile_definitions(NativeNodalProof_CLAP PRIVATE SYNTHLIB_DEMO_MODE=0)
target_link_libraries(NativeNodalProof_CLAP PRIVATE
  "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
  "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
  "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
  "${N2X_LIB}/framework/synthLib/libsynthLib.a"
  "${N2X_LIB}/3rdparty/libresample/libresample.a"
  ${NODAL_BASELIB}
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
  "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
  "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
  ${CMAKE_DL_LIBS} Threads::Threads
)
if(APPLE)
  add_custom_command(TARGET NativeNodalProof_CLAP POST_BUILD
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
      "$<TARGET_FILE:NativeNodalProof_CLAP>" --symbols
	COMMENT "Checking native target has no external UI dependency")
endif()
target_sources(NativeNodalProof_CLAP PRIVATE clap_entry.cpp)
target_include_directories(NativeNodalProof_Core PRIVATE ${N2X_INC})
target_compile_definitions(NativeNodalProof_Core PRIVATE SYNTHLIB_DEMO_MODE=0)

# The native target above is the documented rollback path.  The RmlUi target
# is deliberately separate so a missing admitted backend cannot silently turn
# a purported RmlUi build back into the hand-authored native editor.
if(NODAL_PULP_RMLUI_PRODUCTION)
  if(NOT TARGET Pulp::view-rmlui)
    message(FATAL_ERROR
      "NODAL_PULP_RMLUI_PRODUCTION=ON requires an installed Pulp::view-rmlui target")
  endif()
  # Pulp's exported RmlUi bridge transitively loads its matching RmlUi
  # package. Re-running find_package here would re-declare RmlUi's Lua alias
  # in older CMake packages, so require the exported targets instead.
  if(NOT TARGET RmlUi::Core OR NOT TARGET RmlUi::Lua)
    message(FATAL_ERROR
      "NODAL_PULP_RMLUI_PRODUCTION=ON requires Pulp's exported RmlUi::Core and RmlUi::Lua targets")
  endif()
  set(NODAL_RML_FRAMES_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/rml-knob-frames")
  add_custom_command(OUTPUT "${NODAL_RML_FRAMES_DIR}/frame000.png"
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_knob_frames.py
            --input "${NODAL_SKIN_DIR}/knob_big.png"
            --sensitive-input "${NODAL_SKIN_DIR}/knob_big_sens.png"
            --output "${NODAL_RML_FRAMES_DIR}"
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_knob_frames.py
            "${NODAL_SKIN_DIR}/knob_big.png"
            "${NODAL_SKIN_DIR}/knob_big_sens.png"
    COMMENT "Expanding authored Nodal knob strips for RmlUi")
  add_custom_target(nodal_rml_knob_frames ALL
    DEPENDS "${NODAL_RML_FRAMES_DIR}/frame000.png")
  set(NODAL_RML_MANIFEST
      "${CMAKE_CURRENT_BINARY_DIR}/generated/nodal_rml_asset_manifest.hpp")
  add_custom_command(OUTPUT "${NODAL_RML_MANIFEST}"
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_rml_asset_manifest.py
            --root "${NODAL_SKIN_DIR}" --output "${NODAL_RML_MANIFEST}"
            --extra-dir "${NODAL_RML_FRAMES_DIR}"
            --extra "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rml"
            --extra "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rcss"
            --extra "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rml"
            --extra "${NODAL_RML_SHARED_DIR}/tus_default.rcss"
            --extra "${NODAL_RML_SHARED_DIR}/tus_juceskin.rcss"
            --extra "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rcss"
            --extra "${NODAL_RML_SHARED_DIR}/Roboto-VariableFont_wdth_wght.ttf"
            --extra "${NODAL_RML_SHARED_DIR}/Roboto-Italic-VariableFont_wdth_wght.ttf"
            --extra "${NODAL_RML_SHARED_DIR}/pm-add.png"
            --extra "${NODAL_RML_SHARED_DIR}/pm-add-folder.png=folder-open.png"
            --extra "${NODAL_RML_SHARED_DIR}/pm-dot.png"
            ${NODAL_ICON_EXTRA_ARGS}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/generate_rml_asset_manifest.py
            nodal_rml_knob_frames
            ${CMAKE_CURRENT_SOURCE_DIR}/test_rml_asset_closure.py
            "${NODAL_SKIN_DIR}"
            "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rml"
            "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rcss"
            "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rml"
            "${NODAL_RML_SHARED_DIR}/tus_default.rcss"
            "${NODAL_RML_SHARED_DIR}/tus_juceskin.rcss"
            "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rcss"
            "${NODAL_RML_SHARED_DIR}/Roboto-VariableFont_wdth_wght.ttf"
            "${NODAL_RML_SHARED_DIR}/Roboto-Italic-VariableFont_wdth_wght.ttf"
            "${NODAL_RML_SHARED_DIR}/pm-add.png"
            "${NODAL_RML_SHARED_DIR}/pm-add-folder.png"
            "${NODAL_RML_SHARED_DIR}/pm-dot.png"
            ${NODAL_ICON_DEPENDS}
    COMMENT "Generating hash-bound Nodal RmlUi asset closure")
  add_custom_target(nodal_rml_asset_manifest ALL DEPENDS "${NODAL_RML_MANIFEST}")

  pulp_add_plugin(NativeNodalRmlProof
    FORMATS ${NODAL_FORMATS}
    ACCEPTS_MIDI
    FULL_EDITOR
    PLUGIN_NAME "Native Nodal RmlUi Proof"
    BUNDLE_ID "com.pulp.importer.native-nodal-rml-proof"
    MANUFACTURER "Pulp Importer Proof"
    VERSION "${NODAL_PRODUCT_VERSION}"
    CATEGORY Instrument
    PLUGIN_CODE "Nnrl"
    MANUFACTURER_CODE "PImp"
    SOURCES native_nodal_processor.cpp nodal_store_button.cpp nodal_store_menu.cpp
            nodal_store_service.cpp nodal_local_bank_store.cpp)
  # The shared processor still includes native sprites even for the RmlUi
  # product. Attach generators to the compiling target, not only its wrappers:
  # a fresh targeted Core build must never race those header outputs.
  add_dependencies(NativeNodalRmlProof_Core nodal_rml_asset_manifest
    nodal_skin_svg nodal_knob_sprite nodal_button_sprite
    nodal_panel_sprites nodal_page_assets)
  target_include_directories(NativeNodalRmlProof_Core PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated" ${N2X_INC})
  target_compile_definitions(NativeNodalRmlProof_Core PRIVATE
    SYNTHLIB_DEMO_MODE=0 NODAL_PULP_RMLUI_PRODUCTION=1)
  target_link_libraries(NativeNodalRmlProof_Core PUBLIC Pulp::view-rmlui RmlUi::Lua)
  # The browser runs on the original's patch database (pulp_patchmanager_ui over
  # nodal_patchdb). That needs a gearmulator-pulp checkout carrying
  # patches/upstream: an unpatched N2X_ROOT cannot build the shipping browser.
  if(NOT EXISTS "${N2X_ROOT}/source/framework/baseLib/json.h"
     OR NOT EXISTS "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/n2xPatchDbLogic.cpp"
     OR NOT EXISTS "${N2X_ROOT}/source/framework/juce/jucePluginLib/patchmanager/patchmanagerJuce.cpp")
    message(FATAL_ERROR
	  "NODAL_PULP_RMLUI_PRODUCTION needs the patch database built without the alternate UI framework, but N2X_ROOT "
      "(${N2X_ROOT}) lacks the baseLib patches. Point N2X_ROOT at a gearmulator-pulp checkout "
      "with patches/upstream applied (branch pulp/patchdb-baselib); see NODAL_RMLUI_RELEASE_WORKFLOW.md.")
  endif()
  target_sources(NativeNodalRmlProof_Core PRIVATE nodal_patch_manager.cpp nodal_main_thread_driver.cpp
    nodal_dialogs.cpp $<$<PLATFORM_ID:Darwin>:nodal_native_dialogs.mm> nodal_settings.cpp)
  # the product's version as gearmulator's build stamps it (pluginLib::Version): clipboard copies carry it,
  # and the original reads a copy's sysex only from version 1.3.15 (10315) on
  file(STRINGS "${N2X_ROOT}/CMakeLists.txt" _nodal_project_line REGEX "^project\\(gearmulator VERSION [0-9]+\\.[0-9]+\\.[0-9]+\\)")
  string(REGEX REPLACE ".*VERSION ([0-9]+)\\.([0-9]+)\\.([0-9]+).*" "\\1;\\2;\\3" _nodal_version_parts "${_nodal_project_line}")
  list(LENGTH _nodal_version_parts _nodal_version_count)
  if(NOT _nodal_version_count EQUAL 3)
    message(FATAL_ERROR "cannot read gearmulator's version from ${N2X_ROOT}/CMakeLists.txt (project(gearmulator VERSION x.y.z))")
  endif()
  list(GET _nodal_version_parts 0 _nodal_v_major)
  list(GET _nodal_version_parts 1 _nodal_v_minor)
  list(GET _nodal_version_parts 2 _nodal_v_patch)
  math(EXPR _nodal_version_number "10000 * ${_nodal_v_major} + 100 * ${_nodal_v_minor} + ${_nodal_v_patch}")
  target_compile_definitions(NativeNodalRmlProof_Core PRIVATE NODAL_PATCH_MANAGER=1
    NODAL_GEARMULATOR_VERSION="${_nodal_v_major}.${_nodal_v_minor}.${_nodal_v_patch}"
    NODAL_GEARMULATOR_VERSION_NUMBER=${_nodal_version_number})
  target_link_libraries(NativeNodalRmlProof_Core PUBLIC pulp_patchmanager_ui nodal_pm_register)
  set(_nodal_freetype_stage_commands)
  if(NODAL_FREETYPE_DYLIB)
    list(APPEND _nodal_freetype_stage_commands
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_FREETYPE_DYLIB}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/libfreetype.6.dylib"
      COMMAND install_name_tool -change "${NODAL_FREETYPE_DYLIB}"
        "@loader_path/libfreetype.6.dylib"
        "$<TARGET_FILE:NativeNodalRmlProof_CLAP>"
      COMMAND install_name_tool -change "/opt/homebrew/opt/freetype/lib/libfreetype.6.dylib"
        "@loader_path/libfreetype.6.dylib"
        "$<TARGET_FILE:NativeNodalRmlProof_CLAP>")
    if(NODAL_LIBPNG_DYLIB)
      list(APPEND _nodal_freetype_stage_commands
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_LIBPNG_DYLIB}"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/libpng16.16.dylib"
        COMMAND install_name_tool -change "${NODAL_LIBPNG_DYLIB}"
          "@loader_path/libpng16.16.dylib"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/libfreetype.6.dylib"
        COMMAND install_name_tool -change "/opt/homebrew/opt/libpng/lib/libpng16.16.dylib"
          "@loader_path/libpng16.16.dylib"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/libfreetype.6.dylib")
    endif()
  endif()
  if(TARGET NativeNodalRmlProof_CLAP)
    add_dependencies(NativeNodalRmlProof_CLAP nodal_ui_manifest_check
      nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite
      nodal_button_sprite nodal_panel_sprites nodal_page_assets
      nodal_rml_asset_manifest)
    target_include_directories(NativeNodalRmlProof_CLAP PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/generated" ${N2X_INC})
    target_compile_definitions(NativeNodalRmlProof_CLAP PRIVATE SYNTHLIB_DEMO_MODE=0)
    target_sources(NativeNodalRmlProof_CLAP PRIVATE clap_entry.cpp)
    target_link_libraries(NativeNodalRmlProof_CLAP PRIVATE
      Pulp::view-rmlui RmlUi::Lua
      "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
      "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
      "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
      "${N2X_LIB}/framework/synthLib/libsynthLib.a"
      "${N2X_LIB}/3rdparty/libresample/libresample.a"
      ${NODAL_BASELIB}
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
      "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
      ${CMAKE_DL_LIBS})
    add_custom_command(TARGET NativeNodalRmlProof_CLAP POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_SKIN_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_RML_FRAMES_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rml"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_colorpicker.rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_colorpicker.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rml"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_patchmanager.rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_default.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_default.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_juceskin.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_juceskin.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/tus_patchmanager.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/Roboto-VariableFont_wdth_wght.ttf"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/Roboto-VariableFont_wdth_wght.ttf"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/Roboto-Italic-VariableFont_wdth_wght.ttf"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/Roboto-Italic-VariableFont_wdth_wght.ttf"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-add.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/pm-add.png"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-add-folder.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/folder-open.png"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-dot.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml/pm-dot.png"
      ${NODAL_ICON_COPY_CLAP}
      ${_nodal_freetype_stage_commands}
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_rml_asset_closure.py
        --root "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/rml"
        --manifest "${NODAL_RML_MANIFEST}"
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
        "$<TARGET_FILE:NativeNodalRmlProof_CLAP>" --symbols
		COMMENT "Installing RmlUi skin closure and checking framework-free CLAP"
    )
    if(NODAL_DEV_EMBED_ROM AND NODAL_ROM)
      add_custom_command(TARGET NativeNodalRmlProof_CLAP POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_ROM}"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_CLAP>/../Resources/nord_lead_2x.bin"
        COMMENT "Copying operator-supplied Nodal ROM for local validation only")
    endif()
  endif()
  if(TARGET NativeNodalRmlProof_VST3)
    add_dependencies(NativeNodalRmlProof_VST3 nodal_ui_manifest_check
      nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite
      nodal_button_sprite nodal_panel_sprites nodal_page_assets
      nodal_rml_asset_manifest)
    target_sources(NativeNodalRmlProof_VST3 PRIVATE vst3_entry.cpp)
    target_include_directories(NativeNodalRmlProof_VST3 PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/generated" ${N2X_INC})
    target_compile_definitions(NativeNodalRmlProof_VST3 PRIVATE SYNTHLIB_DEMO_MODE=0)
    target_link_libraries(NativeNodalRmlProof_VST3 PRIVATE
      Pulp::view-rmlui RmlUi::Lua
      "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
      "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
      "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
      "${N2X_LIB}/framework/synthLib/libsynthLib.a"
      "${N2X_LIB}/3rdparty/libresample/libresample.a"
      ${NODAL_BASELIB}
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
      "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
      ${CMAKE_DL_LIBS})
    add_custom_command(TARGET NativeNodalRmlProof_VST3 POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_SKIN_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_RML_FRAMES_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_RML_SHARED_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-add-folder.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml/folder-open.png"
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_rml_asset_closure.py
        --root "$<TARGET_FILE_DIR:NativeNodalRmlProof_VST3>/../Resources/rml"
        --manifest "${NODAL_RML_MANIFEST}"
      COMMENT "Installing RmlUi skin closure for local VST3 validation")
  endif()
  if(TARGET NativeNodalRmlProof_AU)
    add_dependencies(NativeNodalRmlProof_AU nodal_ui_manifest_check
      nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite
      nodal_button_sprite nodal_panel_sprites nodal_page_assets
      nodal_rml_asset_manifest)
    target_include_directories(NativeNodalRmlProof_AU PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/generated" ${N2X_INC})
    target_compile_definitions(NativeNodalRmlProof_AU PRIVATE
      SYNTHLIB_DEMO_MODE=0 NODAL_AU_ENTRY_CLASS=NativeNodalRmlProofAU
      NODAL_RML_APPKIT_TOP_LEFT=1)
    if(DEFINED _nodal_staged_freetype)
      # Bundle the staged runtime before link, so the SDK's POST_BUILD
      # relocatability check and the signing step both see the final bytes.
      # The AU links the staged FreeType and depends on the staged libpng, so
      # either changing relinks the AU and reruns this step.
      set(_nodal_au_bundle_commands
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_nodal_staged_freetype}"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/libfreetype.6.dylib")
      if(_nodal_staged_libpng)
        set_property(TARGET NativeNodalRmlProof_AU APPEND PROPERTY
          LINK_DEPENDS "${_nodal_staged_libpng}")
        list(APPEND _nodal_au_bundle_commands
          COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_nodal_staged_libpng}"
            "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/libpng16.16.dylib")
      endif()
      add_custom_command(TARGET NativeNodalRmlProof_AU PRE_LINK
        ${_nodal_au_bundle_commands}
        COMMENT "Bundling staged RmlUi font runtime into the AU"
        VERBATIM)
      # A reconfigure must leave the built AU byte-identical and validly
      # signed.
      add_test(NAME native_nodal_au_reconfigure_keeps_signature
        COMMAND ${Python3_EXECUTABLE}
          "${CMAKE_CURRENT_SOURCE_DIR}/test_au_reconfigure_signature.py"
          --source "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_BINARY_DIR}"
          --bundle "$<TARGET_BUNDLE_DIR:NativeNodalRmlProof_AU>")
      set_tests_properties(native_nodal_au_reconfigure_keeps_signature PROPERTIES
        RUN_SERIAL TRUE SKIP_RETURN_CODE 77 TIMEOUT 300
        LABELS "nodal;au;signing")
    endif()
    target_link_libraries(NativeNodalRmlProof_AU PRIVATE
      Pulp::view-rmlui RmlUi::Lua
      "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
      "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
      "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
      "${N2X_LIB}/framework/synthLib/libsynthLib.a"
      "${N2X_LIB}/3rdparty/libresample/libresample.a"
      ${NODAL_BASELIB}
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
      "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
      "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
      ${CMAKE_DL_LIBS})
    add_custom_command(TARGET NativeNodalRmlProof_AU POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_SKIN_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${NODAL_RML_FRAMES_DIR}"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rml"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_colorpicker.rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_colorpicker.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_colorpicker.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rml"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_patchmanager.rml"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_default.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_default.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_juceskin.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_juceskin.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/tus_patchmanager.rcss"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/tus_patchmanager.rcss"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/Roboto-VariableFont_wdth_wght.ttf"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/Roboto-VariableFont_wdth_wght.ttf"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/Roboto-Italic-VariableFont_wdth_wght.ttf"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/Roboto-Italic-VariableFont_wdth_wght.ttf"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-add.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/pm-add.png"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-add-folder.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/folder-open.png"
      COMMAND ${CMAKE_COMMAND} -E copy "${NODAL_RML_SHARED_DIR}/pm-dot.png"
        "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml/pm-dot.png"
      ${NODAL_ICON_COPY_AU}
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_rml_asset_closure.py
        --root "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/rml"
        --manifest "${NODAL_RML_MANIFEST}"
      COMMENT "Installing RmlUi skin closure for local validation")
    if(NODAL_DEV_EMBED_ROM AND NODAL_ROM)
      add_custom_command(TARGET NativeNodalRmlProof_AU POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_ROM}"
          "$<TARGET_FILE_DIR:NativeNodalRmlProof_AU>/../Resources/nord_lead_2x.bin"
        COMMENT "Copying operator-supplied Nodal ROM for local validation only")
    endif()
    # Idle wakeups: the plug-in must not wake the host process more than the
    # original does. The original renders inline and measured 86/s idle and
    # 86/s with a held note on this probe (all of it the probe's own 86 Hz
    # block timer) and 0/s with the transport stopped. The bounds leave room
    # for scheduler noise but sit far below any polling loop: a 50 us worker
    # poll plus a 5 ms MIDI-output poll measure ~9,500/s idle and ~11,500/s
    # stopped. Gates read the median of one-second windows. Dropped blocks
    # are reported, not gated: they depend on host load (see the load options
    # in AU_AUDIO_PROBE.md). The control (test-hook builds only) measures the
    # same build sleeping and then polling every 50 us in one process and
    # requires a >= 20x gap plus a polling rate above the idle bound, so host
    # load cannot move its verdict. Needs the operator ROM; skips (77) without
    # PULP_NODAL_ROM.
    add_executable(native_nodal_au_idle_wakeups test_au_idle_wakeups.cpp)
    target_compile_features(native_nodal_au_idle_wakeups PRIVATE cxx_std_17)
    target_link_libraries(native_nodal_au_idle_wakeups PRIVATE
      "-framework AudioToolbox" "-framework CoreFoundation" ${CMAKE_DL_LIBS})
    set(_nodal_wakeup_args
      --executable "$<TARGET_FILE:NativeNodalRmlProof_AU>"
      --idle-s 10 --note-s 5 --stopped-s 5
      --max-idle-wakeups 150 --max-note-wakeups 150 --max-stopped-wakeups 5)
    add_test(NAME native_nodal_au_idle_wakeups
      COMMAND native_nodal_au_idle_wakeups ${_nodal_wakeup_args})
    set_tests_properties(native_nodal_au_idle_wakeups PROPERTIES
      RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 120
      LABELS "nodal;au;rom;wakeups")
    if(NODAL_TEST_HOOKS)
      # Settings panic / reboot actions, pressed through a test hook.
      add_test(NAME native_nodal_au_engine_actions
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_engine_actions.py"
          "$<TARGET_FILE:native_nodal_au_idle_wakeups>" "$<TARGET_FILE:NativeNodalRmlProof_AU>")
      set_tests_properties(native_nodal_au_engine_actions PROPERTIES
        RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 600
        LABELS "nodal;au;rom")
      # Host MIDI reaches the emulator only through the routing matrix,
      # which also travels in the state.
      add_test(NAME native_nodal_au_routing_audio
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_routing_audio.py"
          "$<TARGET_FILE:native_nodal_au_idle_wakeups>" "$<TARGET_FILE:NativeNodalRmlProof_AU>")
      set_tests_properties(native_nodal_au_routing_audio PROPERTIES
        RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 600
        LABELS "nodal;au;rom")
      # The worker bridge keeps latency exact under backpressure (a stalled
      # worker) and never drops at latency 8 with 32- or 64-frame callbacks.
      add_test(NAME native_nodal_au_bridge_backpressure
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_bridge_backpressure.py"
          "$<TARGET_FILE:native_nodal_au_idle_wakeups>" "$<TARGET_FILE:NativeNodalRmlProof_AU>")
      set_tests_properties(native_nodal_au_bridge_backpressure PROPERTIES
        RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 900
        LABELS "nodal;au;rom")
      # MIDI to the host (CLAP output events) follows the routing matrix.
      add_test(NAME native_nodal_clap_host_out
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_clap_host_out.py"
          "$<TARGET_FILE:native_nodal_clap_probe>" "$<TARGET_FILE:NativeNodalRmlProof_CLAP>")
      set_tests_properties(native_nodal_clap_host_out PROPERTIES
        RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 600
        LABELS "nodal;clap;rom")
      add_test(NAME native_nodal_au_idle_wakeups_poll_control
        COMMAND native_nodal_au_idle_wakeups
          --executable "$<TARGET_FILE:NativeNodalRmlProof_AU>"
          --compare-poll-us 50 --boot-s 4 --idle-s 8
          --max-idle-wakeups 150 --min-ratio 20)
      set_tests_properties(native_nodal_au_idle_wakeups_poll_control PROPERTIES
        RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 120
        LABELS "nodal;au;rom;wakeups")
    endif()
    # The built AU must carry test hooks exactly when NODAL_TEST_HOOKS is ON:
    # a default build passes the package audit's hook check, a hook build
    # fails it (the audit's own positive control).
    set(_nodal_hook_audit_args)
    if(NODAL_TEST_HOOKS)
      set(_nodal_hook_audit_args --expect-test-hooks)
    endif()
    add_test(NAME native_nodal_au_test_hook_audit
      COMMAND ${Python3_EXECUTABLE}
        "${NODAL_COMPLIANCE_DIR}/package_audit.py"
        "$<TARGET_BUNDLE_DIR:NativeNodalRmlProof_AU>" ${_nodal_hook_audit_args}
        -o "${CMAKE_CURRENT_BINARY_DIR}/test-hook-audit.json")
    set_tests_properties(native_nodal_au_test_hook_audit PROPERTIES
      TIMEOUT 120 LABELS "nodal;au;audit")
    # A host that bounces faster than real time without setting the
    # offline-render property must still get the music: 400 blocks pulled
    # back to back, C4 held, every note block sounding at C4's pitch.
    # The resampler mode (Legacy / Mame HQ / Mame Lofi) reaches the audio,
    # Mame HQ is the default, and a state's RSMP wins over the config default
    # without rewriting it.
    add_test(NAME native_nodal_au_resampler_modes
      COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_resampler_modes.py"
        "$<TARGET_FILE:native_nodal_au_idle_wakeups>" "$<TARGET_FILE:NativeNodalRmlProof_AU>")
    set_tests_properties(native_nodal_au_resampler_modes PROPERTIES
      RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 600
      LABELS "nodal;au;rom")
    # Latency blocks 0/1/2/4/8: the reported latency (AU property and CLAP
    # extension) equals the measured delay of a note.
    add_test(NAME native_nodal_latency_blocks
      COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_latency_blocks.py"
        "$<TARGET_FILE:native_nodal_au_idle_wakeups>" "$<TARGET_FILE:NativeNodalRmlProof_AU>"
        "$<TARGET_FILE:native_nodal_clap_probe>" "$<TARGET_FILE:NativeNodalRmlProof_CLAP>")
    set_tests_properties(native_nodal_latency_blocks PROPERTIES
      RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 900
      LABELS "nodal;au;clap;rom")
    add_test(NAME native_nodal_au_fast_pull
      COMMAND native_nodal_au_idle_wakeups
        --executable "$<TARGET_FILE:NativeNodalRmlProof_AU>" --fast-pull-blocks 400)
    set_tests_properties(native_nodal_au_fast_pull PROPERTIES
      RUN_SERIAL TRUE RESOURCE_LOCK nodal_au_realtime SKIP_RETURN_CODE 77 TIMEOUT 120
      LABELS "nodal;au;rom")
    # Close and reopen the editor on one AU instance (closed views stay
    # retained, as hosts keep them), then open a second instance's editor
    # beside the first. Every new editor must paint within the deadline.
    # Needs a GUI session and an operator-supplied ROM (PULP_NODAL_ROM in the
    # environment, or NODAL_ROM at configure time); skips without one.
    # Do not add DYLD_LIBRARY_PATH=/opt/homebrew/lib here: on a
    # case-insensitive volume it resolves ImageIO's private libPng.dylib to
    # Homebrew's libpng and the first PNG decode in paint faults (SIGBUS).
    # DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib:/usr/local/lib:/usr/lib
    # finds the unit tests' FreeType without overriding system libraries.
    if(TARGET native_nodal_au_browser_probe)
      add_test(NAME native_nodal_au_editor_reopen
        COMMAND native_nodal_au_browser_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" --editor-reopen)
      set(_nodal_reopen_env
        "PULP_AU_FACTORY=NativeNodalRmlProofAUFactory"
        "PULP_AU_SUBTYPE=Nnrl")
      set_tests_properties(native_nodal_au_editor_reopen PROPERTIES
        ENVIRONMENT "${_nodal_reopen_env}"
        SKIP_RETURN_CODE 77
        TIMEOUT 120
        LABELS "rmlui;importer;nodal;editor;au;gui")
      # VM MAP must not move any knob while every sensitivity offset is zero;
      # a non-zero offset shows on its sensitivity knob and zero hides it again.
      add_test(NAME native_nodal_au_vm_map
        COMMAND native_nodal_au_browser_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" --vm-map)
      set_tests_properties(native_nodal_au_vm_map PROPERTIES
        ENVIRONMENT "${_nodal_reopen_env}"
        SKIP_RETURN_CODE 77
        TIMEOUT 120
        LABELS "rmlui;importer;nodal;editor;au;gui")
      # Selecting another part clears the status bar's focused-parameter
      # readout, as the original does.
      add_test(NAME native_nodal_au_part_change_readout
        COMMAND native_nodal_au_browser_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" --part-change-readout)
      # The browser's splitter rule lands on whole device pixels, as the
      # original's non-anti-aliased rasteriser draws it: no partial edge pixels.
      add_test(NAME native_nodal_au_browser_splitter
        COMMAND native_nodal_au_browser_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" --browser-splitter)
      set_tests_properties(native_nodal_au_part_change_readout native_nodal_au_browser_splitter
        PROPERTIES
          ENVIRONMENT "${_nodal_reopen_env}"
          SKIP_RETURN_CODE 77
          TIMEOUT 120
          LABELS "rmlui;importer;nodal;editor;au;gui")
    endif()
    # Dispose the AU instance while its editor stays in a window (hosts keep
    # editor views), then repaint and drive input at it: the view must stay
    # inert and paint a neutral panel instead of reading the freed processor.
    if(TARGET native_nodal_au_browser_probe)
      add_test(NAME native_nodal_au_editor_orphan
        COMMAND native_nodal_au_browser_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" --editor-orphan)
      set_tests_properties(native_nodal_au_editor_orphan PROPERTIES
        ENVIRONMENT "${_nodal_reopen_env}"
        SKIP_RETURN_CODE 77
        TIMEOUT 120
        LABELS "rmlui;importer;nodal;editor;au;gui")
      # The host frees the editor view eventually, before or after disposing
      # the instance. Both orders must actually deallocate the view and must
      # not reach the disposed processor through the SDK's view host.
      foreach(_nodal_dealloc_order after before)
        add_test(NAME native_nodal_au_editor_dealloc_${_nodal_dealloc_order}_dispose
          COMMAND native_nodal_au_browser_probe
            "$<TARGET_FILE:NativeNodalRmlProof_AU>"
            --editor-dealloc-${_nodal_dealloc_order}-dispose)
        set_tests_properties(native_nodal_au_editor_dealloc_${_nodal_dealloc_order}_dispose
          PROPERTIES
            ENVIRONMENT "${_nodal_reopen_env}"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
            LABELS "rmlui;importer;nodal;editor;au;gui")
      endforeach()
    endif()
    # Each tab's median click-to-settled-page time must stay inside a frame
    # budget: page roots toggle in the live document, and glyph atlases are
    # hashed once rather than per draw. 25 ms is about 2x the slowest tab
    # (Browser, ~12 ms) so host load does not flake it; a document reload
    # (65-500 ms) or a per-draw atlas hash (Browser ~430 ms) lands far above.
    if(TARGET nodal_page_switch_probe)
      add_test(NAME native_nodal_au_page_switch
        COMMAND nodal_page_switch_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" NativeNodalRmlProofAUFactory
          aumu Nnrl PImp --rounds 5 --budget-ms 25)
      set_tests_properties(native_nodal_au_page_switch PROPERTIES
        ENVIRONMENT "${_nodal_reopen_env}"
        TIMEOUT 180
        LABELS "rmlui;importer;nodal;editor;au;gui;performance")
    endif()
    # Host parameter surface of the built AU: the full source surface with
    # value text served for every parameter, and every host parameter routed.
    if(TARGET native_nodal_au_param_surface_probe AND TARGET native_nodal_au_host_surface_probe)
      add_test(NAME native_nodal_au_param_surface
        COMMAND native_nodal_au_param_surface_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" NativeNodalRmlProofAUFactory aumu Nnrl PImp
          "${CMAKE_CURRENT_BINARY_DIR}/au-param-surface.json")
      set_tests_properties(native_nodal_au_param_surface PROPERTIES
        PASS_REGULAR_EXPRESSION "parameters=362 string_from_value_failures=0"
        TIMEOUT 120 LABELS "rmlui;nodal;au")
      add_test(NAME native_nodal_au_host_surface_routing
        COMMAND native_nodal_au_host_surface_probe
          "$<TARGET_FILE:NativeNodalRmlProof_AU>" NativeNodalRmlProofAUFactory Nnrl
          "routing:${CMAKE_CURRENT_BINARY_DIR}/au-host-surface-routing.json")
      set_tests_properties(native_nodal_au_host_surface_routing PROPERTIES
        TIMEOUT 120 LABELS "rmlui;nodal;au")
      # ROM-backed behaviour: host writes to every part, editor mirroring,
      # save/reload, host/editor consistency per part, a session saved by a
      # build without the host surface (fixtures/, saved by the REAPER-tested
      # fdf8618e build), and negative controls. Skips (77) without a ROM; the
      # central passthrough below supplies PULP_NODAL_ROM when NODAL_ROM is set.
      add_test(NAME native_nodal_au_host_surface_behaviour
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_host_surface_behaviour.py
          "$<TARGET_FILE:native_nodal_au_host_surface_probe>" "$<TARGET_FILE:NativeNodalRmlProof_AU>"
          "${CMAKE_CURRENT_BINARY_DIR}/host-surface-behaviour"
          --migration "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/nodal_session_pre_host_surface.plist")
      set_tests_properties(native_nodal_au_host_surface_behaviour PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE LABELS "rmlui;nodal;au;rom")
      # A recalled performance whose Slot C/D MIDI channel bytes are 0xFF keeps
      # them on the emulator, as the original does, through recall and reload.
      # Channel-voice MIDI sent through MusicDeviceMIDIEvent reaches the
      # emulator: pitch bend, sustain, channel pressure and the mod wheel.
      if(TARGET native_nodal_au_midi_input_probe)
        add_test(NAME native_nodal_au_midi_input
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_midi_input.py
            "$<TARGET_FILE:native_nodal_au_midi_input_probe>" "$<TARGET_FILE:NativeNodalRmlProof_AU>")
        set_tests_properties(native_nodal_au_midi_input PROPERTIES
          SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE LABELS "rmlui;nodal;au;rom")
      endif()
      add_test(NAME native_nodal_au_performance_midi_channel
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_performance_midi_channel.py
          "$<TARGET_FILE:native_nodal_au_sysex_state_probe>" "$<TARGET_FILE:NativeNodalRmlProof_AU>"
          "${CMAKE_CURRENT_BINARY_DIR}/performance-midi-channel")
      set_tests_properties(native_nodal_au_performance_midi_channel PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE LABELS "rmlui;nodal;au;rom")
    endif()
  endif()
  if(TARGET NativeNodalRmlProof_VST3)
    pulp_register_font(NativeNodalRmlProof_VST3 NAME "${NODAL_DSEG7_FONT}" FAMILY "DSEG7 Classic")
  endif()
endif()

# This target is intentionally opt-in and is not linked by any shipping
# format. It is the first combined proof that the real native processor owns
# an operator-supplied ROM while an RmlUi context receives product models.
if(NODAL_RML_HOST_PROBE)
  find_package(PNG REQUIRED)
  add_subdirectory(${NODAL_RML_RUNTIME_DIR}
                   ${CMAKE_BINARY_DIR}/rml-runtime)
  add_executable(native_nodal_rml_host_probe test_nodal_rml_host_probe.cpp)
  target_compile_features(native_nodal_rml_host_probe PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_host_probe PRIVATE
    ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR} ${NODAL_RML_RUNTIME_DIR})
  target_link_libraries(native_nodal_rml_host_probe PRIVATE
    NativeNodalProof_Core pulp_rml_frame_recorder RmlUi::RmlUi
    PNG::PNG
    "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
    "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
    "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
    "${N2X_LIB}/framework/synthLib/libsynthLib.a"
    "${N2X_LIB}/3rdparty/libresample/libresample.a"
    ${NODAL_BASELIB}
    "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
    "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
    "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
    ${CMAKE_DL_LIBS} Threads::Threads)
  add_test(NAME native_nodal_rml_host_probe
           COMMAND native_nodal_rml_host_probe)
endif()

# These tests need no ROM and no host probe: they run in the production
# configuration (RmlUi runtime + Lua) that the release lane builds.
if(NODAL_PULP_RMLUI_PRODUCTION)
  add_executable(native_nodal_rml_lua_bridge_test nodal_rml_lua_bridge_test.cpp)
  target_compile_features(native_nodal_rml_lua_bridge_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_lua_bridge_test PRIVATE
    ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR})
  # Consume the exported target so its public RmlUi include directory and
  # Lua dependency reach this standalone bridge test. Linking raw archive
  # names here previously let the binary link configuration hide a missing
  # IncludeLua.h header at compile time.
  target_link_libraries(native_nodal_rml_lua_bridge_test PRIVATE RmlUi::Lua)
  add_test(NAME native_nodal_rml_lua_bridge_test
           COMMAND native_nodal_rml_lua_bridge_test)

  add_executable(native_nodal_rml_lua_sandbox_test
    test_nodal_rml_lua_sandbox.cpp)
  target_compile_features(native_nodal_rml_lua_sandbox_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_lua_sandbox_test PRIVATE
    ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(native_nodal_rml_lua_sandbox_test PRIVATE RmlUi::Lua)
  add_test(NAME native_nodal_rml_lua_sandbox_test
           COMMAND native_nodal_rml_lua_sandbox_test)
  set_tests_properties(native_nodal_rml_lua_sandbox_test PROPERTIES TIMEOUT 15)
  add_executable(native_nodal_rml_lua_assets_test
    test_nodal_rml_lua_assets.cpp)
  target_compile_features(native_nodal_rml_lua_assets_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_lua_assets_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(native_nodal_rml_lua_assets_test PRIVATE Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_lua_assets_test
           COMMAND native_nodal_rml_lua_assets_test)
  add_executable(native_nodal_rml_combo_text_test
    test_nodal_rml_combo_text.cpp)
  target_compile_features(native_nodal_rml_combo_text_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_combo_text_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME native_nodal_rml_combo_text_test
           COMMAND native_nodal_rml_combo_text_test)
endif()

# Keep the importer-side compatibility runtime and the Pulp backend consumer
# as separate, explicit gates.  The native AU/CLAP targets remain unchanged;
# this target only proves that an installed Pulp SDK can be consumed by the
# Nodal project without reaching into Pulp's source tree or replacing the
# native editor by accident.
if(NODAL_PULP_RMLUI_SDK_CONSUMER)
  if(NOT TARGET Pulp::view-rmlui)
    message(FATAL_ERROR
      "NODAL_PULP_RMLUI_SDK_CONSUMER=ON requires an installed Pulp::view-rmlui target")
  endif()
  add_executable(native_nodal_pulp_rmlui_sdk_consumer_test
    test_pulp_rmlui_sdk_consumer.cpp)
  target_compile_features(native_nodal_pulp_rmlui_sdk_consumer_test PRIVATE cxx_std_20)
  target_link_libraries(native_nodal_pulp_rmlui_sdk_consumer_test PRIVATE
    Pulp::view-rmlui)
  add_test(NAME native_nodal_pulp_rmlui_sdk_consumer
    COMMAND native_nodal_pulp_rmlui_sdk_consumer_test)
  set_tests_properties(native_nodal_pulp_rmlui_sdk_consumer PROPERTIES
    LABELS "rmlui;sdk;importer")

  add_executable(native_nodal_rml_model_host_test
    test_nodal_rml_model_host.cpp)
  target_compile_features(native_nodal_rml_model_host_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_model_host_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${N2X_INC})
  target_link_libraries(native_nodal_rml_model_host_test PRIVATE Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_model_host
    COMMAND native_nodal_rml_model_host_test)
  set_tests_properties(native_nodal_rml_model_host PROPERTIES
    LABELS "rmlui;sdk;importer;nodal")

  add_executable(native_nodal_rml_backend_view_test
    test_nodal_rml_backend_view.cpp)
  target_compile_features(native_nodal_rml_backend_view_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_backend_view_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${N2X_INC})
  # This test reads its combo-label receipt through a test hook compiled into
  # the test executable itself, never into a plug-in.
  target_compile_definitions(native_nodal_rml_backend_view_test PRIVATE
    N2X_ROOT_PATH=\"${N2X_ROOT}\" NODAL_TEST_HOOKS=1)
  target_link_libraries(native_nodal_rml_backend_view_test PRIVATE Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_backend_view
    COMMAND native_nodal_rml_backend_view_test)
  set_tests_properties(native_nodal_rml_backend_view PROPERTIES
    LABELS "rmlui;sdk;importer;nodal;editor")

  add_executable(native_nodal_rml_labels_test test_nodal_rml_labels.cpp)
  target_compile_features(native_nodal_rml_labels_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_labels_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${N2X_INC})
  target_link_libraries(native_nodal_rml_labels_test PRIVATE Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_labels COMMAND native_nodal_rml_labels_test)

  # Exercise the actual Processor::create_view() -> ViewBridge lifecycle with
  # the imported RmlUi wrapper. This remains separate from shipping AU/CLAP
  # until a Canvas/Skia/Dawn renderer adapter is admitted; it proves host
  # attachment and teardown without claiming visual or audio parity from a
  # headless command sink.
  add_executable(native_nodal_rml_view_bridge_test
    test_nodal_rml_view_bridge.cpp)
  target_compile_features(native_nodal_rml_view_bridge_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_rml_view_bridge_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${N2X_INC})
  target_compile_definitions(native_nodal_rml_view_bridge_test PRIVATE
    N2X_ROOT_PATH=\"${N2X_ROOT}\")
  target_link_libraries(native_nodal_rml_view_bridge_test PRIVATE
    Pulp::format-view Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_view_bridge
    COMMAND native_nodal_rml_view_bridge_test)
  set_tests_properties(native_nodal_rml_view_bridge PROPERTIES
    LABELS "rmlui;sdk;importer;nodal;editor;view-bridge")

  add_executable(native_nodal_editor_scale_test test_nodal_editor_scale.cpp)
  target_compile_features(native_nodal_editor_scale_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_editor_scale_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(native_nodal_editor_scale_test PRIVATE Pulp::format-view)
  add_test(NAME native_nodal_editor_scale COMMAND native_nodal_editor_scale_test)
  set_tests_properties(native_nodal_editor_scale PROPERTIES
    LABELS "rmlui;sdk;importer;nodal;editor")

  add_executable(native_nodal_shared_config_test test_nodal_shared_config.cpp)
  target_compile_features(native_nodal_shared_config_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_shared_config_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME native_nodal_shared_config
    COMMAND native_nodal_shared_config_test "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
  set_tests_properties(native_nodal_shared_config PROPERTIES
    LABELS "nodal;editor;settings")

  add_executable(native_nodal_rml_canvas_renderer_test
    test_nodal_rml_canvas_renderer.cpp)
  target_compile_features(native_nodal_rml_canvas_renderer_test PRIVATE cxx_std_20)
  # The renderer passes texture content keys through the keyed RGBA canvas
  # verb when the selected SDK has it and falls back to unkeyed draws when it
  # does not. The key test needs the verb to observe keyed draws.
  set(_nodal_canvas_header "${Pulp_DIR}/../../../include/pulp/canvas/canvas.hpp")
  if(EXISTS "${_nodal_canvas_header}")
    file(READ "${_nodal_canvas_header}" _nodal_canvas_source)
    string(FIND "${_nodal_canvas_source}" "draw_image_from_keyed_rgba_rect"
      _nodal_keyed_rgba)
    if(NOT _nodal_keyed_rgba EQUAL -1)
      target_compile_definitions(native_nodal_rml_canvas_renderer_test PRIVATE
        NODAL_CANVAS_HAS_KEYED_RGBA=1)
    endif()
  endif()
  target_include_directories(native_nodal_rml_canvas_renderer_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(native_nodal_rml_canvas_renderer_test PRIVATE
    Pulp::view-rmlui)
  add_test(NAME native_nodal_rml_canvas_renderer
    COMMAND native_nodal_rml_canvas_renderer_test)
  set_tests_properties(native_nodal_rml_canvas_renderer PROPERTIES
    LABELS "rmlui;sdk;importer;nodal;renderer")

  # Reads real pixels from the SDK's CPU plug-in view host (the AU editor
  # path) at backing scales 1 and 2, so a host that skips or doubles the
  # top-down conversion fails here rather than in a DAW capture.
  if(APPLE)
    add_executable(native_nodal_rml_plugin_host_orientation_test
      test_nodal_rml_plugin_host_orientation.mm)
    target_compile_features(native_nodal_rml_plugin_host_orientation_test PRIVATE cxx_std_20)
    target_compile_options(native_nodal_rml_plugin_host_orientation_test PRIVATE -fobjc-arc)
    target_include_directories(native_nodal_rml_plugin_host_orientation_test PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(native_nodal_rml_plugin_host_orientation_test PRIVATE
      Pulp::view-rmlui Pulp::view-tooling "-framework AppKit")
    add_test(NAME native_nodal_rml_plugin_host_orientation
      COMMAND native_nodal_rml_plugin_host_orientation_test)
    set_tests_properties(native_nodal_rml_plugin_host_orientation PROPERTIES
      LABELS "rmlui;sdk;importer;nodal;renderer;orientation")
  endif()
endif()

if("AU" IN_LIST NODAL_FORMATS AND TARGET NativeNodalProof_AU)
  add_dependencies(NativeNodalProof_AU nodal_ui_manifest_check nodal_performance_manifest_check nodal_skin_svg nodal_knob_sprite nodal_button_sprite nodal_panel_sprites nodal_page_assets)
  target_include_directories(NativeNodalProof_AU PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated" ${N2X_INC})
  target_compile_definitions(NativeNodalProof_AU PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(NativeNodalProof_AU PRIVATE
    "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
    "${N2X_LIB}/framework/hardwareLib/libhardwareLib.a"
    "${N2X_LIB}/cpu/mc68k/lib68kEmu.a"
    "${N2X_LIB}/framework/synthLib/libsynthLib.a"
    "${N2X_LIB}/3rdparty/libresample/libresample.a"
    ${NODAL_BASELIB}
    "${N2X_LIB}/cpu/dsp56300/source/dsp56kEmu/libdsp56kEmu.a"
    "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
    "${N2X_LIB}/cpu/dsp56300/source/asmjit/libasmjit.a"
    ${CMAKE_DL_LIBS} Threads::Threads)
endif()

if(NODAL_DEV_EMBED_ROM AND NODAL_ROM)
  add_custom_command(TARGET NativeNodalProof_CLAP POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
      "$<TARGET_FILE_DIR:NativeNodalProof_CLAP>/../Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_ROM}"
      "$<TARGET_FILE_DIR:NativeNodalProof_CLAP>/../Resources/nord_lead_2x.bin")
  if(TARGET NativeNodalProof_AU)
    add_custom_command(TARGET NativeNodalProof_AU POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:NativeNodalProof_AU>/../Resources"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NODAL_ROM}"
        "$<TARGET_FILE_DIR:NativeNodalProof_AU>/../Resources/nord_lead_2x.bin")
  endif()
endif()

add_executable(native_nodal_clap_probe clap_host_probe.cpp)
add_dependencies(native_nodal_clap_probe NativeNodalProof_CLAP)
target_compile_features(native_nodal_clap_probe PRIVATE cxx_std_20)
target_include_directories(native_nodal_clap_probe PRIVATE ${PULP_CLAP_INCLUDE_DIR})
target_link_libraries(native_nodal_clap_probe PRIVATE ${CMAKE_DL_LIBS})

if(APPLE)
  enable_language(OBJCXX)
  add_executable(native_nodal_gui_probe clap_gui_probe.mm)
  add_dependencies(native_nodal_gui_probe NativeNodalProof_CLAP)
  target_compile_features(native_nodal_gui_probe PRIVATE cxx_std_17)
  target_include_directories(native_nodal_gui_probe PRIVATE ${PULP_CLAP_INCLUDE_DIR})
  target_link_libraries(native_nodal_gui_probe PRIVATE ${CMAKE_DL_LIBS} "-framework Cocoa" "-framework CoreGraphics" "-framework ImageIO")
endif()

target_include_directories(native_nodal_feedback_test PRIVATE ${N2X_INC})
target_link_libraries(native_nodal_feedback_test PRIVATE
  $<TARGET_PROPERTY:native_nodal_local_bank_store_test,LINK_LIBRARIES>)

# Isolated causal-frequency probe; reuses the original core link closure.
add_executable(nodal_octave_audio_probe nodal_octave_audio_probe.cpp)
get_target_property(NODAL_OCTAVE_CORE_LIBS native_nodal_adapter_probe LINK_LIBRARIES)
target_link_libraries(nodal_octave_audio_probe PRIVATE ${NODAL_OCTAVE_CORE_LIBS})
target_include_directories(nodal_octave_audio_probe PRIVATE ${N2X_INC} ${PULP_CLAP_INCLUDE_DIR})
target_compile_features(nodal_octave_audio_probe PRIVATE cxx_std_20)
target_compile_definitions(nodal_octave_audio_probe PRIVATE SYNTHLIB_DEMO_MODE=0)

# Host parameter -> hardware SysEx -> audio energy, independently of GUI.
add_executable(nodal_master_audio_probe nodal_master_audio_probe.cpp)
target_link_libraries(nodal_master_audio_probe PRIVATE ${NODAL_OCTAVE_CORE_LIBS})
target_include_directories(nodal_master_audio_probe PRIVATE ${N2X_INC} ${PULP_CLAP_INCLUDE_DIR})
target_compile_features(nodal_master_audio_probe PRIVATE cxx_std_20)
target_compile_definitions(nodal_master_audio_probe PRIVATE SYNTHLIB_DEMO_MODE=0)

include("${NODAL_PULP_FRAMEWORK_DIR}/cmake/ProofAssertions.cmake")
pulp_enable_proof_assertions()

foreach(metadata_consumer NativeNodalProof_Core NativeNodalRmlProof_Core
        native_nodal_rml_backend_view_test native_nodal_rml_labels_test)
  if(TARGET ${metadata_consumer})
    add_dependencies(${metadata_consumer} nodal_parameter_metadata_check)
  endif()
endforeach()

# Sign images before the SDK's final control-shipping scan, then seal resources
# AFTER its separate ALL scan target. POST_BUILD alone is not the final writer:
# signing updates the image mtime, which legitimately triggers the SDK rescan.
if(APPLE)
  foreach(nodal_format NativeNodalProof_CLAP NativeNodalProof_AU
                       NativeNodalProof_VST3
                       NativeNodalRmlProof_CLAP NativeNodalRmlProof_AU
                       NativeNodalRmlProof_VST3)
    if(TARGET ${nodal_format})
      set_property(TARGET ${nodal_format} APPEND PROPERTY LINK_DEPENDS "${NODAL_SIGN_HELPER}")
      # Record the Gearmulator checkout (N2X_ROOT HEAD + dirty) in pulp-build-info.json
      # after the SDK writes it and before anything signs the bundle.
      add_custom_command(TARGET ${nodal_format} POST_BUILD
        COMMAND ${Python3_EXECUTABLE} "${NODAL_BUILD_INFO_GEARMULATOR}" merge
          "$<TARGET_BUNDLE_DIR:${nodal_format}>" --n2x-root "${N2X_ROOT}"
        VERBATIM)
      add_custom_command(TARGET ${nodal_format} POST_BUILD
        COMMAND ${Python3_EXECUTABLE} "${NODAL_SIGN_HELPER}"
          "$<TARGET_BUNDLE_DIR:${nodal_format}>"
          --identity "${NODAL_SIGN_IDENTITY}" --sdk "${PULP_SDK_DIR}" ${NODAL_ROM_SIGN_ARGS}
        VERBATIM)
      _pulp_control_shipping_scan_dependency(nodal_scan ${nodal_format})
      add_custom_target(${nodal_format}_FinalSeal ALL
        COMMAND ${Python3_EXECUTABLE} "${NODAL_BUILD_INFO_GEARMULATOR}" merge
          "$<TARGET_BUNDLE_DIR:${nodal_format}>" --n2x-root "${N2X_ROOT}"
        COMMAND ${Python3_EXECUTABLE} "${NODAL_SIGN_HELPER}"
          "$<TARGET_BUNDLE_DIR:${nodal_format}>"
          --identity "${NODAL_SIGN_IDENTITY}" --sdk "${PULP_SDK_DIR}" --seal-only ${NODAL_ROM_SIGN_ARGS}
        DEPENDS ${nodal_scan}
        VERBATIM)
      # The SDK's build-info refresh rewrites the file from its template; it must
      # not run after the seal, or the seal breaks and the gearmulator field is lost.
      if(TARGET ${nodal_format}_BuildInfo)
        add_dependencies(${nodal_format}_FinalSeal ${nodal_format}_BuildInfo)
      endif()
      add_test(NAME ${nodal_format}_build_info_gearmulator
        COMMAND ${Python3_EXECUTABLE} "${NODAL_BUILD_INFO_GEARMULATOR}" check
          "$<TARGET_BUNDLE_DIR:${nodal_format}>" --n2x-root "${N2X_ROOT}")
    endif()
  endforeach()
  add_test(NAME nodal_build_info_gearmulator_self_test
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_build_info_gearmulator.py")
  add_test(NAME native_nodal_bundle_signing
    COMMAND ${Python3_EXECUTABLE} "${NODAL_COMPLIANCE_DIR}/test_sign_macos_bundle.py")
  # No built bundle may carry a ROM unless the local-only embed option is on.
  add_test(NAME native_nodal_rom_free_check_self_test
    COMMAND ${Python3_EXECUTABLE} "${NODAL_COMPLIANCE_DIR}/check_bundle_rom_free.py" --self-test
    WORKING_DIRECTORY "${NODAL_COMPLIANCE_DIR}")
  if(NOT NODAL_DEV_EMBED_ROM)
    foreach(nodal_format NativeNodalProof_CLAP NativeNodalProof_AU NativeNodalRmlProof_CLAP NativeNodalRmlProof_AU)
      if(TARGET ${nodal_format})
        add_test(NAME ${nodal_format}_rom_free
          COMMAND ${Python3_EXECUTABLE} "${NODAL_COMPLIANCE_DIR}/check_bundle_rom_free.py"
                  "$<TARGET_BUNDLE_DIR:${nodal_format}>"
          WORKING_DIRECTORY "${NODAL_COMPLIANCE_DIR}")
      endif()
    endforeach()
  endif()
endif()

if(APPLE)
  # Same host/events/capture schedule for original and imported AU editors.
  # Deliberately independent of Pulp parameter/state conventions.
  add_executable(native_nodal_au_ui_comparison_probe test_au_ui_comparison_probe.mm)
  target_compile_features(native_nodal_au_ui_comparison_probe PRIVATE cxx_std_17)
  target_compile_options(native_nodal_au_ui_comparison_probe PRIVATE -fno-objc-arc)
  target_link_libraries(native_nodal_au_ui_comparison_probe PRIVATE
    ${CMAKE_DL_LIBS} "-framework Cocoa" "-framework AudioToolbox"
    "-framework AudioUnit" "-framework CoreGraphics" "-framework ImageIO")
  add_executable(nodal_mac_window_inventory mac_window_inventory.m)
  target_link_libraries(nodal_mac_window_inventory PRIVATE "-framework CoreGraphics" "-framework Foundation")
endif()

# These existing behavior proofs must run in the standard suite, not merely
# compile. Isolate their temporary banks from simultaneous validation runs.
foreach(proof IN ITEMS local_bank_store store_service store_snapshot
    store_parameter_patch store_capture browser_selection_scroll rom_selector
    default_patch_name sens_id
    store_menu admission feedback feedback_queue)
  set(proof_target "native_nodal_${proof}_test")
  set(proof_tmp "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/${proof}")
  file(MAKE_DIRECTORY "${proof_tmp}")
  add_test(NAME ${proof_target} COMMAND ${proof_target})
  set_tests_properties(${proof_target} PROPERTIES TIMEOUT 60
    ENVIRONMENT "TMPDIR=${proof_tmp}")
endforeach()

if(NODAL_PULP_RMLUI_SDK_CONSUMER)
  add_executable(native_nodal_focus_activity_test test_nodal_focus_activity.cpp)
  target_compile_features(native_nodal_focus_activity_test PRIVATE cxx_std_20)
  target_include_directories(native_nodal_focus_activity_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(native_nodal_focus_activity_test PRIVATE Pulp::format)
  if(APPLE)
    target_link_libraries(native_nodal_focus_activity_test PRIVATE Pulp::ausdk)
  endif()
  add_test(NAME native_nodal_focus_activity COMMAND native_nodal_focus_activity_test)
  set_tests_properties(native_nodal_focus_activity PROPERTIES TIMEOUT 30)
endif()

add_executable(native_nodal_midi_ports_test test_nodal_midi_ports.cpp)
target_compile_features(native_nodal_midi_ports_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_midi_ports_test PRIVATE Pulp::midi)
add_test(NAME native_nodal_midi_ports COMMAND native_nodal_midi_ports_test)
add_executable(native_nodal_background_load_test test_nodal_background_load.cpp)
target_compile_features(native_nodal_background_load_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_background_load_test PRIVATE Threads::Threads)
add_test(NAME native_nodal_background_load COMMAND native_nodal_background_load_test)
set_tests_properties(native_nodal_background_load PROPERTIES TIMEOUT 30)
set_tests_properties(native_nodal_midi_ports PROPERTIES TIMEOUT 30)

add_executable(native_nodal_wake_signal_test test_nodal_wake_signal.cpp)
target_compile_features(native_nodal_wake_signal_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_wake_signal_test PRIVATE Threads::Threads)
add_test(NAME native_nodal_wake_signal COMMAND native_nodal_wake_signal_test)
set_tests_properties(native_nodal_wake_signal PROPERTIES TIMEOUT 60)

add_executable(native_nodal_workgroup_test test_nodal_workgroup.cpp)
target_compile_features(native_nodal_workgroup_test PRIVATE cxx_std_20)
target_link_libraries(native_nodal_workgroup_test PRIVATE Pulp::audio Threads::Threads)
if(APPLE)
  target_link_libraries(native_nodal_workgroup_test PRIVATE "-framework AudioToolbox")
endif()
add_test(NAME native_nodal_workgroup COMMAND native_nodal_workgroup_test)
set_tests_properties(native_nodal_workgroup PROPERTIES TIMEOUT 60)

add_executable(native_nodal_engine_state_test test_nodal_engine_state.cpp)
target_compile_features(native_nodal_engine_state_test PRIVATE cxx_std_20)
target_include_directories(native_nodal_engine_state_test PRIVATE ${N2X_INC})
add_test(NAME native_nodal_engine_state
  COMMAND native_nodal_engine_state_test "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
set_tests_properties(native_nodal_engine_state PROPERTIES TIMEOUT 30)

add_executable(native_nodal_output_gain_test test_nodal_output_gain.cpp)
target_compile_features(native_nodal_output_gain_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_output_gain COMMAND native_nodal_output_gain_test)
set_tests_properties(native_nodal_output_gain PROPERTIES TIMEOUT 30)

add_executable(native_nodal_midi_carry_test test_nodal_midi_carry.cpp)
target_compile_features(native_nodal_midi_carry_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_midi_carry COMMAND native_nodal_midi_carry_test)
set_tests_properties(native_nodal_midi_carry PROPERTIES TIMEOUT 30)

add_executable(native_nodal_panic_test test_nodal_panic.cpp)
target_compile_features(native_nodal_panic_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_panic COMMAND native_nodal_panic_test)
set_tests_properties(native_nodal_panic PROPERTIES TIMEOUT 30)

add_executable(native_nodal_routing_matrix_test test_nodal_routing_matrix.cpp)
target_compile_features(native_nodal_routing_matrix_test PRIVATE cxx_std_20)
target_include_directories(native_nodal_routing_matrix_test PRIVATE ${N2X_INC})
target_link_libraries(native_nodal_routing_matrix_test PRIVATE
  "${N2X_LIB}/framework/synthLib/libsynthLib.a"
  "${N2X_LIB}/framework/baseLib/libbaseLib.a")
add_test(NAME native_nodal_routing_matrix COMMAND native_nodal_routing_matrix_test)
set_tests_properties(native_nodal_routing_matrix PROPERTIES TIMEOUT 30)

add_executable(native_nodal_pull_rate_test test_nodal_pull_rate.cpp)
target_compile_features(native_nodal_pull_rate_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_pull_rate COMMAND native_nodal_pull_rate_test)
set_tests_properties(native_nodal_pull_rate PROPERTIES TIMEOUT 30)

add_executable(native_nodal_midi_state_test test_nodal_midi_state.cpp)
target_compile_features(native_nodal_midi_state_test PRIVATE cxx_std_20)
add_test(NAME native_nodal_midi_state COMMAND native_nodal_midi_state_test)
set_tests_properties(native_nodal_midi_state PROPERTIES TIMEOUT 30)

if(NODAL_PULP_RMLUI_SDK_CONSUMER)
  add_executable(nodal_preset_audio_probe nodal_preset_audio_probe.cpp)
  target_compile_features(nodal_preset_audio_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_preset_audio_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_preset_audio_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_preset_audio_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})
endif()

# Explicit compatibility diagnostic; currently exposes missing document-script
# forwarding in the SDK. Keep failure visible until production wiring is fixed.
if(TARGET Pulp::view-rmlui)
  add_executable(nodal_rml_document_scripts_test test_rml_document_scripts.cpp)
  target_compile_features(nodal_rml_document_scripts_test PRIVATE cxx_std_20)
  target_link_libraries(nodal_rml_document_scripts_test PRIVATE Pulp::view-rmlui)
endif()

if(TARGET Pulp::view-rmlui AND TARGET RmlUi::Lua)
  add_executable(nodal_rml_native_lua_lifecycle_test test_rml_native_lua_lifecycle.cpp)
  target_compile_features(nodal_rml_native_lua_lifecycle_test PRIVATE cxx_std_20)
  target_link_libraries(nodal_rml_native_lua_lifecycle_test PRIVATE Pulp::view-rmlui RmlUi::Lua)
  add_test(NAME nodal_rml_native_lua_lifecycle COMMAND nodal_rml_native_lua_lifecycle_test)
  set_tests_properties(nodal_rml_native_lua_lifecycle PROPERTIES TIMEOUT 60)
endif()

add_executable(native_nodal_physical_sysex_test test_nodal_physical_sysex.cpp)
target_compile_features(native_nodal_physical_sysex_test PRIVATE cxx_std_20)
target_include_directories(native_nodal_physical_sysex_test PRIVATE ${N2X_INC})
target_link_libraries(native_nodal_physical_sysex_test PRIVATE Pulp::midi)
add_test(NAME native_nodal_physical_sysex COMMAND native_nodal_physical_sysex_test)
set_tests_properties(native_nodal_physical_sysex PROPERTIES TIMEOUT 30)

if(TARGET Pulp::view-rmlui AND TARGET RmlUi::Lua)
  add_executable(nodal_rml_production_lua_test test_rml_production_lua.cpp)
  target_compile_features(nodal_rml_production_lua_test PRIVATE cxx_std_20)
  target_compile_definitions(nodal_rml_production_lua_test PRIVATE N2X_ROOT_PATH=\"${N2X_ROOT}\")
  target_include_directories(nodal_rml_production_lua_test PRIVATE ${N2X_INC} ${CMAKE_CURRENT_BINARY_DIR})
  target_link_libraries(nodal_rml_production_lua_test PRIVATE Pulp::view-rmlui RmlUi::Lua)
  add_dependencies(nodal_rml_production_lua_test nodal_parameter_metadata_check)
  add_test(NAME nodal_rml_production_lua COMMAND nodal_rml_production_lua_test)
  set_tests_properties(nodal_rml_production_lua PROPERTIES TIMEOUT 15)
  if(TARGET NativeNodalRmlProof_AU)
    # Clicks every authored parameter button of the production editor at the
    # pill a user clicks (its buttonhittest), over the assembled AU closure.
    add_executable(native_nodal_rml_button_sweep_test test_nodal_rml_button_sweep.cpp)
    target_compile_features(native_nodal_rml_button_sweep_test PRIVATE cxx_std_20)
    target_include_directories(native_nodal_rml_button_sweep_test PRIVATE
      ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(native_nodal_rml_button_sweep_test PRIVATE
      Pulp::view-rmlui RmlUi::Lua)
    add_dependencies(native_nodal_rml_button_sweep_test NativeNodalRmlProof_AU
      nodal_parameter_metadata_check nodal_rml_asset_manifest)
    add_test(NAME native_nodal_rml_button_sweep
      COMMAND native_nodal_rml_button_sweep_test
        "$<TARGET_BUNDLE_DIR:NativeNodalRmlProof_AU>/Contents/Resources/rml")
    set_tests_properties(native_nodal_rml_button_sweep PROPERTIES TIMEOUT 60
      LABELS "rmlui;nodal;editor;input")
    # Effective (computed) stacking of the production document, and no CSS
    # declaration silently dropped while it loads.
    add_executable(native_nodal_rml_stacking_test test_nodal_rml_stacking.cpp)
    target_compile_features(native_nodal_rml_stacking_test PRIVATE cxx_std_20)
    target_include_directories(native_nodal_rml_stacking_test PRIVATE
      ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(native_nodal_rml_stacking_test PRIVATE
      Pulp::view-rmlui RmlUi::Lua)
    add_dependencies(native_nodal_rml_stacking_test NativeNodalRmlProof_AU
      nodal_parameter_metadata_check nodal_rml_asset_manifest)
    add_test(NAME native_nodal_rml_stacking
      COMMAND native_nodal_rml_stacking_test
        "$<TARGET_BUNDLE_DIR:NativeNodalRmlProof_AU>/Contents/Resources/rml")
    set_tests_properties(native_nodal_rml_stacking PROPERTIES TIMEOUT 60
      LABELS "rmlui;nodal;editor;stacking")
    if(APPLE)
      # Headless page renders through CoreGraphicsCanvas, for comparing two
      # builds pixel for pixel (a tool, not a test).
      add_executable(native_nodal_rml_page_capture nodal_rml_page_capture.mm)
      target_compile_features(native_nodal_rml_page_capture PRIVATE cxx_std_20)
      target_compile_options(native_nodal_rml_page_capture PRIVATE -fobjc-arc)
      target_include_directories(native_nodal_rml_page_capture PRIVATE
        ${N2X_INC} ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_BINARY_DIR}/generated")
      target_link_libraries(native_nodal_rml_page_capture PRIVATE
        Pulp::view-rmlui RmlUi::Lua Pulp::canvas "-framework AppKit")
      add_dependencies(native_nodal_rml_page_capture NativeNodalRmlProof_AU
        nodal_parameter_metadata_check nodal_rml_asset_manifest)
    endif()
  endif()
endif()

add_executable(nodal_bootstrap_state_test test_nodal_bootstrap_state.cpp)
target_compile_features(nodal_bootstrap_state_test PRIVATE cxx_std_20)
target_link_libraries(nodal_bootstrap_state_test PRIVATE Pulp::state)
add_test(NAME nodal_bootstrap_state COMMAND nodal_bootstrap_state_test)
set_tests_properties(nodal_bootstrap_state PROPERTIES TIMEOUT 30)

if(NODAL_PULP_RMLUI_SDK_CONSUMER)
  add_executable(nodal_control_admission_probe nodal_control_admission_probe.cpp)
  target_compile_features(nodal_control_admission_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_control_admission_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_control_admission_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_control_admission_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})

  # Linked parameters on a headless processor: when a linked part follows an edit, and rings.
  add_executable(nodal_link_behaviour_probe nodal_link_behaviour_probe.cpp)
  target_compile_features(nodal_link_behaviour_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_link_behaviour_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_link_behaviour_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_link_behaviour_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})
  add_test(NAME native_nodal_link_behaviour COMMAND nodal_link_behaviour_probe)
  set_tests_properties(native_nodal_link_behaviour PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "rom;links")

  # The host-write edit clock is allocation-free when a host write reaches the
  # parameter listener on the audio thread.
  add_executable(nodal_host_write_rt_probe nodal_host_write_rt_probe.cpp)
  target_compile_features(nodal_host_write_rt_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_host_write_rt_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_host_write_rt_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_host_write_rt_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})
  add_test(NAME native_nodal_host_write_rt COMMAND nodal_host_write_rt_probe)
  set_tests_properties(native_nodal_host_write_rt PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "rom;rt-safety")

  # Patch recall versus an edit not yet rendered, on a headless processor.
  add_executable(nodal_recall_order_behaviour_probe nodal_recall_order_behaviour_probe.cpp)
  target_compile_features(nodal_recall_order_behaviour_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_recall_order_behaviour_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_recall_order_behaviour_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_recall_order_behaviour_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})
  add_test(NAME native_nodal_recall_order_behaviour COMMAND nodal_recall_order_behaviour_probe
           "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/recall-order-presets")
  set_tests_properties(native_nodal_recall_order_behaviour PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 240 LABELS "rom;browser")

  # MIDI Learn on a headless processor: mappings, learning, feedback, state.
  add_executable(nodal_midi_learn_behaviour_probe nodal_midi_learn_behaviour_probe.cpp)
  target_compile_features(nodal_midi_learn_behaviour_probe PRIVATE cxx_std_20)
  target_include_directories(nodal_midi_learn_behaviour_probe PRIVATE ${N2X_INC})
  target_compile_definitions(nodal_midi_learn_behaviour_probe PRIVATE SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_midi_learn_behaviour_probe PRIVATE NativeNodalRmlProof_Core ${NODAL_OCTAVE_CORE_LIBS})
  add_test(NAME native_nodal_midi_learn_behaviour COMMAND nodal_midi_learn_behaviour_probe)
  set_tests_properties(native_nodal_midi_learn_behaviour PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 240 LABELS "rom;midi-learn"
    ENVIRONMENT "TUS_DATA_FOLDER=${CMAKE_CURRENT_BINARY_DIR}/midi-learn-data")
endif()

add_executable(nodal_multi_state_test test_nodal_multi_state.cpp)
target_compile_features(nodal_multi_state_test PRIVATE cxx_std_20)
target_include_directories(nodal_multi_state_test PRIVATE ${N2X_INC})
add_test(NAME nodal_multi_state COMMAND nodal_multi_state_test)
set_tests_properties(nodal_multi_state PROPERTIES TIMEOUT 30)

add_executable(nodal_applied_state_test test_nodal_applied_state.cpp)
target_compile_features(nodal_applied_state_test PRIVATE cxx_std_20)
target_link_libraries(nodal_applied_state_test PRIVATE Pulp::state)
add_test(NAME nodal_applied_state COMMAND nodal_applied_state_test)
set_tests_properties(nodal_applied_state PROPERTIES TIMEOUT 30)

# The patch database the original's browser runs on: gearmulator's
# jucePluginLib/patchdb and the n2x patch data logic, compiled unchanged from the
# authorized checkout but without framework, through baseLib (json with the framework's JSON representation
# layout, atomic file replace). Those baseLib routes are carried as upstream
# patches in the product fork (gearmulator-pulp patches/upstream/); a checkout
# without them cannot build the database, and the browser lane says so.
set(NODAL_PATCHDB_ROOT "${N2X_ROOT}/source/framework/juce/jucePluginLib")
if(EXISTS "${N2X_ROOT}/source/framework/baseLib/json.h"
   AND EXISTS "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/n2xPatchDbLogic.cpp"
   AND EXISTS "${N2X_ROOT}/source/framework/juce/jucePluginLib/patchmanager/patchmanagerJuce.cpp")
  set(NODAL_PATCHDB_AVAILABLE ON)
  # baseLib from the patched checkout (json, atomic file replace); see NODAL_BASELIB.
  file(GLOB NODAL_BASELIB_SOURCES "${N2X_ROOT}/source/framework/baseLib/*.cpp")
  list(FILTER NODAL_BASELIB_SOURCES EXCLUDE REGEX "_test\\.cpp$")
  add_library(nodal_patchdb_baselib STATIC ${NODAL_BASELIB_SOURCES})
  target_include_directories(nodal_patchdb_baselib PUBLIC "${N2X_ROOT}/source/framework")
  target_compile_features(nodal_patchdb_baselib PUBLIC cxx_std_17)
  target_link_libraries(nodal_patchdb_baselib PUBLIC ${CMAKE_DL_LIBS})
  add_library(nodal_patchdb STATIC
    "${NODAL_PATCHDB_ROOT}/patchdb/datasource.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/db.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/jobqueue.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/patch.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/patchdbtypes.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/patchhistory.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/patchmodifications.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/search.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/serialization.cpp"
    "${NODAL_PATCHDB_ROOT}/patchdb/tags.cpp"
    "${NODAL_PATCHDB_ROOT}/filetype.cpp"
    "${NODAL_PATCHDB_ROOT}/programChangeRouter.cpp"
    "${NODAL_PATCHDB_ROOT}/patchmanager/patchmanager.cpp"
    "${NODAL_PATCHDB_ROOT}/patchmanager/state.cpp"
    "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/n2xFileType.cpp"
    "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/n2xPatchDbLogic.cpp")
  target_include_directories(nodal_patchdb PUBLIC ${N2X_INC}
    "${N2X_ROOT}/source/framework/juce")
  target_compile_features(nodal_patchdb PUBLIC cxx_std_20)
  target_compile_definitions(nodal_patchdb PUBLIC SYNTHLIB_DEMO_MODE=0)
  target_link_libraries(nodal_patchdb PUBLIC nodal_patchdb_baselib
    "${N2X_LIB}/claudia/n2x/n2xLib/libn2xLib.a"
    "${N2X_LIB}/framework/synthLib/libsynthLib.a"
    "${N2X_LIB}/cpu/dsp56300/source/dsp56kBase/libdsp56kBase.a"
    Threads::Threads)

  add_executable(nodal_patchdb_test test_nodal_patchdb.cpp)
  target_link_libraries(nodal_patchdb_test PRIVATE nodal_patchdb)
  add_test(NAME nodal_patchdb
           COMMAND nodal_patchdb_test --scratch "${CMAKE_CURRENT_BINARY_DIR}/patchdb-scratch")
  set_tests_properties(nodal_patchdb PROPERTIES TIMEOUT 120 LABELS "patchdb;browser")

  # baseLib::json against the goldens the framework's JSON type produced (the fork's own test)
  add_executable(nodal_patchdb_json_test "${N2X_ROOT}/source/framework/baseLib/json_test.cpp")
  target_link_libraries(nodal_patchdb_json_test PRIVATE nodal_patchdb_baselib)
  add_test(NAME nodal_patchdb_json COMMAND nodal_patchdb_json_test)
  set_tests_properties(nodal_patchdb_json PROPERTIES TIMEOUT 30 LABELS "patchdb;browser")

  # Where the database lives, and adding a preset folder to it through the
  # database code: the installer's registration step and the browser probes.
  add_library(nodal_pm_register STATIC nodal_pm_register.cpp)
  target_link_libraries(nodal_pm_register PUBLIC nodal_patchdb)
  add_executable(nodal_pm_register_folder nodal_pm_register_main.cpp)
  target_link_libraries(nodal_pm_register_folder PRIVATE nodal_pm_register)
  add_test(NAME nodal_pm_register_folder
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_pm_register.py
                   "$<TARGET_FILE:nodal_pm_register_folder>"
                   --scratch "${CMAKE_CURRENT_BINARY_DIR}/pm-register-scratch")
  set_tests_properties(nodal_pm_register_folder PROPERTIES TIMEOUT 60 LABELS "patchdb;browser")
  # The content installer registers its presets folder through the tool.
  add_test(NAME nodal_install_user_content
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_install_nodal_user_content.py
                   "${NODAL_FORK_ROOT}/tools/pulp/install_nodal_user_content.command"
                   "$<TARGET_FILE:nodal_pm_register_folder>"
                   --scratch "${CMAKE_CURRENT_BINARY_DIR}/install-user-content-scratch")
  set_tests_properties(nodal_install_user_content PROPERTIES TIMEOUT 120 LABELS "patchdb;browser")
  # MIDI-bank program changes into the production CLAP with no editor open
  if(APPLE AND TARGET NativeNodalRmlProof_CLAP)
    add_executable(nodal_clap_program_change_probe clap_program_change_probe.cpp)
    target_compile_features(nodal_clap_program_change_probe PRIVATE cxx_std_20)
    target_include_directories(nodal_clap_program_change_probe PRIVATE ${PULP_CLAP_INCLUDE_DIR})
    target_link_libraries(nodal_clap_program_change_probe PRIVATE nodal_patchdb
      "-framework CoreFoundation" ${CMAKE_DL_LIBS})
    add_dependencies(nodal_clap_program_change_probe NativeNodalRmlProof_CLAP)
    set(_nodal_pc_au_args)
    if(TARGET native_nodal_au_browser_probe AND TARGET NativeNodalRmlProof_AU)
      set(_nodal_pc_au_args --au-probe "$<TARGET_FILE:native_nodal_au_browser_probe>"
                            --au "$<TARGET_FILE:NativeNodalRmlProof_AU>")
    endif()
    add_test(NAME nodal_program_change_routing
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_program_change_routing.py
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:nodal_pm_register_folder>"
                     "$<TARGET_FILE:NativeNodalRmlProof_CLAP>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/program-change-scratch"
                     ${_nodal_pc_au_args})
    set_tests_properties(nodal_program_change_routing PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS "patchdb;browser;rom")
  endif()
  # Cmd/Shift/right clicks as AppKit delivers them into the AU editor's browser
  if(APPLE AND TARGET nodal_clap_program_change_probe AND TARGET native_nodal_au_browser_probe AND TARGET NativeNodalRmlProof_AU)
    add_test(NAME native_nodal_au_browser_modifiers
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-browser-modifiers-scratch")
    set_tests_properties(native_nodal_au_browser_modifiers PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
    # a row dragged onto Favourites as AppKit delivers a drag (down, dragged moves, up)
    add_test(NAME native_nodal_au_browser_drag
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-browser-drag-scratch" --mode drag)
    set_tests_properties(native_nodal_au_browser_drag PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
    # a bank file dropped from outside onto User and onto Data Sources, through the view's drop target
    add_test(NAME native_nodal_au_browser_file_drop
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-browser-file-drop-scratch" --mode file-drop)
    set_tests_properties(native_nodal_au_browser_file_drop PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
    # part A dragged onto part B and a part's right-click menu, as AppKit delivers them
    add_test(NAME native_nodal_au_browser_parts
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-browser-parts-scratch" --mode parts)
    set_tests_properties(native_nodal_au_browser_parts PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
    # Store into the database's user banks: a new bank, recall from it, overwrite with Program and Performance
    add_test(NAME native_nodal_au_browser_store
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-browser-store-scratch" --mode store)
    set_tests_properties(native_nodal_au_browser_store PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
    # A knob edit, then a patch-database recall with no audio between them
    # (a stopped DAW): the recalled patch must win, as in the original.
    add_test(NAME native_nodal_au_recall_order
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_browser_modifiers.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-recall-order-scratch" --mode recall-order)
    set_tests_properties(native_nodal_au_recall_order PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui")
  endif()
  # Locks and links chosen from the parameter menu, watched on the host parameters
  if(APPLE AND TARGET nodal_clap_program_change_probe AND TARGET native_nodal_au_browser_probe AND TARGET NativeNodalRmlProof_AU)
    add_test(NAME native_nodal_au_regions
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_regions.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-regions-scratch")
    set_tests_properties(native_nodal_au_regions PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;browser;au;gui;editor")
  endif()
  # MIDI Learn chosen from the parameter menu and driven by AppKit events
  if(APPLE AND TARGET nodal_clap_program_change_probe AND TARGET native_nodal_au_browser_probe AND TARGET NativeNodalRmlProof_AU)
    add_test(NAME native_nodal_au_midi_learn
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_midi_learn.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:nodal_clap_program_change_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-midi-learn-scratch")
    set_tests_properties(native_nodal_au_midi_learn PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;au;gui;editor;midi-learn")
  endif()
  # The editor scale menu and its persistence as AppKit delivers a right-click
  if(APPLE AND TARGET native_nodal_au_browser_probe AND TARGET NativeNodalRmlProof_AU)
    add_test(NAME native_nodal_au_editor_scale
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_editor_scale.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-editor-scale-scratch")
    set_tests_properties(native_nodal_au_editor_scale PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;au;gui;editor")
    add_test(NAME native_nodal_au_settings
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_au_settings.py
                     "$<TARGET_FILE:native_nodal_au_browser_probe>"
                     "$<TARGET_FILE:NativeNodalRmlProof_AU>"
                     --scratch "${CMAKE_CURRENT_BINARY_DIR}/au-settings-scratch")
    set_tests_properties(native_nodal_au_settings PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rmlui;au;gui;editor;settings")
  endif()
  if(TARGET native_nodal_au_browser_probe)
    target_link_libraries(native_nodal_au_browser_probe PRIVATE nodal_pm_register)
    target_compile_definitions(native_nodal_au_browser_probe PRIVATE NODAL_PM_REGISTER=1)
  endif()

  # no framework in the database build: no framework link, no framework namespace references in its sources, no framework symbol in the binary
  file(GLOB NODAL_PATCHDB_SOURCES "${NODAL_PATCHDB_ROOT}/patchdb/*.cpp" "${NODAL_PATCHDB_ROOT}/patchdb/*.h"
    "${NODAL_PATCHDB_ROOT}/patchmanager/patchmanager.cpp" "${NODAL_PATCHDB_ROOT}/patchmanager/patchmanager.h"
    "${NODAL_PATCHDB_ROOT}/patchmanager/state.cpp" "${NODAL_PATCHDB_ROOT}/programChangeRouter.cpp")
  add_test(NAME nodal_patchdb_juce_free
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
                   "$<TARGET_FILE:nodal_patchdb_test>"
                   --source ${CMAKE_CURRENT_SOURCE_DIR}/test_nodal_patchdb.cpp
                   --extra-source ${NODAL_PATCHDB_SOURCES}
                     "${N2X_ROOT}/source/framework/baseLib/json.cpp"
                     "${N2X_ROOT}/source/claudia/n2x/n2xJucePlugin/n2xPatchDbLogic.cpp"
                   --symbols)
  set_tests_properties(nodal_patchdb_juce_free PROPERTIES TIMEOUT 60 LABELS "patchdb;browser")

  # The P0 baseline patch manager UI on Pulp's RmlUi (source/framework/pulp/pulpPatchManagerUi/README.md):
  # generic across Usual Suspects products, thin over the upstream PatchManager.
  if(TARGET RmlUi::Core)
    file(GLOB NODAL_PM_UI_SOURCES CONFIGURE_DEPENDS
      "${NODAL_PM_UI_DIR}/*.cpp"
      "${NODAL_PM_UI_DIR}/*.h")
    add_library(pulp_patchmanager_ui STATIC ${NODAL_PM_UI_SOURCES}
      "${N2X_ROOT}/source/framework/juce/jucePluginEditorLib/patchmanager/types.cpp")
    target_include_directories(pulp_patchmanager_ui PUBLIC
      "${NODAL_PM_UI_DIR}")
    target_link_libraries(pulp_patchmanager_ui PUBLIC nodal_patchdb RmlUi::Core)

    if(TARGET Pulp::view-rmlui)
      add_executable(pulp_patchmanager_ui_test test_pulp_patchmanager_ui.cpp)
      target_compile_features(pulp_patchmanager_ui_test PRIVATE cxx_std_20)
      target_include_directories(pulp_patchmanager_ui_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${N2X_INC})
      target_link_libraries(pulp_patchmanager_ui_test PRIVATE pulp_patchmanager_ui Pulp::view-rmlui)
      add_test(NAME pulp_patchmanager_ui
               COMMAND pulp_patchmanager_ui_test
                       --scratch "${CMAKE_CURRENT_BINARY_DIR}/patchmanager-ui-scratch"
                       --plugin-data "${NODAL_RML_SHARED_DIR}")
      set_tests_properties(pulp_patchmanager_ui PROPERTIES TIMEOUT 120 LABELS "patchdb;browser;rmlui")
    endif()
  endif()
else()
  set(NODAL_PATCHDB_AVAILABLE OFF)
  message(STATUS "Nodal patch database: OFF, ${N2X_ROOT} lacks the baseLib patches "
                 "(point N2X_ROOT at a gearmulator-pulp checkout that carries patches/upstream)")
endif()

# Every shipping bundle is framework-free: no framework dylib, no framework namespace references in the product
# source, and no framework namespace symbol in the binary (a statically linked framework leaves
# thousands). The control runs the same census on the installed original, a framework
# build, and must fail; it is registered only where the original is installed.
if(APPLE)
  foreach(_nodal_bundle IN ITEMS NativeNodalProof_CLAP NativeNodalProof_AU NativeNodalProof_VST3
      NativeNodalRmlProof_CLAP NativeNodalRmlProof_AU NativeNodalRmlProof_VST3)
    if(TARGET ${_nodal_bundle})
      add_test(NAME nodal_juce_free_${_nodal_bundle}
               COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
                       "$<TARGET_FILE:${_nodal_bundle}>" --symbols)
      set_tests_properties(nodal_juce_free_${_nodal_bundle} PROPERTIES TIMEOUT 120 LABELS "juce-free")
    endif()
  endforeach()
  set(NODAL_ORIGINAL_EXECUTABLE "/Library/Audio/Plug-Ins/Components/NodalRed2x.component/Contents/MacOS/NodalRed2x"
	CACHE FILEPATH "Installed original plug-in, the framework-free census control")
  if(EXISTS "${NODAL_ORIGINAL_EXECUTABLE}")
    add_test(NAME nodal_juce_free_control_original
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_juce_free_target.py
                     "${NODAL_ORIGINAL_EXECUTABLE}" --symbols)
    set_tests_properties(nodal_juce_free_control_original PROPERTIES WILL_FAIL TRUE TIMEOUT 120 LABELS "juce-free")
  endif()
endif()

# Pure-Python contract and regression tests; none needs a ROM, a GUI session or
# a built plug-in. (The GUI/ROM-driven harnesses are listed with their reason in
# check_test_registration.py.)
foreach(py_test IN ITEMS manifest manifest_scan_scope performance_manifest
    native_bridge variable_block_bridge part_control_event reaper_clap_readiness
    macos_host_preflight)
  add_test(NAME native_nodal_py_${py_test}
           COMMAND ${Python3_EXECUTABLE}
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_${py_test}.py
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(native_nodal_py_${py_test} PROPERTIES TIMEOUT 120)
endforeach()

# Every product test source must run in the production configuration or be
# allowlisted with a reason, so a test cannot silently drop out of the lane.
add_test(NAME native_nodal_test_registration
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/check_test_registration.py
                 ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME native_nodal_test_registration_self_test
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/check_test_registration.py --self-test)

# Tests load Homebrew's FreeType/libpng through the fallback path only.
# DYLD_LIBRARY_PATH would make ImageIO resolve its private libPng to Homebrew's
# copy and fault on the first PNG decode, so it must never be set for tests.
if(APPLE)
  get_directory_property(_nodal_all_tests TESTS)
  foreach(_nodal_test IN LISTS _nodal_all_tests)
    set_property(TEST ${_nodal_test} APPEND PROPERTY ENVIRONMENT
      "DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib:/usr/local/lib:/usr/lib")
    # GUI/ROM-backed tests (label "gui" or "rom") skip with 77 without a ROM.
    # When an operator ROM is configured, hand them its path so a local ctest
    # runs them. The path only enters the test environment: it is never written
    # into source or a package.
    get_test_property(${_nodal_test} LABELS _nodal_test_labels)
    if(NODAL_ROM AND _nodal_test_labels MATCHES "(^|;)(gui|rom)(;|$)")
      set_property(TEST ${_nodal_test} APPEND PROPERTY ENVIRONMENT
        "PULP_NODAL_ROM=${NODAL_ROM}")
    endif()
  endforeach()
endif()

# The patch manager opens the database it shares with the original plug-in
# (~/Documents/The Usual Suspects/NodalRed2x/patchmanager/) wherever a
# processor is created. No test may read or write that folder, nor the port's
# browser configuration: every test gets a scratch data folder in the build
# tree instead.
get_directory_property(_nodal_all_tests TESTS)
foreach(_nodal_test IN LISTS _nodal_all_tests)
  set_property(TEST ${_nodal_test} APPEND PROPERTY ENVIRONMENT
    "TUS_DATA_FOLDER=${CMAKE_CURRENT_BINARY_DIR}/test-user-data/"
    "PULP_NODAL_PM_CONFIG_PATH=${CMAKE_CURRENT_BINARY_DIR}/test-user-data/patchmanager-ui.v1")
endforeach()
