# Native OsTIrus Metal: OsTIrus's processor (virusJucePlugin and the product's sources, unchanged) as a Pulp AU v2 instrument,
# aumu Ntip PImp, through the format adapter (products/virus/VirusAu.cmake)

include(${GM_PULP_DIR}/products/virus/VirusAu.cmake)
gm_pulp_virus_au(NativeOsTIrusMetal "OsTIrus (Pulp)" Ntip source/axel/osTIrusJucePlugin osTIrusJucePlugin_BinaryData Ttip OsTIrus native-ostirus-metal skins/TrancyTI VirusTI_Trancy.rml)
# from the original's surface: Ch 1 Filter 1 Cutoff and Ch 1 Chorus/Speed are meta parameters, Ch 1 Sub Oscillator Waveform Shape is Boolean, Ch 1 LFO 2 > Cutoff 1 neither,
# Ch 1 Oscillator 1 Sync has two states but is continuous, so Generic
if(COMMAND gm_pulp_au_parameter_traits_test)
	gm_pulp_au_parameter_traits_test(NativeOsTIrusMetal NativeOsTIrusMetalAUFactory Ntip 1557082872:1:0 1406327277:1:0 1557082846:0:2 1557083004:0:0 1557082818:0:0)
endif()

# OsTIrusFX: the same processor as an effect (aumf Ntif PImp; the original's FX build: one stereo input, one stereo output)
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeOsTIrusFXMetal
	NAME "OsTIrusFX (Pulp)" BUNDLE "com.pulp.importer.native-ostirusfx-metal" CODE Ntif
	UID "0x4c8e91b2,0xa63d5f07,0x19e2b8c4,0x7d05a3f1"
	PRODUCT "OsTIrusFX" FOURCC Ttif LIB virusLib DATA osTIrusJucePlugin_BinaryData
	DIRS source/axel/virusJucePlugin source/axel/osTIrusJucePlugin IN "Input" OUT "Output" TAIL 0.0
	DEFINES GM_FX_HOST_WRITES=500.0
	EXCLUDE "(Juce|serverPlugin)\\.cpp$" SOURCES_EXTRA ${GM_PULP_DIR}/products/virus/partsPulp.cpp INCLUDES ${CMAKE_SOURCE_DIR}/source/axel
	SURFACE kGmSynthFxAuSurface)
