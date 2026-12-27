# Compatibility

| Platform | Build or runtime |
| --- | --- |
| Windows 11 | MSVC v142, x86 and x64, Debug and Release |
| Windows 7 SP1 | Runtime validation for the Windows 11-tested x64 Release build |
| Ubuntu 24.04 x64 | GCC 13, Debug and Release |

These platforms define the full compatibility matrix for milestone and release qualification. The [validation policy](testing.md#validation-policy-going-forward) specifies the default checks for individual features and when additional configurations must be exercised.

Use C++17, CMake 3.17 or later, Ninja, and shared QtBase 5.15.19. Expat 2.11.0 requires the CMake floor. The desktop uses LibRaw 0.22.3 as a shared library. Optional LibRaw integrations such as RawSpeed, the Adobe DNG SDK, and OpenMP are disabled. [Main dependency pins](../CMakeLists.txt) · [Metadata pins](metadata.md#parser-and-limits)

The color adapter statically links the base LittleCMS 2.19 engine. On Linux, colord discovery uses the optional `gdbus` runtime client. X11 and XRandR development files optionally enable the XCB session profile reader, which uses the host's X11 runtime libraries. The sRGB fallback is built in. [Color management](color-management.md)

The pinned SQLite 3.54.1 amalgamation builds with `SQLITE_ENABLE_FTS5`. Afterimage registers its tokenizer in the Qt-free adapter. [Descriptive search](descriptive-search.md)

## Windows toolchain

With [standalone Visual Studio Build Tools](https://learn.microsoft.com/en-us/visualstudio/releases/2022/release-history#evergreen-bootstrappers), select the **Desktop development with C++** workload. Include **MSVC v142 - VS 2019 C++ x64/x86 build tools (v14.29)** and a Windows SDK. CMake and Ninja can come from the C++ CMake tools component or from standalone installations. See [Microsoft's Build Tools components](https://learn.microsoft.com/en-us/visualstudio/install/workload-component-id-vs-build-tools?view=vs-2022).

## Qt SDK

Install or build the following into a dedicated prefix for each architecture:

- Qt Core, Gui, and Widgets
- The JPEG image format plugin
- The native QPA platform plugin and the offscreen plugin for tests

On Windows, build Qt with MSVC v142 for the same architecture as Afterimage. Enable both Qt Debug and Release if you plan to build both configurations. On Linux, the normal desktop platform plugin is XCB. Use a fresh CMake tree after changing compiler, SDK, or architecture.

The developer tool can download and build these SDKs. On Ubuntu, it needs GCC and Make, Perl, `pkg-config`, and the XCB, XKB, X11, and font development libraries. Use Qt's [X11 build requirements](https://wiki.qt.io/Building_Qt_5_from_Git#Linux) to select the development packages for your distribution. On Ubuntu 24.04, the XCB libraries include `libxcb1-dev`, `libxcb-image0-dev`, `libxcb-keysyms1-dev`, `libxcb-icccm4-dev`, `libxcb-render-util0-dev`, `libxcb-xinerama0-dev`, and `libxcb-xkb-dev`. Install `libx11-xcb-dev`, `libxkbcommon-dev`, `libxkbcommon-x11-dev`, and `libfontconfig1-dev` as well. The configure step reports any missing headers or libraries.

Download the [QtBase 5.15.19 source archive](https://download.qt.io/archive/qt/5.15/5.15.19/submodules/qtbase-everywhere-opensource-src-5.15.19.tar.xz). Its SHA-256 is `51e91c73abacab81e64efd01bf95794e79c0e605ad80947a024769f0dd620a32`. See [Qt's build documentation](https://doc.qt.io/archives/qt-5.15/build-sources.html) for platform prerequisites. Supply the install prefix through `CMAKE_PREFIX_PATH` or set `Qt5_DIR` to the directory containing `Qt5Config.cmake`.

## Distribution

The Windows release runtime uses the Visual C++ redistributable compatible with v142. Windows 7 SP1 also needs an installed Universal CRT. Linux bundles rely on the host system and X11 libraries. Distribute the shared libraries only under their applicable license terms. The corresponding LibRaw source includes the build-tree compatibility fixes in the project's CMake configuration.
