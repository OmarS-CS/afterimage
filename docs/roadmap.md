# Project milestones

The original five-milestone roadmap and the subsequent approved MVP scope decisions establish the following development sequence. Each implementation phase requires architectural review and explicit approval.

| Milestone | Objective |
| --- | --- |
| M1 | Core/catalog/import architecture |
| M2 | Real image-processing vertical slice |
| M3 | Non-destructive RAW photo editor — closed at MVP scope |
| M4 | Mature catalog and film workflow, leading to a demonstrable MVP — closed at MVP scope |
| M5 | Expanded photographic and Library capabilities, system feature completeness, performance, GPU, UI polish and public release |

## M3 and M4 MVP scope

The existing RAW editing capabilities satisfy the qualified M3 MVP toolset. Additional editing operators remain on the roadmap for M5. The approved M4 critical path was individual film-negative conversion, film roll management, copy/paste and batch editing, batch JPEG export, and MVP integration. Each phase requires separate architectural approval. Individual film-negative conversion and Manual Film Roll Management v1, including sequential frame numbering, are implemented with functional validation across the supported platforms and recorded limitations. Copy/Paste and Batch Editing v1 implements committed component snapshots and atomic reviewed updates. Batch JPEG Export v1 implements reviewed default-Variant plans and sequential canonical export. MVP integration and Alpha qualification exercised the digital and film workflows and the complete compatibility matrix. All three Alpha packages passed extracted-runtime workflows and final package verification, and the outstanding Ubuntu checks passed. The approved Windows Debug watchdog and focused test-only ICC readiness corrections yielded complete passes on both Windows architectures. Qualification is complete. M3 and M4 are formally closed at the approved MVP scope. [Afterimage 0.1.0-alpha.1 — MVP Preview](https://github.com/OmarS-CS/afterimage/releases/tag/v0.1.0-alpha.1) is published as the first GitHub prerelease. See [MVP Alpha qualification](mvp-alpha-qualification.md). [Production negative conversion](film-negative.md) · [Manual film rolls](film-rolls.md) · [Copy/Paste and Batch Editing](edit-clipboard.md) · [Batch JPEG Export](batch-export.md)

## Approved MVP integration and milestone qualification

MVP integration and Alpha qualification are complete. The approved M3/M4 toolset passed the end-to-end workflows and final compatibility qualification. Formal milestone closure and prerelease publication were explicitly approved.

- Exercise RAW/JPEG import, metadata discovery and Library organization, committed tonal and geometry editing, independent Variants, comparison, preview/export agreement and catalog reopening. Include admitted real RAW sources and existing safe admission/fallback cases.
- Exercise an individual negative's verified film-base sample and committed conversion, a numbered 36-frame roll, independent per-Photo samples with reviewed density endpoint transfer, and native or resized batch JPEG export. Include cancellation, conflicts, stale state, source preservation and resolved metadata.
- Resolve the outstanding Ubuntu checks for Copy/Paste and Batch Editing and Batch JPEG Export. Complete the full supported build and runtime matrix, including the previously tested Windows x64 Release deployment on Windows 7 SP1 with its matching runtime.
- Create the supported release packages using the existing packaging tools. Verify dependency and license contents, start the extracted application outside the development environment, and exercise catalog creation or reopen, import, edit and export. Verify exported dimensions, ICC and source-file safety on representative supported runtimes.
- Record unresolved failures, existing memory/admission and responsiveness limitations, package and runtime results, and the demonstrable MVP workflows. Review any release blockers against the original milestone criteria before marking M3 or M4 complete.

The completed workflow, compatibility and verified package evidence support the approved M3/M4 closure and prerelease publication with the documented hardware and Alpha limitations. The release tag `v0.1.0-alpha.1` identifies exact packaged revision `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321`. M5 feature expansion remains a separate decision.

## Post-MVP platform transition

Afterimage 0.1.0-alpha.1 remains the final supported Windows x86 release. Future development and packages target x64 exclusively, with Windows 7 SP1 x64 runtime qualification retained in the [five-configuration matrix](compatibility.md). The next planned feature release remains **0.2.0-alpha.1**. The platform change preserves existing catalogs, Variants, recipes, source interpretation and the published Alpha.

The [adaptive memory assessment](adaptive-memory-review.md) and [admission qualification](adaptive-memory-qualification.md) informed [production native sharpening inspection](native-preview.md). The observer and shared ledger govern disposable pre-spatial pixels. Broader M5 work and GPU acceleration remain separate decisions.

## M5 expanded scope

The [original spatial study](spatial-preview-qualification.md) includes a combined noise reduction experiment. Production integration covers sharpening only. Noise reduction still requires separate approval.

The first approved post-MVP phase is [Non-destructive Undo/Redo v1](edit-history.md), scoped to session history of committed Variant recipes. The subsequent [Sharpening v1 algorithm qualification](sharpening-qualification.md) is complete as an isolated experiment. [Production Sharpening v1](sharpening.md) was subsequently approved. The [Noise Reduction v1 algorithm qualification](noise-qualification.md) investigates bounded spatial filtering. Further production integration depends on architectural review of photographic and interactive performance evidence. Further feature expansion requires explicit architectural approval.

M5 includes developing Afterimage's established systems toward practical feature completeness, alongside the original performance, GPU acceleration, UI polish and public-release objectives. This includes:

- Expanded RAW editing and photographic development tools, including the deferred tonal and detail operators, color tools and local adjustments from the original roadmap.
- A more fully featured film-negative workflow, including broader conversion and correction capabilities, roll-level and batch workflows, and strip, frame and contact-sheet workflows where qualified.
- A more fully featured Library, including broader organization, browsing, metadata editing, interoperability and professional photographic workflows.
- Expanded ingestion, export, catalog recovery and editing workflow capabilities as appropriate to a mature application.
- Performance qualification, supported-hardware optimization, GPU acceleration, refined user experience and release readiness.

These are development objectives. Review the individual feature boundaries, dependencies, compatibility requirements and measurable acceptance criteria when each phase is proposed. M5 scope expansion preserves the approved M3/M4 MVP boundary and the existing source-safety, rendering and platform requirements.
