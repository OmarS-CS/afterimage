# Contributor instructions

Read the [contributor guide](docs/index.md) and the relevant subsystem document before changing behavior.

- Keep the core Qt-free and use C++17. Preserve the boundaries between the domain, catalog interface, application services, SQLite adapter, imaging, and Qt frontend.
- Prefer image quality and numerical correctness when they trade off against speed. Optimize without changing canonical output semantics. Keep lower-quality approximations in explicitly identified interactive-preview modes.
- Target x64 only. Preserve Windows 7 SP1 x64 runtime compatibility, MSVC v142, Qt 5 and Ubuntu GCC. Review dependency changes against the [compatibility matrix](docs/compatibility.md).
- Follow the [validation policy](docs/testing.md#validation-policy-going-forward). Run focused regressions during implementation, the complete Windows 11 x64 Release suite at ordinary feature completion, and additional configurations according to risk. Run the full five-configuration matrix for milestone completion, release qualification or an explicitly requested full-matrix phase.
- On the development host, limit work to two logical CPUs and at most two compiler jobs. Use one job when VM memory pressure warrants it. Run one test VM at a time, keep each at 2 GB, and suspend it after validation. Report resource failures, missed deadlines and retries without relaxing checks.
- Exercise Windows 7 with the already-tested Windows 11 x64 Release binaries and matching runtime. Use an explicitly configured SSH target.
- Preserve originals by default. Only an explicit managed move may remove them, after verifying the copies and committing the catalog. Preserve occupied destinations and report cleanup failures.
- Keep existing catalogs, Variants and recipes readable, including those created by earlier Windows x86 releases. When changing persistence, review schema validation, migrations, and transaction boundaries.
- Record behavioral changes and the build and runtime configurations tested.
- Keep commit subjects imperative and concise. Use the body to explain behavior, rationale, and verification when they matter. See the [commit guide](docs/index.md#commits).
