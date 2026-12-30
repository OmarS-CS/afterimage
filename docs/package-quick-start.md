# Afterimage for x64

Afterimage is a non-destructive photo editor and catalog. Keep separate backups of your catalogs and original photographs. The package's `VERSION` file identifies the build version. Alpha builds are intended for evaluation.

## Start the application

- **Windows 11 x64** — Extract the whole ZIP and run `afterimage.exe`. The package includes the x64 Visual C++ v142 runtime and Qt libraries. Windows 7 SP1 x64 also requires the installed Universal CRT and applicable operating system updates.
- **Ubuntu 24.04 x64** — Extract the ZIP on Linux with file permissions intact. Run `./afterimage` in the extracted directory. The launcher selects the bundled Qt and LibRaw libraries. The system must provide the X11/XCB and standard Ubuntu runtime libraries.

## Open or create a catalog

Open an existing catalog or choose **File → New Catalog** in a writable location. Catalogs from the earlier 32-bit Windows release retain their Photo identities, Variants and saved edits on x64. Back up a catalog before opening it with a newer application version because a schema migration can prevent older versions from reopening it.

1. Use **Preview Import** and review the proposed destinations. **Leave in Place** keeps the originals at their existing paths. **Copy** retains the sources. **Move** removes sources only after verification and catalog commit.
2. Organize Photos using ratings, collections, metadata discovery, filters and search. Create a virtual copy to keep a separate set of adjustments.
3. Use the Darkroom controls to adjust color, tone, composition and sharpening. Inspect the committed result at 100% or compare it with the same framing. Session Undo and Redo apply to eligible committed edits.
4. Export the committed preview to JPEG. For multiple Photos, select them in the Library and use **File → Export Selected Photos as JPEG**. Review names, quality, size and collisions. Completed exports remain available after cancellation.

## Work with film negatives

Open an admitted JPEG or RAW negative. Select B&W or Color under Film Negative, sample a clean unexposed area of the original film base, adjust the density endpoints and apply. Use a film roll to organize and number frames in Library order. Copy and paste compatible density endpoints while retaining each negative's own sampled base. Numbered roll members can use roll and frame filenames for batch export.

## Limits

Large files can exceed the existing full-resolution memory limits even on x64. Check source status and explicit fallback options. Temporary proxies never authorize native RAW export. Negative conversion can leave color casts, shadow noise and clipping. Full-resolution edits and sharpening can take several seconds. Batch export temporarily pauses other catalog editing and large preview work.

The package includes license texts, third-party notices and corresponding dependency sources. It contains no photographic fixtures.
