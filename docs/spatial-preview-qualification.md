# Bounded spatial preview responsiveness qualification

This isolated experiment retains the approved production sharpening and guided noise qualification mathematics. It explores disposable, reusable native composition regions. Production rendering, catalog schemas, recipes, persistent cache identities and the experimental RAW renderers are unchanged.

## Exact composition regions

The reusable pixels are signed linear ROMM RGB floats after source interpretation, negative conversion, ordinary edits and committed geometry, before either spatial operator. The reader uses verified native decoded source pixels, the existing ICC input transform and scanline edits, the existing crop and quarter-turn mapping, and the canonical Catmull–Rom straightening sampler. Straightening reads bounded 32 × 16 source tiles. It does not construct an additional full-frame working raster.

The guided filter's coefficient calculation depends on an input radius `r`; averaging those coefficients depends on a second radius `r`. Each guided output therefore requires a `2r` native-pixel input halo. Sharpening requires Gaussian support `R = ceil(3 sigma)`, which also covers its local halo-limitation neighborhood. For sequential guided noise reduction and sharpening the cumulative input halo is `2r + R`. The qualified parameter bounds (`r <= 4`, `sigma <= 3`) require at most 17 pixels on each side. Neutral operators contribute no halo. Expand the requested rectangle by this support, intersect with the true composition, run the bounded row chain, and retain only the requested interior. Reflection at an internal expanded-region boundary cannot influence those retained pixels. At true composition borders the ordinary reflected boundaries apply, including when the entire composition is narrower than the support.

## Ownership and invalidation

The qualification cache owns one contiguous region with at most 1,048,576 pixels (12 MiB of three-component float32 pixels). It prepares the maximum 17-pixel spatial halo and a further 48-pixel pan margin when those pixels fit; otherwise it drops the pan margin. The requested region plus halo must itself fit. A miss frees the previous allocation before filling its replacement. The worker processes only the actual required region, avoiding filtering the unused margin. Overlapping small pans reuse the stored pixels; a larger displacement refills them. No additional persistent cache or source trust rule is introduced.

The exact key contains the verified source revision (Asset, digest, decoder, interpretation, input ICC identity), all pre-spatial recipe properties, native and composition geometry, verification epoch and numerical representation version. The cached rectangle is part of the containment test. Sharpening settings are cleared from the key and noise settings are supplied separately; changing spatial parameters alone can reuse the region. Changing source, verification epoch or pre-spatial recipe invalidates it. Invalid source binding, a proxy, reduced JPEG decode, unavailable source or incompatible interpretation cannot produce a valid key. The epoch represents an already verified, owned native source lifetime and is not a substitute for the normal source validation. A cancelled incomplete fill cannot publish a cache entry.

The prototype uses one worker and one latest pending request. A superseding generation cancels obsolete row processing cooperatively. The GUI independently rejects mismatched generations. Pending paints are explicitly labeled and cannot satisfy a measurement. This is test-only ownership, with no production scheduler change.

## Measurement design

`afterimage-qt-shell-test --spatial-check` checks synthetic tiny, narrow, rotated, cropped and straightened compositions against the trusted full managed composition and full spatial traversal. It covers neutral, sharpening-only, noise-only and combined parameters, at edges and interior, and also compares production sharpening region display bytes. The working-pixel tolerance is `3e-6 * max(1, abs(reference))`. The observed maximum difference was zero in 80 region checks. Cache identity, overlapping panning, out-of-cache panning, failed admission and cancelled fills are checked independently.

`--spatial-study <source> <existing directory> <photo|geometry|ektar|double-x|superia|bw>` loads an admitted real source once through the canonical export source loader. Each paired series requests ten identical parameter changes at the same physical native-pixel rectangle: production sharpening versus reusable exact sharpening, and cold exact noise/combined versus reusable exact noise/combined. The current generation's output is hashed to compare both paths. A warm prime is excluded from repeat-update statistics and reported separately. No additional source loader is called by spatial adjustments. The separately measured thumbnail contention case invokes the existing thumbnail source loader and production edited-thumbnail renderer; its memory and runtime are included in process totals.

The Qt test widget timestamps completion of drawing the current generation's complete image, using physical display scale. Ready time is taken before GUI delivery; the first exact region and complete requested region coincide because publication is atomic for one region. Placeholder, stale and superseded paints do not qualify. This is actual widget painting on the offscreen runtime, not a measurement of compositor scan-out or complete integration into the production Darkroom. The worker also records preparation, filter, ICC, scratch, cache and cancellation measurements. The existing sharpening draft and settled Fit functions provide the production comparison. The combined settled Fit path traverses all native composition pixels, produces a histogram, and accumulates a display-sized area image with bounded intermediate rows. It exercises exact native spatial computation before downsampling; it is not a JPEG export measurement.

There is no new reduced-resolution approximation. The previous [noise study](noise-qualification.md) showed that scaling the neighborhood to a reduced Fit image can substantially alter the result. A clearly marked pending state while the exact Fit computation completes is the tested alternative.

## Implications for ordinary adjustments and future M5 rendering

Region evaluation and intermediate reuse solve two different problems. A native inspection request needs only a bounded portion of the composition. Exposure, rendered-RGB white balance, Highlights/Shadows, master tone curve, Saturation/Vibrance and conversion with an already validated and persisted film-base sample are pointwise working-image operations. Their evaluation can be restricted to the requested region without changing their mathematical results. Crop and quarter-turn rotation map regions exactly; nonzero straightening requires the corresponding inverse-mapped source footprint and its pinned cubic support. An active spatial operator grows the required composition region by its cumulative support. RAW interpretation and demosaic still require the established verified native source, and source-orientation and historical decode semantics still determine the eligible evaluator.

The experiment's cache comes **after** ordinary edits and geometry. It avoids repeating source ICC conversion, pointwise development and geometry on subsequent noise/sharpening adjustments, but an ordinary exposure or white-balance change correctly invalidates it. The same applies to tone curves, color controls, conversion and geometry. Region evaluation would still avoid unrelated pixel processing on those misses. In particular, the verified decoded source already retained by the application is reusable across ordinary edits; a further intermediate cache is neither necessary to demonstrate regional evaluation nor justified by this qualification. Fit and final histogram/export still cover the full current composition. A fast current native region cannot authorize a stale or partly evaluated full image.

Useful architectural decisions for later dependency-aware rendering:

- Represent a region in explicit native composition coordinates, and make input footprint and boundary policy properties of each operation. Carry the exact mapping and working representation with it. Reflect at the actual operation domain, never at an arbitrary cache boundary.
- Identify reusable values by the inputs that can change their pixels, including verified source epoch, interpretation, numerical semantics, ordered relevant recipe state and geometry. Preserve the authoritative complete recipe identity separately. A dormant parameter can change saved recipe identity without changing a particular rendering dependency.
- Keep operator evaluation separate from region storage and request ownership. A cache miss must be a valid evaluation path. Enforce independent memory budgets and one latest request, and keep generation checks on presentation. This allows a future measured decision about which intermediate is worth retaining.
- Preserve cancellation at bounded work units. Treat monitor ICC conversion as display work downstream of working pixels, so a display change can reuse valid working results without reinterpreting the source. Keep canonical full output and histogram semantics separate from viewport presentation.

Potentially constraining choices include making the current single post-geometry cache the universal intermediate, baking its 12 MiB capacity into persisted semantics, assuming all operations are pointwise, indexing solely by a whole-recipe hash for every intermediate, or making request generations synonymous with photographic revisions. A fixed region extent or fixed halo also cannot express the input footprint of future operations with a different neighborhood or global statistics. The current 17-pixel maximum is specific to the qualified noise and sharpening domains. These are reasons to preserve clear boundaries and dependency semantics now, and to defer any further intermediate caching or general render graph until measured ordinary-adjustment workloads justify it.

This provides a practical basis for a later dependency-aware evaluation proposal. It establishes neither a speedup for ordinary-adjustment GUI interactions nor a new cache layer. Qualification here measures only the approved spatial workloads.

## Interpretation of timing data

All Windows measurements retain the existing two-logical-CPU restriction and serial qualification batches. The paired measurements are consecutive baseline and reused runs of the same parameter sequence, rather than interleaved samples. System activity varied substantially during the study. With ten samples the nearest-rank p95 is the worst observed of those ten; these are engineering comparisons, not a low-noise statistical benchmark. On the initial x64 digital JPEG pilot, the warm combined median/p95 was 136/240 ms and the cold combined result was 527/844 ms. A later run of the same fixture measured 352/461 and 793/1328 ms respectively. That spread is a reason to report the actual stages and paired results, rather than attributing every latency difference solely to the cache or architecture.

## Windows measurements

Times are milliseconds. Baseline and reused columns give current paint median/p95; ready gives the reused exact image readiness median/p95 before GUI delivery. Stage medians are preparation/filter/ICC. Each row compares ten requests per path. The output paired hashes matched in every row.

| Build | Fixture | Physical pixels | Operators | Baseline paint | Reused paint | Reused ready | Reused stage medians |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: |
| x64 | bw | 512x384 | Sharpening | 310/449 | 171/300 | 171/283 | 0.002/37/141 |
| x64 | bw | 512x384 | Noise | 211/275 | 195/291 | 185/286 | 0.002/46/144 |
| x64 | bw | 512x384 | Combined | 246/360 | 242/322 | 231/316 | 0.002/96/136 |
| x64 | d40 | 512x384 | Sharpening | 411/680 | 366/450 | 355/436 | 0.002/89/257 |
| x64 | d40 | 512x384 | Noise | 438/480 | 305/381 | 304/379 | 0.002/75/230 |
| x64 | d40 | 512x384 | Combined | 516/671 | 325/461 | 319/455 | 0.002/147/184 |
| x64 | d40 | 1024x768 | Sharpening | 1390/2129 | 787/1364 | 782/1354 | 0.002/218/466 |
| x64 | d40 | 1024x768 | Noise | 1104/1429 | 849/985 | 839/979 | 0.002/246/566 |
| x64 | d40 | 1024x768 | Combined | 1900/2431 | 1204/1570 | 1190/1560 | 0.002/505/687 |
| x64 | digital | 512x384 | Sharpening | 380/972 | 232/399 | 230/393 | 0.002/70/147 |
| x64 | digital | 512x384 | Noise | 718/870 | 207/435 | 197/428 | 0.002/62/138 |
| x64 | digital | 512x384 | Combined | 793/1328 | 352/461 | 342/447 | 0.002/148/174 |
| x64 | double-x | 512x384 | Sharpening | 452/759 | 276/390 | 270/375 | 0.002/61/210 |
| x64 | double-x | 512x384 | Noise | 560/833 | 201/230 | 190/221 | 0.002/45/134 |
| x64 | double-x | 512x384 | Combined | 408/651 | 276/421 | 263/414 | 0.002/110/138 |
| x64 | ektar | 512x384 | Sharpening | 738/914 | 374/808 | 373/789 | 0.002/92/311 |
| x64 | ektar | 512x384 | Noise | 670/1180 | 231/301 | 207/273 | 0.003/45/163 |
| x64 | ektar | 512x384 | Combined | 773/1073 | 516/757 | 499/735 | 0.003/192/243 |
| x64 | geometry | 512x384 | Sharpening | 328/601 | 304/356 | 291/343 | 0.002/80/212 |
| x64 | geometry | 512x384 | Noise | 472/576 | 244/434 | 241/430 | 0.002/57/166 |
| x64 | geometry | 512x384 | Combined | 873/1213 | 309/527 | 300/513 | 0.002/149/177 |
| x64 | high-iso | 512x384 | Sharpening | 430/655 | 308/525 | 296/503 | 0.002/49/226 |
| x64 | high-iso | 512x384 | Noise | 444/780 | 298/564 | 276/557 | 0.002/51/231 |
| x64 | high-iso | 512x384 | Combined | 451/610 | 361/689 | 355/684 | 0.002/142/211 |
| x64 | high-iso | 1024x768 | Sharpening | 1556/2897 | 1602/2398 | 1587/2384 | 0.002/570/897 |
| x64 | high-iso | 1024x768 | Noise | 1551/2330 | 1056/2518 | 1045/2438 | 0.002/318/656 |
| x64 | high-iso | 1024x768 | Combined | 1844/2487 | 1512/2254 | 1508/2249 | 0.002/694/870 |
| x64 | superia | 512x384 | Sharpening | 318/514 | 239/392 | 230/383 | 0.002/50/181 |
| x64 | superia | 512x384 | Noise | 278/446 | 247/395 | 240/381 | 0.003/49/191 |
| x64 | superia | 512x384 | Combined | 440/577 | 308/475 | 298/469 | 0.002/113/172 |
| x86 | d40 | 512x384 | Sharpening | 585/797 | 483/790 | 476/778 | 0.002/99/377 |
| x86 | d40 | 512x384 | Noise | 796/952 | 520/890 | 508/888 | 0.002/116/396 |
| x86 | d40 | 512x384 | Combined | 804/950 | 537/858 | 529/857 | 0.002/196/355 |
| x86 | d40 | 1024x768 | Sharpening | 1974/2458 | 833/2397 | 829/2386 | 0.002/195/641 |
| x86 | d40 | 1024x768 | Noise | 2151/4756 | 1508/2390 | 1505/2371 | 0.002/356/1031 |
| x86 | d40 | 1024x768 | Combined | 1826/3225 | 1005/1940 | 986/1931 | 0.002/384/553 |
| x86 | digital | 512x384 | Sharpening | 944/1194 | 521/646 | 496/641 | 0.002/98/363 |
| x86 | digital | 512x384 | Noise | 873/1477 | 265/307 | 254/291 | 0.002/53/195 |
| x86 | digital | 512x384 | Combined | 541/1185 | 645/790 | 631/781 | 0.002/235/378 |
| x86 | double-x | 512x384 | Sharpening | 630/934 | 208/306 | 202/298 | 0.003/45/155 |
| x86 | double-x | 512x384 | Noise | 998/1319 | 215/535 | 211/531 | 0.003/46/164 |
| x86 | double-x | 512x384 | Combined | 519/712 | 264/365 | 260/359 | 0.003/105/153 |
| x86 | ektar | 512x384 | Sharpening | 657/1272 | 319/408 | 312/404 | 0.003/47/264 |
| x86 | ektar | 512x384 | Noise | 690/1105 | 286/613 | 284/601 | 0.003/58/215 |
| x86 | ektar | 512x384 | Combined | 737/1244 | 339/451 | 334/447 | 0.002/120/180 |
| x86 | geometry | 512x384 | Sharpening | 404/626 | 250/421 | 237/417 | 0.002/48/205 |
| x86 | geometry | 512x384 | Noise | 808/982 | 240/420 | 237/413 | 0.002/48/181 |
| x86 | geometry | 512x384 | Combined | 490/790 | 278/380 | 274/371 | 0.002/106/177 |
| x86 | high-iso | 512x384 | Sharpening | 242/407 | 190/301 | 184/293 | 0.002/45/133 |
| x86 | high-iso | 512x384 | Noise | 258/344 | 191/308 | 188/297 | 0.002/45/142 |
| x86 | high-iso | 512x384 | Combined | 594/1131 | 737/1941 | 726/1940 | 0.002/269/419 |
| x86 | high-iso | 1024x768 | Sharpening | 2931/4828 | 1886/2217 | 1879/2202 | 0.002/466/1521 |
| x86 | high-iso | 1024x768 | Noise | 2682/4317 | 1717/2448 | 1707/2433 | 0.002/421/1246 |
| x86 | high-iso | 1024x768 | Combined | 2969/3524 | 2199/2713 | 2184/2700 | 0.002/934/1105 |

The following table includes completed paired images, production sharpen draft/settled Fit and combined full native traversal paint/combined traversal time (ms), cancellation latency/obsolete worker service time/obsolete rows/final latest paint (ms except rows), pan paint/preparation at offsets 12, 24, 80 and 100 pixels, and maximum separately accounted cache/scratch and total process peak working set/commit (MiB). Every supersession burst dropped six queued requests and cancelled one in-flight request.

| Build | Fixture | Pairs | Draft/Fit/combined Fit/traversal | Cancel/obsolete/rows/final | Pan paint/preparation | Cache/scratch MiB | Peak WS/commit MiB |
| --- | --- | ---: | ---: | ---: | --- | ---: | ---: |
| x64 | bw | 30 | 4059/4319/4870/4546 | 18.51/70/7/265 | 248/0, 312/0, 284/30, 266/0 | 3.78/31.16 | 286.46/274.29 |
| x64 | d40 | 60 | 2513/3276/6556/6067 | 3.90/36/2/223 | 223/0, 192/0, 192/0, 288/0 | 11.86/30.64 | 241.94/225.75 |
| x64 | digital | 30 | 1695/1885/3890/2870 | 3.21/37/0/1026 | 265/0, 334/0, 1107/533, 582/0 | 3.78/31.06 | 67.14/50.86 |
| x64 | double-x | 30 | 622/801/899/645 | 1.56/27/4/459 | 241/0, 250/0, 466/245, 218/0 | 3.78/14.88 | 113.55/100.85 |
| x64 | ektar | 30 | 3781/4813/5677/4652 | 7.00/41/0/966 | 351/0, 285/0, 1000/596, 233/0 | 3.78/27.47 | 135.37/122.63 |
| x64 | geometry | 30 | 2588/1943/3518/2974 | 4.87/36/2/601 | 317/0, 298/0, 548/254, 281/0 | 3.78/27.81 | 153.69/141.33 |
| x64 | high-iso | 60 | 7699/5674/10448/9756 | 10.33/77/2/335 | 351/0, 379/0, 483/0, 587/0 | 11.86/34.34 | 311.84/295.71 |
| x64 | superia | 30 | 9992/13614/12915/12493 | 4.45/91/2/391 | 253/0, 267/0, 350/70, 321/0 | 3.78/33.91 | 552.47/540.77 |
| x86 | d40 | 60 | 8098/9321/10901/9925 | 7.31/37/0/334 | 391/0, 522/0, 568/0, 283/0 | 11.86/30.64 | 242.30/227.80 |
| x86 | digital | 30 | 4389/3447/6070/3996 | 14.06/44/0/1100 | 525/0, 842/0, 1081/634, 500/0 | 3.78/31.06 | 65.28/50.87 |
| x86 | double-x | 30 | 537/664/696/457 | 1.80/23/2/575 | 269/0, 255/0, 602/325, 254/0 | 3.78/14.88 | 112.31/100.50 |
| x86 | ektar | 30 | 4762/4251/5325/4807 | 4.01/21/0/1083 | 398/0, 343/0, 835/507, 338/0 | 3.78/27.47 | 134.23/122.40 |
| x86 | geometry | 30 | 2097/3054/3578/2651 | 6.42/37/2/785 | 331/0, 402/0, 647/341, 365/0 | 3.78/27.81 | 152.42/140.69 |
| x86 | high-iso | 60 | 7742/11244/13203/12316 | 6.16/68/2/471 | 514/0, 509/0, 375/0, 395/0 | 11.86/34.34 | 309.61/295.14 |

The source material is the existing digital JPEG, Nikon D40 RAW, Canon SX100 ISO 800 DNG, Ektar color-negative JPEG, Double-X B&W negative JPEG, Superia color-negative RAW and B&W RAW negative from the [noise qualification corpus](noise-qualification.md). The geometry case is the D40 with the existing tonal recipe, crop, 2.5° straightening and quarter-turn. The negative cases use their existing verified manual base samples and endpoint recipes. All eight x64 and six admitted x86 workloads completed, yielding 540/540 exact paired displays in the main runs, plus 30/30 in the initial x64 pilot. All 12 common saved current-region and settled Fit PNGs were byte-identical between architectures. The D40 current combined region SHA-256 is `db8c38abf9ee9ec0cd605bebadc3f7633fdb60012053a8acc4e1de6d9f0413e0` and its settled combined Fit is `7d1dc3e28f6ead6b7fae3730b66be63eae1c9ca0544df8b1ee99271165bebfee`. Every completed source retained its original digest. The two larger RAW negatives were safely rejected under the existing x86 native source admission, without proxy substitution.

The warm preparation median was consistently about 0.002 ms; the remaining costs are in native spatial evaluation and ICC display conversion. Warm reuse lowered the median combined paint for twelve of fourteen 512 × 384 fixture/build combinations. It also lowered the median combined paint for all four 1024 × 768 cases. This improvement was insufficient for the 100 ms p95 design target in every complete series. Some medians and tails were worse even with much faster preparation, reflecting significant workload variability. The larger native regions use almost all the 12 MiB budget before scratch; requests outside the bounded admitted region must use another reviewed strategy, such as separately bounded exact subregions, with full-coverage metrics and no false claim of current pixels.

The exact Fit traversal took 0.70–13.20 seconds across admitted workloads. It used at most 34.34 MiB accounted filter/display scratch, including the display-sized accumulator, output working pixels and guided/sharpening row storage. This is distinct from the 3.78 or 11.86 MiB retained pre-spatial region. At 100% the scratch is bounded by requested region pixels and the operator row support. Total process peaks include source loading, Qt, ICC, output allocation and the largest stage, and cannot be obtained by adding the individually reported cache and scratch maxima. The two contended fixtures used a separately decoded admitted production edited-thumbnail source; it lasted 5.44/14.73 s on x64 D40/SX100 and 12.92/15.55 s on x86. Paired warm-region paint median/p95 during this separate work was 262/345 and 483/1187 ms on x64, 687/896 and 662/817 ms on x86 respectively, with peak process WS/commit 241.94/225.75 and 311.84/295.71 MiB on x64, 242.30/227.80 and 309.61/295.14 MiB on x86. These finite contention runs include the existing independent source loader, and do not establish safe system-wide admission for all simultaneously admitted sources or prove contention improved performance.

## Recommendation

Accept the native-region mathematics and bounded reuse as a feasible architectural candidate. Do not accept the provisional responsiveness target as achieved or approve production noise reduction merely on this basis. The current exact computation is slow at full inspected extents and Fit, even on cache hits. A separately reviewed production phase should first establish the acceptable interaction contract: explicit pending current-parameter native regions, complete physical-pixel coverage, unchanged committed histogram and export authority while work is outstanding, strict source/recipe/monitor generation checks, and one bounded shared admission accounting for source, region cache, filter scratch, display pixels and competing work. A smaller or partial native presentation would require explicit coverage qualification. A reduced Fit approximation remains unqualified for image fidelity. The new ordinary-adjustment assessment supports keeping the region evaluator separable from its cache, with no further cache stages assumed. The measured ICC display cost and regional granularity are credible future M5 investigation directions, subject to review rather than automatic expansion of this experiment.

## Portability and validation

The Ubuntu 24.04.5 GCC Release guest (one vCPU) built successfully. All ten existing independent noise/sharpening reference tests and the 80 new working-pixel comparisons passed. The real D40 completed 60/60 paired identical images at the two native extents. Both combined output PNG hashes matched the Windows results. The guest's 512 × 384 combined cold/reused median/p95 paint was 236/767 to 231/385 ms, and the 1024 × 768 result was 985/1460 to 780/1519 ms. The full combined traversal paint was 6832 ms, cancellation latency 14.08 ms, and total process peak working set with thumbnail contention 286.75 MiB. Linux did not report private/committed memory. No additional spatial source loader request occurred and the source SHA-256 remained unchanged.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Release | Built; first full suite 257/258, 542.84 s; CatalogLifecycle wrapper timeout at 220.43 s; first isolated retry also timed out at 220.43 s; focused spatial check passed. Preserved prior executable passed the same deadline in 130.73 s; final current CatalogLifecycle passed in 218.56 s. All 258 tests have passing evidence, with the two timeouts retained as a qualification limitation. |
| Windows 11 x86 Release | Built; 258/258 passed, 754.83 s; CatalogLifecycle 148.20 s. Four ordinary digital/RAW studies and two admitted JPEG negatives passed; two larger RAW negatives preserved the existing admission rejection. |
| Ubuntu 24.04.5 GCC Release | Built; 10/10 focused reference tests, 80/80 spatial comparisons and real D40 study passed; both output PNGs match Windows. |
| Windows Debug (both), Ubuntu Debug, full Ubuntu Release, Windows 7 SP1 | Deferred under standard validation. Full compatibility matrix remains required for milestone/release qualification. |

The x64 lifecycle timeout was not conclusively attributed to the new qualification; it recovered within the unchanged deadline. Actual timings varied with the host workload. The first x86 Ektar and Double-X invocations used an unsupported mode argument and were rerun with their fixture-specific modes. The initial x64 pilot and all final admitted photographic study runs passed. This work is qualification-only, with no release, recipe, schema, cache or production renderer change.
