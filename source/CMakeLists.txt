cmake_minimum_required(VERSION 3.15)

option(${CMAKE_PROJECT_NAME}_SYNTH_OSIRUS "Build Osirus" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_OSTIRUS "Build OsTIrus" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_VAVRA "Build Vavra" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_XENIA "Build Xenia" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_NODALRED2X "Build NodalRed2x" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_JE8086 "Build JE-8086" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_88EMU "Build 88Emu" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_SXX330 "Build Triplex-R-330, Triplex-D-330 and Triplex-X-330" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_OL3S "Build OL-3S" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_CANDYVERB "Build CandyVerb" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_DIGISPACE "Build DigiSpace" on)
option(${CMAKE_PROJECT_NAME}_SYNTH_JADE "Build Jade and Jade FX" on)
option(${CMAKE_PROJECT_NAME}_COMPONENT_DSPBRIDGE "Build the DSPBridge server" on)

# ----------------- Add our cmake scripts to IDE

set(TUS_CMAKE_SCRIPTS
	cmake/base.cmake
	cmake/changelog.cmake
	cmake/exporttarget.cmake
	cmake/findasio.cmake
	cmake/findvst2.cmake
	cmake/macsetup.cmake
	cmake/macsetup.command.in
	cmake/runAuValidation.cmake
	cmake/skins.cmake
	cmake/skins.h.in
	cmake/xcodeversion.cmake
)
# the plug-in framework's scripts, which only the plug-in build reads
if(${CMAKE_PROJECT_NAME}_BUILD_JUCEPLUGIN)
	list(APPEND TUS_CMAKE_SCRIPTS cmake/juce.cmake cmake/juceModules.cmake)
endif()
add_custom_target(cmakeScripts SOURCES ${TUS_CMAKE_SCRIPTS})

# ----------------- Processor cores

set(ASMJIT_STATIC TRUE)
set(ASMJIT_NO_INSTALL TRUE)
set(BUILD_SHARED_LIBS OFF)

add_subdirectory(cpu)

# ----------------- Third party libraries

add_subdirectory(3rdparty)

include(cmake/macsetup.cmake)
include(cmake/skins.cmake)
include(cmake/exporttarget.cmake)
include(cmake/changelog.cmake)

# ----------------- Try to install VST2 SDK

include(cmake/findvst2.cmake)

# ----------------- Try to install ASIO SDK

include(cmake/findasio.cmake)

# ----------------- The plug-in framework (the plug-in build only)

set_property(GLOBAL PROPERTY USE_FOLDERS YES)
if(${CMAKE_PROJECT_NAME}_BUILD_JUCEPLUGIN)
	include(cmake/juceModules.cmake)
endif()

# ----------------- Framework: the libraries and tools all products share

add_subdirectory(framework)

if(${CMAKE_PROJECT_NAME}_BUILD_JUCEPLUGIN)
	include(cmake/juce.cmake)
endif()

# ----------------- Products, one folder per manufacturer

add_subdirectory(axel)
add_subdirectory(waldi)
add_subdirectory(claudia)
add_subdirectory(ronaldo)

# ----------------- Installer

option(${CMAKE_PROJECT_NAME}_BUILD_INSTALLER "Build TUS Plugin Manager" on)
if(${CMAKE_PROJECT_NAME}_BUILD_INSTALLER AND ${CMAKE_PROJECT_NAME}_BUILD_JUCEPLUGIN)
	add_subdirectory(framework/tools/installer)
endif()

# ----------------- additional frontends

# Plugin frontends that are not part of this tree's JUCE build, as a list of CMake
# files that are included once every library above exists. Empty by default, which
# changes nothing. A relative path is relative to the top-level source directory.
set(${CMAKE_PROJECT_NAME}_EXTRA_FRONTENDS "" CACHE STRING "CMake files of additional plugin frontends to include")

foreach(frontend IN LISTS ${CMAKE_PROJECT_NAME}_EXTRA_FRONTENDS)
	if(NOT IS_ABSOLUTE "${frontend}")
		set(frontend "${CMAKE_SOURCE_DIR}/${frontend}")
	endif()
	message(STATUS "Including frontend ${frontend}")
	include("${frontend}")
endforeach()
