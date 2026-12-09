# Building

This is how the plug-ins are built. It is enough to rebuild them from this repository. The installer, its
scripts and the build tooling are in the source archive attached to each release.

## What you need

macOS 13.4 or later, Xcode with Apple Clang, CMake 3.25 or later, Ninja and Python 3.

## The Pulp SDK

The plug-ins link the [Pulp](https://github.com/Generous-Corp/pulp) SDK, version and source commit pinned in
`source/framework/pulp/pulp-sdk.version`:

- version 1.287.5, [release](https://github.com/Generous-Corp/pulp/releases/tag/v1.287.5)
- source commit [8887128ccde2589ab8733daa3254ab40f4c79de2](https://github.com/Generous-Corp/pulp/commit/8887128ccde2589ab8733daa3254ab40f4c79de2)

Download the release tarball for your Mac (`pulp-sdk-darwin-arm64.tar.gz` for Apple Silicon,
`pulp-sdk-darwin-x64.tar.gz` for Intel), check it against the sha256 in `pulp-sdk.version`, and unpack it.
Pass its `pulp-sdk` folder as `GM_PULP_SDK_DIR`. The configure step refuses any other SDK version.

## Check out the dependencies

```sh
git submodule update --init --recursive
```

## Configure and build one product

`CMakePresets.json` has a configure and a build preset for each product and architecture, named
`<product>-arm64` and `<product>-x86_64`. The products are `candyverb`, `digispace`, `jade`, `je8086`,
`nodalred2x`, `ol3s`, `osirus`, `ostirus`, `sxx330` (the three Triplex plug-ins), `vavra` and `xenia`. A product's
preset also builds its FX version. Point the presets at the SDK with an environment variable and build:

```sh
export GM_PULP_SDK_DIR=/path/to/pulp-sdk
cmake --preset osirus-arm64
cmake --build --preset osirus-arm64
```

The build puts the Audio Unit, VST3 and CLAP bundles of the product under `build/osirus-arm64`. For Intel, use the
`pulp-sdk-darwin-x64.tar.gz` SDK and the `-x86_64` presets, in their own build folders. A universal plug-in is the
two builds combined.

## ROMs

The plug-ins need ROMs you supply; none are in this repository. Tests that need a ROM are labelled `rom`:
`ctest --test-dir build --output-on-failure -LE rom` runs the others.
