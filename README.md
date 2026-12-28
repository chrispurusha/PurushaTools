# PurushaTools

Small stand-alone tools for macOS, written in C, one folder each.

| | |
|---|---|
| [DiskSweep](DiskSweep) | Finds duplicate files and folders, whatever they are called, what takes the most space, and what old applications left behind, to move or delete |

## Building

There are no downloads yet: build it yourself, on a Mac with macOS 12 or later, Apple silicon or Intel.

1. Install Apple's command line tools, `xcode-select --install`, and CMake, for example with [Homebrew](https://brew.sh): `brew install cmake`
2. Put [SynthLib](https://github.com/chrispurusha/SynthLib) beside this repository. It draws the windows, and its own [build notes](https://github.com/chrispurusha/SynthLib/blob/main/Docs/build.md) say what it needs.
3. Run the tool's own `./do-build`, which builds it and installs it in Applications.

```
git clone --recurse-submodules https://github.com/chrispurusha/SynthLib.git
git clone https://github.com/chrispurusha/PurushaTools.git
cd PurushaTools/DiskSweep
./do-build
```

`./do-build --no-install` only builds, into `build/`.

## Licence

GPL v3 or later: [LICENSE](LICENSE), with what is linked in listed in [THIRD_PARTY.md](THIRD_PARTY.md). There is no warranty of any kind: you use these tools at your own risk.
