# Project milestones

The original five-milestone roadmap and the subsequent approved MVP scope decisions establish the following development sequence. Each implementation phase requires architectural review and explicit approval.

| Milestone | Objective |
| --- | --- |
| M1 | Core/catalog/import architecture |
| M2 | Real image-processing vertical slice |
| M3 | Non-destructive RAW photo editor |
| M4 | Mature catalog and film workflow, leading to a demonstrable MVP |
| M5 | Expanded photographic and Library capabilities, system feature completeness, performance, GPU, UI polish and public release |

## M3 and M4 MVP scope

The existing RAW editing capabilities satisfy the M3 MVP toolset, subject to final workflow qualification. Additional editing operators remain on the roadmap for M5. The approved M4 critical path is individual film-negative conversion, film roll management, copy/paste and batch editing, batch JPEG export, and MVP integration. Each phase requires separate architectural approval. Individual film-negative conversion and Manual Film Roll Management v1, including sequential frame numbering, are implemented with functional validation across the supported platforms and recorded limitations. Copy/Paste and Batch Editing v1 implements committed component snapshots and atomic reviewed updates. Batch JPEG Export v1 implements reviewed default-Variant plans and sequential canonical export. MVP integration and Alpha qualification exercised the digital and film workflows and the complete compatibility matrix. All three Alpha packages passed extracted-runtime workflows and final package verification, and the outstanding Ubuntu checks passed. The approved Windows Debug watchdog adjustment yielded a complete x64 pass and a passing isolated x86 lifecycle CTest retry following an internal ICC-authority readiness assertion failure in the full x86 suite. Formal closure and release await review of that intermittent result. See [MVP Alpha qualification](mvp-alpha-qualification.md). [Production negative conversion](film-negative.md) · [Manual film rolls](film-rolls.md) · [Copy/Paste and Batch Editing](edit-clipboard.md) · [Batch JPEG Export](batch-export.md)

## Approved MVP integration and milestone qualification

MVP integration and Alpha qualification have been approved. The work qualifies the approved M3/M4 toolset end to end. Formal milestone closure and release publication require review of the completed evidence and any outstanding blockers.

- Exercise RAW/JPEG import, metadata discovery and Library organization, committed tonal and geometry editing, independent Variants, comparison, preview/export agreement and catalog reopening. Include admitted real RAW sources and existing safe admission/fallback cases.
- Exercise an individual negative's verified film-base sample and committed conversion, a numbered 36-frame roll, independent per-Photo samples with reviewed density endpoint transfer, and native or resized batch JPEG export. Include cancellation, conflicts, stale state, source preservation and resolved metadata.
- Resolve the outstanding Ubuntu checks for Copy/Paste and Batch Editing and Batch JPEG Export. Complete the full supported build and runtime matrix, including the previously tested Windows x64 Release deployment on Windows 7 SP1 with its matching runtime.
- Create the supported release packages using the existing packaging tools. Verify dependency and license contents, start the extracted application outside the development environment, and exercise catalog creation or reopen, import, edit and export. Verify exported dimensions, ICC and source-file safety on representative supported runtimes.
- Record unresolved failures, existing memory/admission and responsiveness limitations, package and runtime results, and the demonstrable MVP workflows. Review any release blockers against the original milestone criteria before marking M3 or M4 complete.

Review the completed workflow and verified package evidence, the previously documented hardware limitations and the remaining Windows x86 Debug ICC-authority readiness failure before formal closure and prerelease publication. M5 feature expansion remains a separate decision.

## M5 expanded scope

M5 includes developing Afterimage's established systems toward practical feature completeness, alongside the original performance, GPU acceleration, UI polish and public-release objectives. This includes:

- Expanded RAW editing and photographic development tools, including the deferred tonal and detail operators, color tools and local adjustments from the original roadmap.
- A more fully featured film-negative workflow, including broader conversion and correction capabilities, roll-level and batch workflows, and strip, frame and contact-sheet workflows where qualified.
- A more fully featured Library, including broader organization, browsing, metadata editing, interoperability and professional photographic workflows.
- Expanded ingestion, export, catalog recovery and editing workflow capabilities as appropriate to a mature application.
- Performance qualification, supported-hardware optimization, GPU acceleration, refined user experience and release readiness.

These are development objectives. Review the individual feature boundaries, dependencies, compatibility requirements and measurable acceptance criteria when each phase is proposed. M5 scope expansion preserves the approved M3/M4 MVP boundary and the existing source-safety, rendering and platform requirements.
