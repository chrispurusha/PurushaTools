# Building PurushaTools

On a Mac with macOS 12 or later, Apple silicon or Intel:

1. Install Apple's command line tools, `xcode-select --install`, and CMake, for example with [Homebrew](https://brew.sh): `brew install cmake`
2. Put [SynthLib](https://github.com/chrispurusha/SynthLib) beside this repository. It draws the windows, and its own [build notes](https://github.com/chrispurusha/SynthLib/blob/main/Docs/build.md) say what it needs.
3. Run the tool's own `./do-build`, which builds it and installs it in Applications.

```
git clone --recurse-submodules https://github.com/chrispurusha/SynthLib.git
git clone https://github.com/chrispurusha/PurushaTools.git
cd PurushaTools/DiskSweep
./do-build
```

`./do-build --no-install` only builds, into `build/`. `./do-release`, in this folder, makes the `.dmg` of a release.
