# Triplex-R-330, Triplex-D-330 and Triplex-X-330 (the SRV, SDE and SDX-330): one shared base (source/ronaldo/sxx330/
# sxxJucePlugin: processor, controller, editor, LCD, patch manager) and a descriptor and skin for each model, as Pulp AU v2
# music effects, VST3 and CLAP through the effect product function (products/effects/PulpEffect.cmake). Their tail is
# infinite, as the originals'.

include(${GM_PULP_DIR}/products/effects/PulpEffect.cmake)
set(_sxxBase source/ronaldo/sxx330/sxxJucePlugin)
gm_pulp_effect(NativeTriplexR330Metal
	NAME "Triplex-R-330 (Pulp)" BUNDLE "com.pulp.importer.native-triplex-r-330-metal" CODE Nsrv
	UID "0x1f5c8e03,0xb47a2d96,0x60e9c1f4,0x3a8d7b52"
	PRODUCT "Triplex-R-330" FOURCC Tsrv LIB sxxLib DATA srv330JucePlugin_BinaryData
	DIRS ${_sxxBase} source/ronaldo/sxx330/srv330JucePlugin IN "Input" OUT "Out AB" TAIL -1)
gm_pulp_effect(NativeTriplexD330Metal
	NAME "Triplex-D-330 (Pulp)" BUNDLE "com.pulp.importer.native-triplex-d-330-metal" CODE Nsde
	UID "0xd2a6094e,0x57c3f81b,0x8b1e46a0,0xe9740c3d"
	PRODUCT "Triplex-D-330" FOURCC Tsde LIB sxxLib DATA sde330JucePlugin_BinaryData
	DIRS ${_sxxBase} source/ronaldo/sxx330/sde330JucePlugin IN "Input" OUT "Out AB" TAIL -1)
gm_pulp_effect(NativeTriplexX330Metal
	NAME "Triplex-X-330 (Pulp)" BUNDLE "com.pulp.importer.native-triplex-x-330-metal" CODE Nsdx
	UID "0x48e0b71a,0x9c2d5f63,0x17a8e3c9,0xf6b4d025"
	PRODUCT "Triplex-X-330" FOURCC Tsdx LIB sxxLib DATA sdx330JucePlugin_BinaryData
	DIRS ${_sxxBase} source/ronaldo/sxx330/sdx330JucePlugin IN "Input" OUT "Out AB" TAIL -1)
