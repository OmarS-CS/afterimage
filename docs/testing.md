# Testing

Build with `DARKROOM_BUILD_TESTS=ON` and run CTest from the build tree:

```sh
cd out/build/your-configuration
ctest --output-on-failure
```

The suite includes the GoogleTest backend cases and two Qt offscreen tests. `DarkroomQt.OffscreenSmoke` checks the loaded Qt runtime. `DarkroomQt.CatalogLifecycle` runs the catalog and image workflows using temporary files. It does not need a display server.

Use these configurations when validating platform-sensitive changes:

| Host | Configurations |
| --- | --- |
| Windows 11 | x86 Debug, x86 Release, x64 Debug, x64 Release |
| Ubuntu x64 | Debug, Release |
| Windows 7 SP1 x64 | Execute the tested Windows 11 x64 Release build |

Run Windows 11 tests before a Windows 7 VM check. Copy the same executables, Qt and LibRaw runtimes, and plugins into an isolated staging directory. Exercise both Qt offscreen checks and the native Qt probe. The VM needs its runtime prerequisites, not a compiler.

For package changes, test the extracted build without adding the SDK to the runtime search path. On Linux, confirm the bundled Qt and LibRaw libraries resolve from the extraction directory. Record the OS, compiler, architecture, build type, Qt version, and test results.
