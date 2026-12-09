# CandyVerb (the DEP-5): the product's own processor, controller and editor as a Pulp AU v2 music effect, VST3 and CLAP
# through the effect product function (products/effects/PulpEffect.cmake).

include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeCandyVerbMetal
	NAME "CandyVerb (Pulp)" BUNDLE "com.pulp.importer.native-candyverb-metal" CODE Ncvb
	UID "0x7c3a91e4,0x1b5f4d20,0x9a60c8f3,0x2e47d1b5"
	PRODUCT "CandyVerb" FOURCC Tcvb LIB candyVerbLib DATA candyVerbJucePlugin_BinaryData
	DIRS source/ronaldo/candyverb/candyVerbJucePlugin IN "Input" OUT "Output" TAIL 100.0)
