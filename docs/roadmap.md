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

The existing RAW editing capabilities satisfy the M3 MVP toolset, subject to final workflow qualification. Additional editing operators remain on the roadmap for M5. The approved M4 critical path is individual film-negative conversion, film roll management, copy/paste and batch editing, batch JPEG export, and MVP integration. Each phase requires separate architectural approval. Individual film-negative conversion and Manual Film Roll Management v1, including sequential frame numbering, are implemented with functional validation across the supported platforms and recorded limitations. Copy/Paste and Batch Editing v1 implements committed component snapshots and atomic reviewed updates. Batch JPEG Export v1 is the next proposed phase and requires approval. Final integrated M3/M4 workflow qualification and the full compatibility matrix remain outstanding. [Production negative conversion](film-negative.md) · [Manual film rolls](film-rolls.md) · [Copy/Paste and Batch Editing](edit-clipboard.md)

## M5 expanded scope

M5 includes developing Afterimage's established systems toward practical feature completeness, alongside the original performance, GPU acceleration, UI polish and public-release objectives. This includes:

- Expanded RAW editing and photographic development tools, including the deferred tonal and detail operators, color tools and local adjustments from the original roadmap.
- A more fully featured film-negative workflow, including broader conversion and correction capabilities, roll-level and batch workflows, and strip, frame and contact-sheet workflows where qualified.
- A more fully featured Library, including broader organization, browsing, metadata editing, interoperability and professional photographic workflows.
- Expanded ingestion, export, catalog recovery and editing workflow capabilities as appropriate to a mature application.
- Performance qualification, supported-hardware optimization, GPU acceleration, refined user experience and release readiness.

These are development objectives. Review the individual feature boundaries, dependencies, compatibility requirements and measurable acceptance criteria when each phase is proposed. M5 scope expansion preserves the approved M3/M4 MVP boundary and the existing source-safety, rendering and platform requirements.
