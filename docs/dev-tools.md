# Windows developer tools

Open `DevTools.bat` on Windows 11. The launcher uses the system Windows PowerShell for this process without changing the machine's execution policy.

The first run offers to configure Git, the MSVC v142 x64 toolchain, CMake, Ninja, parallel job count and a single Windows x64 Qt SDK. Setup verifies existing installations and asks before using them. For missing dependencies, it offers installation through WinGet for Git, CMake with CTest, and Ninja. It can also install the signed Visual Studio 2022 Build Tools with MSVC v142 and the Windows 10 19041 SDK, then download and build the x64 Qt SDK. Windows may ask for administrator approval during installation. Decline an automatic option to see how to select or install that dependency yourself.

The root `.afterimage-dev.cfg` stores machine-local settings and is ignored by Git. Choose **Configuration → Windows tools and SDKs** to rerun setup.

Select one or two compiler jobs. Existing settings above two are capped at two in memory. Linux uses one compiler job on a single-vCPU guest to limit peak compiler memory. These limits do not change VM allocations.

Existing checkouts can reuse their `QtX64` path. A legacy `QtX86` setting is ignored. Build, dependency, recovery and packaging menus target x64 only. There is no need to remove earlier SDKs, build trees or release ZIPs. Keep the configured workload within the [local resource limits](testing.md#validation-policy-going-forward) of two logical CPUs and at most two compiler jobs. Check any older saved job count before starting a build.

When upgrading a checkout with the former project name, rename its existing developer settings file to `.afterimage-dev.cfg` to retain its SDK and SSH configuration. Use **Configure** for previously built configurations before building or testing the renamed targets. The tool retains the existing ownership markers and remote workspace directory so recovery and installed SDKs remain available.

Press a menu letter once to open that action. The console clears as you enter or leave a submenu. When an action ends, press any key to clear its output and return to the menu. In a target list, press a number to toggle it, then press **G** to run the selected targets or **A** to run all. **E** backs out or exits. Enter completes text fields such as paths and host names, and numbered recovery selections.

## Workflow

1. Check Git status or fetch. A source-only download needs a local Git repository before it can use Git actions or sync changes to Linux. Pull requires a clean working tree and an upstream branch. The tool records a pre-pull recovery ref and allows only a fast-forward. It loads the running scripts into memory so the pull can replace them. Reopen the menu after pulling. Push targets only the current branch's configured upstream and asks for confirmation.
2. Configure or build. Choose a single configuration, a comma-separated list, or `all`. DevTools keeps each Windows configuration in `out/build/<configuration>`, such as `out/build/Windows-x64-Debug`. The executable, CMake files, and tests are in that directory. Run **Build** to generate a fresh tree at the new path if you previously built under `out/dev-tools/build`. **Build**, **Build and test**, and **Test** stop at the first failure and summarize which configurations passed, failed, or were skipped. **Build** reports build results without running the tests.
3. Create Windows x64 or Linux x64 Release ZIPs. Confirm that each selected shared SDK corresponds to the official QtBase source archive. The tool downloads that archive when needed. Windows packages also require the x64 v142 Release redistributable files in the selected toolchain. The tool runs the selected tests before writing the app ZIPs to `out/packages`. The ZIPs contain the app, runtime libraries, and corresponding Qt and LibRaw source and notices. Extract and run `afterimage.exe` on Windows or `./afterimage` on Linux.
4. Clear a build tree or CMake cache from the Recovery menu. The action reports each path it moved or found missing. A failed reconfiguration restores the previous tree when possible.

## Optional SSH targets

Install the Windows OpenSSH client. Configure Linux or Windows 7 from the Configuration menu. Set a host alias or `user@host`, and select an existing private key or let the tool generate a new Ed25519 key in your `.ssh` directory. Usernames can contain spaces, as in `"First Last@vm-address"`. For a custom port, use an alias in the OpenSSH client config.

At startup, the tool tests key-only SSH for each enabled target and reports connection or configuration failures before opening the main menu. In **Configuration**, use **P** for Linux or **T** for Windows 7 to disable or re-enable a saved target. Disabled targets are skipped during SSH checks and omitted from build, test, SDK, and packaging selections. Their host, identity, and SDK settings are kept.

The wizard tries key-only login first. If it needs to make a first connection, OpenSSH can prompt in the same terminal for host confirmation and the VM account password. Compare any new fingerprint with the key on the VM console before accepting it. With your approval, the wizard can append the selected public key to `~/.ssh/authorized_keys` on Linux or to the configured per-user or administrators key file on Windows 7. It checks key-only login again after enrollment. For a custom Windows key location, use the server configuration to identify the file and authorize the key manually. If password login is disabled, authorize the key from the VM console first. See [Windows OpenSSH authorized keys](https://learn.microsoft.com/en-us/windows-server/administration/openssh/openssh_keymanagement).

For Windows 7 enrollment, the OpenSSH password prompt expects the password of the named account on the VM. If the server returns `Permission denied`, check that the same username or alias works in a normal SSH login. You can also open the VM console, append the complete local `.pub` line to the server's configured key file, then rerun setup with the same private key.

The private key stays on your Windows machine. If you ask the wizard to load it and the local Windows SSH agent is stopped, the wizard offers to start the service with administrator approval. If the service is disabled, the offer includes changing its startup type to Manual. The wizard can still try an unencrypted key file directly. A passphrase-protected key needs a running agent. The configuration dialog saves the settings after verifying key-only login. Builds, tests, and file transfers continue to use strict host checking and key-only login.

The Linux target needs Bash, GCC, CMake, CTest, Ninja, Git, libuuid development files, and the QtBase SDK. Packaging also uses `zip`, `readelf`, and `ldd` to check the bundled runtime against the build host. The tool syncs build inputs into a dedicated workspace under `~/.cache/darkroom-dev`. After a successful build it copies the application, test executables, and shared LibRaw library back to `out/build/Linux-x64-Debug` or `out/build/Linux-x64-Release`. It verifies the copied files before replacing an earlier copy and retains that copy in recovery.

The Windows 7 SP1 x64 target needs an SSH server and the Visual C++ and Universal CRT runtimes. Its test action first runs the Windows 11 x64 Release suite, then stages the same test binaries and matching libraries for a runtime check. It keeps temporary files in an isolated directory on the VM. A passing Qt lifecycle run omits the expected offscreen layout and invalid JPEG fixture warnings. A failed run prints its full output.

## Building QtBase

Open **Configuration → QtBase dependencies → Build QtBase SDKs**. The tools download and verify the pinned source once, then reuse the archive for other SDKs and app ZIPs. You can also select a local copy of the same archive.

Windows builds both Debug and Release in one x64 SDK. The installer uses Jom from PATH when available or the toolchain's NMake. It needs one temporary drive letter for short Qt build paths. For Linux, a blank SDK path opens first-time setup after SSH is verified. Setup offers a verified SDK if one is found at the usual location, an automatic build, or an existing prefix you enter. You can defer Qt and keep the SSH settings. The Linux target builds a shared Release SDK used by both Afterimage configurations. See [Qt build requirements](compatibility.md#qt-sdk) for packages needed on the VM.

The tool keeps existing SDKs and changes the saved prefix after verifying the new installation. Build time and disk usage depend on the selected targets.

## Recovery

**Clear build trees** moves the selected DevTools build directories into recovery. On Windows it also handles previous x64 DevTools trees under `out/dev-tools/build` and earlier `out/build/x64-*` Debug and Release paths. For Linux it handles the workspace on the VM, local copies under `out/build/Linux-x64-*`, and earlier copies under `out/dev-tools/vm-binaries` and `out/build/Linux-GCC-*`. You can select existing Linux copies for local cleanup while Linux SSH is disabled.

**Clear CMake caches** moves `CMakeCache.txt`, `CMakeFiles`, and the build readiness marker when present. App and test executables at the build root stay in place. Run **Build** to configure again before testing or packaging. Linux CMake state is cleared on the VM.

Local recovery copies are stored in `out/dev-tools/recovery`. **Restore a Windows build** returns a DevTools tree to its original path and saves any existing tree there in recovery first. This also works for copies from the previous DevTools path. To restore a cache, an earlier build made outside DevTools, or a Linux tree, move the reported recovery copy back to its original location while no build or developer-tools task is running. For a cache, move the entries inside the recovery folder back into the build directory. Keep settings backups, keys, and build products outside source commits.

For automation, run `powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/DevTools.ps1 -Action Check` from the repository root after setup. It exits with code 2 for incomplete Windows settings or an enabled SSH target that fails verification. `-Action Build`, `Test`, and `BuildTest` accept `Windows-x64-Debug`, `Windows-x64-Release`, `Linux-x64-Debug`, `Linux-x64-Release` or `all` as the configuration. Linux must be enabled to include its configurations. Windows 7 SP1 runtime validation is a separate `-Action Win7` step. Use an explicitly configured SSH target and run only one VM at a time.

DevTools configurations build and test the desktop. For a backend-only build, use a separate CMake build directory with `-DAFTERIMAGE_BUILD_DESKTOP=OFF`. See [testing](testing.md).

The desktop lifecycle suite includes generated RAW fixtures. For camera qualification, run the tested `afterimage-qt-shell-test` with the configured Qt runtime and the corpus arguments described in [RAW support](raw-support.md). Keep the sample inputs and comparison output in an ignored or external directory.

Use `--verify-raw-metadata <corpus-directory>` with the same runtime to qualify read-only camera identity, capture time, capture settings, lens identity and evidence, their provenance, and the Photo resolvers. This command checks the supplied files without writing render output. [RAW metadata qualification](raw-metadata.md#qualification-and-next-phase)

Desktop and backend tests include LittleCMS reference patches and profile validation. Windows and Linux packages ship the MIT notice in `lcms-notices/LICENSE`, while the executable embeds the pinned sRGB destination profile. See [color management](color-management.md) for the optional Linux monitor providers and the profile fingerprints.

The Qt catalog lifecycle test exercises the thumbnail cache in a temporary root. To see the fixture's source-generation and disk-hit times, run `ctest -V -R AfterimageQt.CatalogLifecycle` in a tested build environment. [Library thumbnail cache](library-thumbnail-cache.md)

Metadata discovery and filtering tests run in desktop and backend-only builds. CMake 3.17 or later is required by the pinned Expat build. Release packages include the Adobe, Expat, zlib, utf8proc, and RSA Data Security, Inc. MD5 Message-Digest Algorithm notices in `metadata-notices`. [Asset metadata](metadata.md) · [Metadata filtering](metadata-filtering.md)
