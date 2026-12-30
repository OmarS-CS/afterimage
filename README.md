# Afterimage

Afterimage is a desktop photo catalog and editor. It groups RAW originals with companion files and develops supported RAW files from native sensor data. Each photo has a default edit variant and can have virtual copies with independent exposure, rendered-RGB white balance, highlights and shadows, master tone curves, saturation and vibrance, non-destructive crops, straightening, and quarter-turn rotation. SQLite stores the edits and the source interpretation. Library Details discovers JPEG EXIF, IPTC, and XMP, plus make, model, and capture time from native RAW Assets. Library filters use persisted metadata. Variants share the photo's source files, and JPEG export creates a new file.

## Supported builds

Afterimage targets **x64 only**. [0.1.0-alpha.1](https://github.com/OmarS-CS/afterimage/releases/tag/v0.1.0-alpha.1) is the final supported 32-bit Windows release. Its catalogs, Variants and recipes remain readable on x64.

- Windows 11 x64 builds use [Visual Studio Build Tools](https://learn.microsoft.com/en-us/visualstudio/releases/2022/release-history#evergreen-bootstrappers) or Visual Studio with the MSVC v142 x64 compiler and a Windows SDK. Windows 7 SP1 x64 remains a required runtime target for the tested Release binaries.
- Ubuntu 24.04 x64 builds use GCC 13 and the development package for libuuid (`uuid-dev`).
- Both platforms require C++17, CMake 3.17 or later, Ninja, Git and a matching shared x64 QtBase 5.15.19 SDK with Qt Widgets and JPEG support. First configure downloads the pinned dependencies.

See [compatibility](docs/compatibility.md) for the supported build and runtime matrix and Qt setup.

## Build and run

### Windows

Run `DevTools.bat` on Windows 11 to configure your tools, build, and test. See the [developer tools guide](docs/dev-tools.md).

For a manual build, open Command Prompt in the project root. Set the Build Tools and x64 Qt paths for your machine.

```bat
call "C:\path\to\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.29
set "QT_PREFIX=C:\path\to\qtbase-x64"
cmake -S . -B out/build/windows-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%QT_PREFIX%"
cmake --build out/build/windows-x64 --parallel 2
pushd out\build\windows-x64
ctest --output-on-failure
popd
set "PATH=%QT_PREFIX%\bin;%PATH%"
set "QT_PLUGIN_PATH=%QT_PREFIX%\plugins"
out\build\windows-x64\afterimage.exe
```

### Linux

```sh
qt="$HOME/path/to/qtbase-install"
cmake -S . -B out/build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$qt"
cmake --build out/build/linux --parallel 2
(cd out/build/linux && ctest --output-on-failure)
QT_PLUGIN_PATH="$qt/plugins" ./out/build/linux/afterimage
```

To build without the test executables, add `-DAFTERIMAGE_BUILD_TESTS=OFF` at configure time.
For a backend-only build without Qt or LibRaw, use a separate build directory and add
`-DAFTERIMAGE_BUILD_DESKTOP=OFF`.

## Contributing

Start with the [contributor guide](docs/index.md) and [architecture](docs/architecture.md).

## License

Afterimage is licensed under [Apache 2.0](LICENSE). See [third-party notices](THIRD_PARTY_NOTICES.md) for bundled dependencies.
