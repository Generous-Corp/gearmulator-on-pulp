# gearmulator (Pulp)

**Unofficial** builds of the gearmulator instruments and effects for macOS, made with [Pulp](https://github.com/Generous-Corp/pulp), an open-source audio plug-in framework (MIT license).

## Thank you

[gearmulator](https://github.com/dsp56300/gearmulator) is the work of [The Usual Suspects](https://theusualsuspects.io): faithful emulations of classic synthesizers, open source and beautifully made. All credit for the instruments and their sound goes to them. The official releases are the ones I would encourage most folks to use: https://github.com/dsp56300/gearmulator

**These builds are not made, endorsed or supported by The Usual Suspects.**

## Why

We wanted to see whether Pulp could build something ambitious without compromise. It also enables these plug-ins tp be built on more than one DSP framework. While we likely won't maintain them long term, but the source is here for anyone who wants to continue.

Along the way this project inspired bringing [RmlUi](https://mikke89.github.io/RmlUiDoc/) support to Pulp, so [gearmulator's skins](https://theusualsuspects.io/docs/rmlui-skinning) are supported.

## What's included

Signed and notarized Audio Unit, VST3 and CLAP for macOS 13.4 or later, Apple Silicon and Intel.

- Instruments: Osirus, OsTIrus, Xenia, Vavra, JE8086, Jade, NodalRed2x
- Effects: the FX versions of the synths, CandyVerb, DigiSpace, OL-3S, Triplex-R/D/X 330

88emu is not included yet.

The plug-ins install next to the official ones and don't replace them. You need your own ROMs, in the same place the official plug-ins use.

The FX versions process audio the way the original hardware did, so the synth has to be set up to use its input. For example, JE8086FX needs 8080 mode with Voice Mod switched on. The manufacturer's manual for each synth explains how.

## Performance

In informal tests on Apple Silicon, some plug-ins open their editors faster, use less memory with the editor open, and load faster than the official macOS builds, and CandyVerb uses less CPU. These need more testing to confirm. Your results will vary.

## Problems

Please open an issue here, not with the gearmulator authors. If something turns out to be in gearmulator itself, we'll pass it on.

## Uninstalling

Run Uninstall-gearmulator-Pulp.pkg from the release page, or quit your music software and move the "(Pulp)" plug-ins from ~/Library/Audio/Plug-Ins (Components, VST3, CLAP) to the Trash.

## Building

See BUILDING.md.

## License

gearmulator is licensed under the GNU General Public License version 3, and so are these builds, which are a modified version of it (LICENSE.md). The full source for each release, including the build and installer scripts, is attached to its release page. Third-party licenses are listed in NOTICE and inside each plug-in.

Pulp is a separate project under the MIT license and is used here as a library.

These builds are by Generous Corp and come with NO WARRANTY, to the extent permitted by law.
