# Afterimage

Afterimage is a desktop photo catalog and editor. It groups RAW originals with companion files and develops supported RAW files from native sensor data. Each photo has a default edit variant and can have virtual copies with independent exposure, rendered-RGB white balance, highlights and shadows, master tone curves, saturation and vibrance, non-destructive crops, straightening, and quarter-turn rotation. SQLite stores the edits and the source interpretation. Library Details discovers JPEG EXIF, IPTC, and XMP, plus make, model, and capture time from native RAW Assets. Library filters use persisted metadata. Variants share the photo's source files, and JPEG export creates a new file.

## Requirements

- **Windows:** Standalone [Visual Studio Build Tools](https://learn.microsoft.com/en-us/visualstudio/releases/2022/release-history#evergreen-bootstrappers) with the MSVC v142 x86/x64 toolset and a Windows SDK. An existing Visual Studio installation with those components also works. The optional developer menu runs on Windows 11.
- **Linux:** GCC with C++17 support and the development package for libuuid, such as `uuid-dev` on Ubuntu.
- **Both:** CMake 3.17 or later, Ninja, Git, and a matching shared QtBase 5.15.19 SDK with Qt Widgets and JPEG support. First configure downloads the pinned dependencies.

See [compatibility](docs/compatibility.md) for the supported build and runtime matrix and Qt setup.

## Build and run

### Windows

Run `DevTools.bat` on Windows 11 to configure your tools, build, and test. See the [developer tools guide](docs/dev-tools.md).

For a manual build, open Command Prompt in the project root. Set the Build Tools and Qt paths for your machine. For x86, use `x64_x86`, the x86 Qt prefix, and a different build directory.

```bat
call "C:\path\to\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.29
set "QT_PREFIX=C:\path\to\qtbase-x64"
cmake -S . -B out/build/windows-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%QT_PREFIX%"
cmake --build out/build/windows-x64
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
cmake --build out/build/linux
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
