# Contributor instructions

Read the [contributor guide](docs/index.md) and the relevant subsystem document before changing behavior.

- Keep the core Qt-free and use C++17. Preserve the boundaries between the domain, catalog interface, application services, SQLite adapter, imaging, and Qt frontend.
- Prefer image quality and numerical correctness when they trade off against speed. Optimize without changing canonical output semantics. Keep lower-quality approximations in explicitly identified interactive-preview modes.
- Preserve Windows 7 SP1 runtime compatibility, MSVC v142, Windows x86 and x64, and Linux GCC. Review dependency changes against the [compatibility matrix](docs/compatibility.md).
- Follow the [validation policy](docs/testing.md#validation-policy-going-forward): focused regressions during implementation, Windows 11 x64 and x86 Release suites at ordinary feature completion, and additional configurations for persistence, dependency or platform-sensitive changes. Run the full matrix for milestone completion, release qualification, or an explicitly requested full-matrix phase. Preserve the reduced local CPU workload and two compiler jobs unless the developer authorizes a change.
- Exercise Windows 7 with the already-tested Windows 11 x64 Release binaries and matching runtime. Use an explicitly configured SSH target.
- Preserve originals by default. Only an explicit managed move may remove them, after verifying the copies and committing the catalog. Preserve occupied destinations and report cleanup failures.
- Keep existing catalogs readable. When changing persistence, review schema validation, migrations, and transaction boundaries.
- Record behavioral changes and the build and runtime configurations tested.
- Keep commit subjects imperative and concise. Use the body to explain behavior, rationale, and verification when they matter. See the [commit guide](docs/index.md#commits).
