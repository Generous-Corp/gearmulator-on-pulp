# OL-3S (the SE-70): the product's own processor, controller and editor as a Pulp AU v2 music effect, VST3 and CLAP
# through the effect product function (products/effects/PulpEffect.cmake). Its tail is infinite (-1), as the original's.

include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
gm_pulp_effect(NativeOl3sMetal
	NAME "OL-3S (Pulp)" BUNDLE "com.pulp.importer.native-ol3s-metal" CODE Nol3
	UID "0x6a29d0c7,0x8e134b5f,0x42c7a1d8,0x95e3f60b"
	PRODUCT "OL-3S" FOURCC Tol3 LIB ol3sLib DATA ol3sJucePlugin_BinaryData
	DIRS source/ronaldo/ol3s/ol3sJucePlugin IN "In" OUT "Out" TAIL -1)
