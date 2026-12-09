cmake_minimum_required(VERSION 3.20)
project(pulp_rml_runtime_bootstrap LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Pulp SDK consumers already provide the admitted RmlUi/Lua targets. Reusing
# them is required when this compatibility probe is added to that graph;
# declaring another global Lua::Lua/RmlUi::* graph makes CMake fail at configure.
set(PULP_RML_RUNTIME_USES_EXISTING_RMLUI OFF)
if(TARGET RmlUi::RmlUi AND TARGET RmlUi::Lua AND TARGET Lua::Lua)
  set(PULP_RML_RUNTIME_USES_EXISTING_RMLUI ON)
endif()

# FetchContent accepts local source-directory overrides and disconnected modes
# that can silently replace the pinned compatibility inputs.  A private
# compatibility receipt must identify the actual upstream trees, so fail
# closed at configure time instead of producing an unprovable build.
foreach(_forbidden_override
        FETCHCONTENT_SOURCE_DIR_RMLUI
        FETCHCONTENT_SOURCE_DIR_LUA
        FETCHCONTENT_FULLY_DISCONNECTED
        FETCHCONTENT_UPDATES_DISCONNECTED)
  if(DEFINED ${_forbidden_override} AND
     NOT "${${_forbidden_override}}" STREQUAL "" AND
     NOT "${${_forbidden_override}}" STREQUAL "OFF")
    message(FATAL_ERROR
      "${_forbidden_override} is not permitted for the pinned RmlUi/Lua compatibility runtime")
  endif()
endforeach()

# Keep the runtime dependency explicit and reproducible. This is the upstream
# MIT fork used by the compatibility plan; no framework bridge is included.
if(NOT PULP_RML_RUNTIME_USES_EXISTING_RMLUI)
set(RMLUI_EXPECTED_PIN e5cedce766a111d0ce4abd38f32fcb56f293c326)
set(RMLUI_REPOSITORY https://github.com/dsp56300/RmlUi)
set(RMLUI_PIN "${RMLUI_EXPECTED_PIN}" CACHE STRING "Pinned RmlUi fork commit")
if(NOT RMLUI_PIN STREQUAL RMLUI_EXPECTED_PIN)
  message(FATAL_ERROR "RMLUI_PIN override is not permitted; expected ${RMLUI_EXPECTED_PIN}")
endif()
FetchContent_Declare(rmlui
  GIT_REPOSITORY ${RMLUI_REPOSITORY}.git
  GIT_TAG ${RMLUI_PIN}
  GIT_SHALLOW FALSE)

# Lua is fetched as source because the RmlUi Lua target expects a Lua::Lua
# target. The source list is deliberately explicit to keep the ABI visible.
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.4.7.tar.gz
  URL_HASH SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30)
FetchContent_MakeAvailable(lua)
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS "${lua_SOURCE_DIR}/src/*.c")
list(REMOVE_ITEM LUA_SOURCES "${lua_SOURCE_DIR}/src/lua.c" "${lua_SOURCE_DIR}/src/luac.c")
add_library(lua STATIC ${LUA_SOURCES})
target_compile_definitions(lua PRIVATE LUA_USE_POSIX)
target_include_directories(lua PUBLIC "${lua_SOURCE_DIR}/src")
add_library(Lua::Lua INTERFACE IMPORTED GLOBAL)
set_target_properties(Lua::Lua PROPERTIES
  INTERFACE_LINK_LIBRARIES lua
  INTERFACE_INCLUDE_DIRECTORIES "${lua_SOURCE_DIR}/src")
set(LUA_FOUND TRUE CACHE BOOL "" FORCE)
set(LUA_INCLUDE_DIR "${lua_SOURCE_DIR}/src" CACHE PATH "" FORCE)
set(LUA_LIBRARIES lua CACHE STRING "" FORCE)

set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_FONT_ENGINE freetype CACHE STRING "" FORCE)
set(RMLUI_LUA_BINDINGS ON CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS_LIBRARY lua CACHE STRING "" FORCE)
set(RMLUI_COMPILER_OPTIONS OFF CACHE BOOL "" FORCE)
set(RMLUI_THIRDPARTY_CONTAINERS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
find_package(Freetype REQUIRED)
find_package(PNG REQUIRED)
FetchContent_MakeAvailable(rmlui)
# The Gearmulator pin keeps one private core header under Source/Core while
# including it as Core/...; expose that directory without importing any
# Gearmulator code.
target_include_directories(rmlui_core PRIVATE "${rmlui_SOURCE_DIR}/Source")
target_include_directories(rmlui_debugger PRIVATE "${rmlui_SOURCE_DIR}/Source")
  target_include_directories(rmlui_lua PRIVATE "${rmlui_SOURCE_DIR}/Source")
endif()

add_library(pulp_rml_frame_recorder STATIC frame_recorder.cpp)
target_compile_features(pulp_rml_frame_recorder PRIVATE cxx_std_17)
if(PULP_RML_RUNTIME_USES_EXISTING_RMLUI)
  target_compile_definitions(pulp_rml_frame_recorder PUBLIC PULP_RML_RUNTIME_GLOBAL_API=1)
else()
  target_include_directories(pulp_rml_frame_recorder PRIVATE "${rmlui_SOURCE_DIR}/Source")
endif()
target_link_libraries(pulp_rml_frame_recorder PUBLIC RmlUi::RmlUi)

# Product publication is kept in a separate renderer-free target.  It is
# private/default-off and is not linked by any shipping AU/CLAP target.
add_library(pulp_rml_product_host_adapter INTERFACE)
target_include_directories(pulp_rml_product_host_adapter INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(pulp_rml_runtime_bootstrap main.cpp)
target_compile_features(pulp_rml_runtime_bootstrap PRIVATE cxx_std_17)
target_link_libraries(pulp_rml_runtime_bootstrap PRIVATE pulp_rml_frame_recorder)
target_link_libraries(pulp_rml_runtime_bootstrap PRIVATE PNG::PNG)
target_include_directories(pulp_rml_runtime_bootstrap PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT PULP_RML_RUNTIME_USES_EXISTING_RMLUI)
  target_include_directories(pulp_rml_runtime_bootstrap PRIVATE "${rmlui_SOURCE_DIR}/Source")
endif()
target_compile_definitions(pulp_rml_runtime_bootstrap PRIVATE
  PULP_RML_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixture"
  $<$<BOOL:${PULP_RML_RUNTIME_USES_EXISTING_RMLUI}>:PULP_RML_RUNTIME_GLOBAL_API=1>)

add_executable(pulp_rml_frame_recorder_test frame_recorder_test.cpp)
target_compile_features(pulp_rml_frame_recorder_test PRIVATE cxx_std_17)
target_link_libraries(pulp_rml_frame_recorder_test PRIVATE pulp_rml_frame_recorder)
if(NOT PULP_RML_RUNTIME_USES_EXISTING_RMLUI)
  target_include_directories(pulp_rml_frame_recorder_test PRIVATE "${rmlui_SOURCE_DIR}/Source")
endif()

add_executable(pulp_rml_product_host_adapter_test rml_product_host_adapter_test.cpp)
target_compile_features(pulp_rml_product_host_adapter_test PRIVATE cxx_std_17)
target_link_libraries(pulp_rml_product_host_adapter_test PRIVATE
  pulp_rml_product_host_adapter)

add_executable(pulp_rml_product_datamodel_publisher_test
  rml_product_datamodel_publisher_test.cpp)
target_compile_features(pulp_rml_product_datamodel_publisher_test PRIVATE cxx_std_17)
target_include_directories(pulp_rml_product_datamodel_publisher_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT PULP_RML_RUNTIME_USES_EXISTING_RMLUI)
  target_include_directories(pulp_rml_product_datamodel_publisher_test PRIVATE "${rmlui_SOURCE_DIR}/Source")
endif()
target_link_libraries(pulp_rml_product_datamodel_publisher_test PRIVATE
  pulp_rml_frame_recorder RmlUi::RmlUi)
target_compile_definitions(pulp_rml_product_datamodel_publisher_test PRIVATE
  PULP_RML_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixture"
  $<$<BOOL:${PULP_RML_RUNTIME_USES_EXISTING_RMLUI}>:PULP_RML_RUNTIME_GLOBAL_API=1>)

enable_testing()
add_test(NAME pulp_rml_runtime_bootstrap COMMAND pulp_rml_runtime_bootstrap)
add_test(NAME pulp_rml_frame_recorder_contract COMMAND pulp_rml_frame_recorder_test)
add_test(NAME pulp_rml_product_host_adapter_contract
  COMMAND pulp_rml_product_host_adapter_test)

# Renderer-neutral worker command contract. This target intentionally links no
# RmlUi, framework, or product/emulator code; it only proves bounded command
# publication and typed negative cases for the future opt-in host adapter.
add_executable(pulp_rml_worker_adapter_test nodal_rml_worker_adapter_test.cpp)
target_compile_features(pulp_rml_worker_adapter_test PRIVATE cxx_std_17)
target_include_directories(pulp_rml_worker_adapter_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME pulp_rml_worker_adapter_contract
  COMMAND pulp_rml_worker_adapter_test)
add_executable(pulp_rml_native_host_contract_test
  rml_native_host_contract_test.cpp)
target_compile_features(pulp_rml_native_host_contract_test PRIVATE cxx_std_17)
target_include_directories(pulp_rml_native_host_contract_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME pulp_rml_native_host_contract
  COMMAND pulp_rml_native_host_contract_test)
add_test(NAME pulp_rml_product_datamodel_publisher_contract
  COMMAND pulp_rml_product_datamodel_publisher_test)

include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/ProofAssertions.cmake")
pulp_enable_proof_assertions()
