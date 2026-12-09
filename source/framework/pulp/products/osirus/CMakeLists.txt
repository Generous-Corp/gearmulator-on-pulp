# Native Osirus Metal: Osirus's processor (virusJucePlugin and the product's sources, unchanged) as a Pulp AU v2 instrument,
# aumu NusV PImp, through the format adapter (products/virus/VirusAu.cmake)

include(${GM_PULP_DIR}/products/virus/VirusAu.cmake)
gm_pulp_virus_au(NativeOsirusMetal "Osirus (Pulp)" NusV source/axel/osirusJucePlugin osirusJucePlugin_BinaryData TusV Osirus native-osirus-metal skins/Galaxpel VirusC_Galaxpel.rml)
# from the original's surface: Ch 1 Cutoff2 is a meta parameter, Ch 1 Suboscillator Shape is Boolean (unit 2), Ch 1 Cutoff neither,
# Ch 1 Osc2 Sync has two states but is continuous, so Generic
if(COMMAND gm_pulp_au_parameter_traits_test)
	gm_pulp_au_parameter_traits_test(NativeOsirusMetal NativeOsirusMetalAUFactory NusV 1557082873:1:0 1557082846:0:2 1557082872:0:0 1557082818:0:0)
endif()

# OsirusFX: the same processor as an effect (aumf Nusf PImp; the original's FX build: one stereo input, one stereo output)
include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeOsirusFXMetal
	NAME "OsirusFX (Pulp)" BUNDLE "com.pulp.importer.native-osirusfx-metal" CODE Nusf
	UID "0xfc329d4d,0x2cdf1294,0x7a1b3c5e,0x31d9e0a7"
	PRODUCT "OsirusFX" FOURCC TusF LIB virusLib DATA osirusJucePlugin_BinaryData
	DIRS source/axel/virusJucePlugin source/axel/osirusJucePlugin IN "Input" OUT "Output" TAIL 0.0
	EXCLUDE "(Juce|serverPlugin)\\.cpp$" SOURCES_EXTRA ${GM_PULP_DIR}/products/virus/partsPulp.cpp INCLUDES ${CMAKE_SOURCE_DIR}/source/axel
	SURFACE kGmSynthFxAuSurface)
