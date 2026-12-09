# Configure check for gm_pulp_settings_backend: a stand-in Pulp::state whose include folder (FAKE_INCLUDE) has or
# lacks pulp/state/xml_properties_file.hpp. With it configure prints the backend; without it configure fails.
cmake_minimum_required(VERSION 3.15)
project(settingsBackendCheck NONE)
set(GM_PULP_SDK_EXPECTED_version "check")
set(GM_PULP_SDK_DIR "${FAKE_INCLUDE}")
add_library(Pulp::state INTERFACE IMPORTED)
set_target_properties(Pulp::state PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${FAKE_INCLUDE}")
include(${CMAKE_CURRENT_LIST_DIR}/../../PulpSettingsBackend.cmake)
gm_pulp_settings_backend()
