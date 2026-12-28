# Afterimage 0.1.0-alpha.1 — MVP Preview

Afterimage is a non-destructive photographic editor and catalog. This Alpha preview contains the approved digital and film workflow, with a development-stage interface. Back up catalogs and original photographs independently.

## Start

- Windows 11 x64 or x86 — extract the matching ZIP into a writable folder and run `afterimage.exe`. The package contains the matching Visual C++ v142 runtime and Qt libraries. Windows 7 SP1 x64 requires the installed Universal CRT and applicable operating system updates.
- Ubuntu 24.04 x64 — extract the ZIP on Linux, retaining permissions, and run `./afterimage`. The system's X11/XCB and other standard Ubuntu runtime libraries are required. The launcher selects the bundled Qt and LibRaw libraries.

## Digital photographs

1. Create a catalog in a writable location using File → New Catalog. Use Preview Import and choose Leave in Place, Copy or Move. Managed Move explicitly removes original source files only after verified copies and catalog commit.
2. Select Photos in the Library. Use ratings, collections, metadata discovery, filters and descriptive search to organize them. RAW primaries use the native source path when admitted by available memory.
3. Select a Photo and adjust the Darkroom controls. Create a virtual copy to retain an independent recipe. Use Crop, Rotation, Straightening, Fit, 100% and Compare for composition and inspection.
4. Export JPEG from the committed authoritative preview, or select multiple Photos and use File → Export Selected Photos as JPEG. Review exact destination names, quality, size and collisions. Existing destinations are preserved.

## Film negatives

1. Import an admitted JPEG or RAW negative. Open Film Negative, select B&W or Color, and choose a clean unexposed base patch on the verified upright negative. Sample the film base, adjust density endpoints and Apply.
2. Create a film roll, assign selected Photos and number the frames in Library display order. Use Edit → Copy Edits and Paste Edits to share selected adjustments. Density endpoints transfer only between compatible enabled negatives, retaining each target's sampled base.
3. Select the roll's Photos and batch export using roll-frame filenames. Cancel stops new work; JPEGs already published remain available.

## Known limitations

Large RAW files may exceed existing x86 full-resolution memory admission limits. Inspect the source status and explicit fallback choices. Reduced Library proxies do not authorize native RAW export. Film conversion is a manual working-space approximation; residual color casts, shadow chroma noise and clipping can occur. Interactive negative drafts and full-resolution edits may exceed the preferred response time on limited hardware. Batch export temporarily pauses other catalog editing and large preview work.

Presets, undo/history, sharpening and noise reduction, TIFF input, automatic film-base estimation, metadata writeback, GPU acceleration and final UI polish are future work. No photographic fixtures are included in this package.

License texts, third-party notices and corresponding dependency sources accompany the package. Qualification evidence and current limitations are maintained in the project documentation. This is an Alpha prerelease intended for evaluation and demonstration.
