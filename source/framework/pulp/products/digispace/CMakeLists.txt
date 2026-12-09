# DigiSpace (the RE-3): the product's own processor, controller and editor as a Pulp AU v2 music effect, VST3 and CLAP
# through the effect product function (products/effects/PulpEffect.cmake).

include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeDigiSpaceMetal
	NAME "DigiSpace (Pulp)" BUNDLE "com.pulp.importer.native-digispace-metal" CODE Ndgs
	UID "0x3d81f6a2,0x5c0e47b9,0xa4129e60,0x71b8c3d4"
	PRODUCT "DigiSpace" FOURCC Tdgs LIB digiSpaceLib DATA digiSpaceJucePlugin_BinaryData
	DIRS source/ronaldo/digispace/digiSpaceJucePlugin IN "Input" OUT "Output" TAIL 10.0)
