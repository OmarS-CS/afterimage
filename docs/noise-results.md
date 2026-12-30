# Production Noise Reduction v1 qualification

The [guided operator](noise-reduction.md) is active for enabled, compatible Variant recipes. Both strengths default to zero. Exact centre feedback arrived earlier than the monolithic control in every enabled pair. The warm review thresholds were met in this small study. The 100 ms goal, prompt full-image delivery and a possible disabled JPEG timing regression remain open. This evidence covers feature qualification only. See the [platform and retry record](testing.md#production-noise-reduction-v1).

## Independent numerical and photographic checks

The [oracle](../tests/imaging/noise_reference.hpp) enumerates windows directly in long double and computes centred variances. The pre-existing bound is 3 × 10⁻⁶ times max(1, absolute reference) per float channel. MSVC's long double has double precision. The compiled production implementation matched the independent synthetic fixture and original qualified running sums at the float output on Windows Release. All 135 full versus regional working checks were bit-exact. Tests include narrow images, reflected corners, awkward origins, signed and HDR ramps, isolated and joint strengths, threshold-sensitive sharpening, dormant radii, cancellation and invalid values. [The regional calculation](noise-region.md) explains the extra replay prefix used for identical partitions.

| Deterministic synthetic target | Flat Y RMS | Flat C RMS | Step Y jump | Isoluminant U jump | Texture amplitude |
|---|---:|---:|---:|---:|---:|
| Clean | 0 | 0 | .55 | .24 | .025 |
| Noisy | .015128 | .008569 | — | — | .025379 |
| L50 C75 r2 | .010483 | .004416 | .541409 | .239174 | .020042 |
| L100 C100 r4 | .006969 | .003662 | .538917 | .235537 | .014432 |

Moderate filtering reduced flat luminance error by 31% and chromatic error by 48%. It retained 98.4% of the luminance jump and 99.7% of the isoluminant jump, but only 80.2% of the clean fine texture amplitude. Maximum strengths left 57.7% of that texture. The strong production row uses the fixed 0.020/0.030 regularizers. The higher 0.040/0.060 stress pair in the [original qualification](noise-qualification.md) is outside the production contract.

### Native photographic crops

The [study](../tests/frontend/noise_study.hpp) sampled the same central 384 × 256 working region five ways on each of six compositions from the [existing corpus](noise-qualification.md#reproduction-and-fixtures). Moderate and strong noise-only patches matched the independent oracle to a maximum absolute channel difference of 1.833 × 10⁻¹⁸ across these cases. Every combined patch was identical to its full native traversal, including the cropped, straightened and quarter-turned D40. That covers 589,824 RGB pixels. Every source SHA-256 was unchanged after the test.

Each cell below gives RMS differences of horizontally adjacent pixels for Y / chromatic deviation in linear ROMM. The chromatic norm is divided by √3. This measures local variation including subject contrast, real texture and grain. The photographs have no clean ground truth. The first four columns follow the local `four.png` panels left to right. NR uses L50 C75 r2, sharpening uses 100%, σ 1.0, threshold .003, and the separate strong result uses L100 C100 r4 alone.

| Crop | Off | NR | Sharpen | Both | Strong NR |
|---|---:|---:|---:|---:|---:|
| Digital JPEG | .04914/.01064 | .04828/.00977 | .06146/.01342 | .06034/.01232 | .04761/.00965 |
| D40 NEF | .02370/.00438 | .02180/.00316 | .02922/.00464 | .02683/.00338 | .02018/.00289 |
| D40 geometry | .02354/.00399 | .02225/.00307 | .02912/.00419 | .02748/.00325 | .02120/.00293 |
| SX100 ISO 800 DNG | .03609/.03530 | .03357/.03326 | .04464/.03604 | .04137/.03391 | .03213/.03300 |
| Ektar color negative | .02458/.00616 | .02075/.00463 | .03059/.00657 | .02555/.00494 | .01795/.00435 |
| Double-X B&W negative | .06724/0 | .06489/0 | .08705/0 | .08392/0 | .06334/0 |

**Visual judgment.** The dark SX100 background has fewer colored flecks, but mottling and false colors remain around bright red highlights. The fixed regularizers protect much of this high-variance signal along with the true edges. The D40 roof tiles and fine branch definition soften in both orientations. The suit fabric in the JPEG looks smoother. Sharpening adds definition along the helmet and roof edges while also restoring some visible noise. The Ektar sky loses some grain and the texture on the tower softens. Coarse Double-X grain persists and becomes more prominent with sharpening. The monochrome patch stayed neutral. There is no automatic distinction between wanted grain and unwanted noise.

| Single study process per image | Cached patch NR / both ms | Full combined traversal ms | Full operator bound bytes | Process peak working / commit MiB |
|---|---:|---:|---:|---:|
| Digital JPEG | 46 / 142 | 2,672 | 1,272,644 | 57.6 / 43.2 |
| D40 | 76 / 80 | 6,420 | 3,716,036 | 155.5 / 141.6 |
| D40 geometry | 66 / 89 | 729 | 1,170,836 | 155.6 / 141.6 |
| SX100 | 34 / 297 | 8,646 | 4,022,672 | 202.2 / 188.2 |
| Ektar | 61 / 164 | 6,422 | 2,165,888 | 137.5 / 123.3 |
| Double-X | 104 / 82 | 1,434 | 929,648 | 115.6 / 101.4 |

Single timings fluctuate enough to reverse the apparent cost of two settings. Patch measurements start with prepared upstream pixels and include row copies. Full traversal includes reading composition pixels and comparing the patch, excluding decode and display. The geometry fixture alone pre-materialized 14,817,420 bytes in the study harness. The bound is computed scratch. Process peaks through the combined traversal include the source loader and test allocations. See the paired widget timings for application behavior.

## Windows x64 Release widget study

The [instrumented Qt application](../tests/frontend/production_native_study.cpp) opens a temporary catalog. It drives the existing MainWindow at DPR 1 with the offscreen plugin and records real widget paint returns, excluding compositor and panel latency. One process ran at a time on two logical CPUs. The timer begins before each input. A paint must cover the current After centre with the correct generation, placement and monitor bytes. The test compares against a separately traversed full-composition image and unions painted native coverage. Neither a background repaint nor an unchanged Before can satisfy a change. A 10 ms heartbeat tracks event-loop gaps. Instrumentation and full-image oracle storage contribute overhead.

Widths 960, 1600 and 2560 correspond to 960 × 640, 1600 × 900 and 2560 × 1440 widgets. Coverage excludes the frame and letterboxing. The JPEG and D40 recipes include rendered white balance, exposure, highlights/shadows, saturation and vibrance. For the NR and both arms, Luminance stays at 50%, Radius 2. Chrominance alternates between 75 and 90%. Both enables sharpening at 95%, σ 1.7 and .003. Prior and disabled runs use sharpening alone at 95 and 150% with the same σ and threshold.

- **Legacy** evaluates the same request monolithically using the test-only control for the former native inspector. The earlier reduced Fit slider draft was a different presentation. It is excluded from this comparison.
- **Adaptive** uses progressive exact regions with the production ledger. The sharpening-only comparison additionally includes progressive **uncached** traversal. For enabled paired runs the first repetition starts with legacy, the second starts with adaptive. The two single-repetition workloads start with legacy. The three-arm sharpening control rotates the first arm.
- For each repetition count cold native entry, ordinary change, reversal and the final settled change after five 32 ms reversals. The main table excludes those five superseded requests. The inclusive table below counts all eight slider requests per repetition, excluding cold entry. The [accepted preview count audit](native-preview-results.md#deadline-population-audit) explains the same denominator distinction on the earlier study.

Times in ms are median / nearest-rank p95. Coverage is the mean of per-request percentages rounded to integer percentages. A zero can include nonzero coverage. These are small samples. p95 in each row is the maximum, not a reliable estimate of a population tail.

| Image / width / filters | Path | n | Centre | 50% | 90% | Complete | Mean coverage % at 100 / 250 / 500 / 1,000 ms | Centre ≤100 ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| JPEG 960 prior | legacy | 8 | 2168/4121 | 2168/4121 | 2168/4121 | 2168/4121 | 0/0/0/0 | 0 |
| JPEG 960 prior | uncached | 8 | 172/434 | 1184/2193 | 2123/3623 | 2261/3794 | 1/9/20/41 | 1 |
| JPEG 960 prior | adaptive | 8 | 95/271 | 588/1972 | 1058/3563 | 1119/3751 | 7/21/45/75 | 5 |
| JPEG 960 disabled | legacy | 8 | 1595/2969 | 1595/2969 | 1595/2969 | 1595/2969 | 0/0/0/0 | 0 |
| JPEG 960 disabled | uncached | 8 | 191/416 | 1077/1948 | 2223/3391 | 2352/3504 | 0/9/20/46 | 0 |
| JPEG 960 disabled | adaptive | 8 | 127/248 | 706/1539 | 1406/3395 | 1473/3513 | 3/18/36/69 | 3 |
| D40 960 prior | legacy | 8 | 1327/2471 | 1327/2471 | 1327/2471 | 1327/2471 | 0/0/0/25 | 0 |
| D40 960 prior | uncached | 8 | 124/221 | 646/1005 | 1323/1977 | 1415/2085 | 2/16/37/74 | 2 |
| D40 960 prior | adaptive | 8 | 135/146 | 822/1108 | 1515/1771 | 1593/1921 | 2/14/34/67 | 2 |
| D40 960 disabled | legacy | 8 | 358/452 | 358/452 | 358/452 | 358/452 | 0/0/100/100 | 0 |
| D40 960 disabled | uncached | 8 | 43/170 | 250/700 | 481/1115 | 501/1158 | 15/41/75/98 | 7 |
| D40 960 disabled | adaptive | 8 | 47/125 | 327/663 | 585/1440 | 617/1461 | 15/45/80/96 | 7 |
| JPEG 960 both | legacy | 8 | 1497/3085 | 1497/3085 | 1497/3085 | 1497/3085 | 0/0/0/13 | 0 |
| JPEG 960 both | adaptive | 8 | 57/202 | 352/1776 | 680/3551 | 726/3806 | 8/26/53/81 | 6 |
| D40 960 both | legacy | 8 | 2680/3570 | 2680/3570 | 2680/3570 | 2680/3570 | 0/0/0/0 | 0 |
| D40 960 both | adaptive | 8 | 147/502 | 1124/2294 | 2184/4361 | 2305/4593 | 0/8/19/43 | 0 |
| JPEG 960 NR | legacy | 4 | 3625/3777 | 3625/3777 | 3625/3777 | 3625/3777 | 0/0/0/0 | 0 |
| JPEG 960 NR | adaptive | 4 | 132/328 | 830/1932 | 1523/3516 | 1612/3748 | 2/10/24/59 | 1 |
| D40 1600 both | legacy | 8 | 3148/8573 | 3148/8573 | 3148/8573 | 3148/8573 | 0/0/0/0 | 0 |
| D40 1600 both | adaptive | 8 | 66/194 | 795/3304 | 1338/4663 | 1483/5074 | 4/14/30/61 | 6 |
| D40 2560 both | legacy | 4 | 11869/21391 | 11869/21391 | 11869/21391 | 11869/21391 | 0/0/0/0 | 0 |
| D40 2560 both | adaptive | 4 | 213/421 | 6796/8133 | 11678/13430 | 12479/14963 | 0/1/4/8 | 0 |

For enabled filtering, first centre paint beat the matched full viewport in **32/32** requests, 117/421 ms versus 2,680/14,992 ms overall. Full coverage won **20/32**, with 1,785/13,185 ms overall. The twelve slower completions included six cold entries, two changes, one reversal and three final settles. The cold cases pay for support replay and input preparation. On warm hits the spatial filter and repeated display conversion still accumulate over many patches. On D40 at 2560, the slowest settled adaptive reversal spent several seconds on each of these two stages. The smaller and larger D40 results do not scale predictably with extent. Process scheduling and load were uncontrolled beyond the resource restrictions.

### Ordinary adjustments and the review thresholds

Only ordinary changes and reversals with at least one cache hit and zero misses count as warm. The remaining change was D40 960, repetition 1, request 32, with 15 hits and one miss at 121 ms. Cold and warm observations below are individual centre latencies. Stage timings are medians over the same warm requests, summed over the requested viewport within each observation.

| Adaptive | Cold centre | Warm centre observations | Warm centre median/p95 | Warm full median/p95 | Non-hit changes | Warm preparation / spatial / ICC |
|---|---|---|---:|---:|---:|---:|
| JPEG 960 prior | 271, 140 | 92, 50, 56, 45 | 53/92 | 828/1574 | 0 | 0/275/558 |
| JPEG 960 disabled | 248, 134 | 178, 120, 97, 58 | 108/178 | 1169/1557 | 0 | 0/404/744 |
| D40 960 prior | 135, 93 | 135, 36, 146, 143 | 139/146 | 1593/1776 | 0 | 0/643/916 |
| D40 960 disabled | 77, 47 | 62, 31, 48, 125 | 55/125 | 713/870 | 0 | 0/278/424 |
| JPEG 960 both | 142, 202 | 62, 44, 50, 49 | 49/62 | 723/1122 | 0 | 0/434/283 |
| D40 960 both | 502, 209 | 140, 108, 154 | 140/154 | 2349/2647 | 1 | 0/1320/1015 |
| JPEG 960 NR | 328 | 113, 65 | 89/113 | 1367/1664 | 0 | 0/541/817 |
| D40 1600 both | 194, 121 | 80, 69, 51, 50 | 60/80 | 1332/1589 | 0 | 0/748/565 |
| D40 2560 both | 421 | 124, 150 | 137/150 | 10956/14963 | 0 | 0/6420/4452 |

In all four combined rows the observed warm centre medians and tails were below the 500 ms median and 1,000 ms p95 review thresholds. The **100 ms p95 aspiration was missed** on D40 960 and 2560 and the NR-only JPEG. Pooling the enabled warm cases gives 69/154 ms, 9/15 within 100 ms. Complete coverage takes considerably longer. For large images, assess detail where it has arrived and wait for the rest. The provisional review thresholds apply only to warm centre feedback.

### Panning, comparison and supersession

Pan timings are full coverage after the fifth drag and after returning. Correctly positioned overlap can repaint immediately. Each study includes one comparison entry and two comparison adjustments. Before and After entry times are each a single centre observation. Changed After times exclude unchanged Before. Slider counts include superseded requests. A missed deadline and an interval with no paint are different outcomes.

| Adaptive | Pan settle | Return | Before entry | After entry | Comparison changes | Slider ≤100 / all | Superseded / no paint |
|---|---:|---:|---:|---:|---:|---:|---:|
| JPEG 960 prior | 606/724 | 7/10 | 245/245 | 158/158 | 202/225 | 5/16 | 10/10 |
| JPEG 960 disabled | 547/701 | 12/14 | 393/393 | 234/234 | 136/180 | 3/16 | 10/10 |
| D40 960 prior | 405/416 | 5/5 | 181/181 | 133/133 | 73/76 | 1/16 | 10/10 |
| D40 960 disabled | 83/108 | 4/6 | 69/69 | 51/51 | 222/229 | 10/16 | 10/5 |
| JPEG 960 both | 1821/2747 | 6/7 | 176/176 | 142/142 | 105/107 | 6/16 | 10/10 |
| D40 960 both | 1126/1186 | 9/11 | 700/700 | 554/554 | 244/296 | 0/16 | 10/10 |
| JPEG 960 NR | 2298/2298 | 6/6 | 501/501 | 427/427 | 229/327 | 1/8 | 5/5 |
| D40 1600 both | 508/533 | 9/10 | 111/111 | 77/77 | 126/159 | 6/16 | 10/10 |
| D40 2560 both | 949/949 | 980/980 | 107/107 | 84/84 | 138/173 | 0/8 | 5/5 |

In the enabled studies 13/32 settled adaptive requests met 100 ms, including zero cold entries. The slider denominator gave 13/64 adaptive versus 0/64 monolithic. Both arms superseded 40/64 sliders without painting them. All 32 superseded adaptive pan intervals painted some valid overlap. Across both arms, panes and navigation the enabled studies recorded 275 pane intervals, 144 superseded, 80 never painted. All 131 non-superseded intervals reached complete, correct coverage. There were zero additional source loads during adjustments, inspection, comparison or commit. Each enabled run verified the original digest again on exit.

### Memory and settling

Cache totals sum worker counter changes once per adaptive request, including cancellation, pan and dual-pane work. Cache bytes are sampled outstanding charges at request boundaries. Process peak is the process high water through the final check, including other arms and test images. Queue bytes and worst cancellation are high-water measurements. GUI gaps are the p95 of per-request largest heartbeat gaps. Cold work columns separate input preparation, spatial computation and monitor display conversion including encoding. Fit and authorization are individual observations after releasing a changed slider and requesting Fit. Export authorization follows committed full-resolution rendering and may precede or follow the Fit paint by a few milliseconds.

| Adaptive | Hits / misses / evictions / rejections | Max sampled charge MiB | Process peak MiB | Peak queue bytes | Cancelled / coalesced / max ms | Largest GUI gap p95 ms | Cold preparation / spatial / ICC | Release to Fit / authorization |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| JPEG 960 prior | 112/116/68/19 | 8.4 | 83 | 442368 | 17/0/15 | 186 | 1488/533/1003 | 2439/2444 |
| JPEG 960 disabled | 114/101/55/15 | 8.4 | 83 | 147456 | 18/0/10 | 75 | 1273/380/795 | 3200/3209 |
| D40 960 prior | 108/123/76/22 | 8.4 | 183 | 162048 | 16/1/22 | 128 | 452/464/755 | 4269/4276 |
| D40 960 disabled | 114/145/98/21 | 8.4 | 183 | 147456 | 17/0/14 | 66 | 244/259/421 | 3505/3512 |
| JPEG 960 both | 106/108/56/28 | 20.2 | 92 | 147456 | 18/0/3 | 65 | 2304/733/573 | 5638/5660 |
| D40 960 both | 113/102/64/16 | 18.4 | 189 | 147456 | 18/0/26 | 107 | 995/1257/1082 | 21055/21032 |
| JPEG 960 NR | 65/66/39/7 | 20.2 | 91 | 257280 | 9/0/23 | 221 | 2531/400/763 | 3536/3550 |
| D40 1600 both | 237/218/133/48 | 41.3 | 218 | 183552 | 18/0/4 | 36 | 1204/1237/1034 | 4961/4971 |
| D40 2560 both | 306/297/178/37 | 106 | 306 | 294912 | 9/0/5 | 433 | 4377/4926/3722 | 18173/18205 |

All enabled interactive samples respected the delivery bounds. The separate intentional GUI stall filled all four slots. The largest enabled sampled cache charge was 106 MiB with a 306 MiB test-process peak. Cold retained inputs can subsequently be reclaimed during essential work. No memory limit was raised to secure a timing result.

D40 full-resolution commit to Fit varied from 4.96 to 21.06 s for the same recipe at different view sizes. The cold JPEG preparation time alone sometimes exceeded two seconds. The heartbeat tail reached 433 ms in the stress run. Early centre delivery does not resolve those stalls or make the full pipeline live at slider speed. Full-frame development for a newly opened source is outside the interaction clock.

### Disabled-path investigation

The pre-change control was the Windows Release shell from `a916fe8` (SHA-256 `61858899dd916482bf152ae975bf43eb8d44313cfbd8ebbb08d382d4bdba66e4`). It includes the unsharpened Fit reuse fix. Its original synthetic script exercised a zero-Amount reversal and nonzero native entry. An explicit 100% → Fit → 100% round trip with both Amount 0 and 95 is now part of `--production-native-check`. With NR off, each return painted 251,075 correct pixels with no reloads. The two zero-Amount inspections took 11.7 and 1.7 ms to full coverage. The two sharpened inspections took 1,862 and 2,916 ms. Those four focused observations are on the current disabled build.

The first matched JPEG run showed slower adaptive median completion with NR disabled than the earlier build (1,473 vs 1,119 ms). The D40 result moved in the other direction (617 vs 1,593 ms). Both kept the same rounded peak working set and sampled cache charge as their controls. A supplemental JPEG check ran the hash-verified control and new executable in A–B–B–A order, each in a fresh process with one repetition per arm.

| Execution order | Four adaptive centre median/p95 | Adaptive full median/p95 | Spatial / display median | Uncached full median | Monolithic full median | Commit to Fit |
|---|---:|---:|---:|---:|---:|---:|
| Prior 1 | 50/163 | 513/1119 | 164/329 | 2251 | 2031 | 2544 |
| Disabled 1 | 133/361 | 1767/2011 | 488/911 | 1482 | 2027 | 2159 |
| Disabled 2 | 73/99 | 980/1244 | 290/521 | 2588 | 1723 | 1905 |
| Prior 2 | 55/219 | 600/1281 | 195/395 | 1530 | 1678 | 2924 |

**Unresolved timing risk.** Both additional disabled runs had slower adaptive JPEG medians. They each had the same 49 hits and 16 misses as the controls, the same 8.4 MiB sampled charge and no additional loads. The differences extended to the display stage, whose transform is unchanged. With zero strengths the checked plan still delegates to the original sharpening row code and requires the original sharpening support and 1 MiB reservation. Neither the uncached arm nor committed Fit showed a consistent slowdown across the initial and supplemental runs. These wall-clock observations cannot establish a single cause or exclude a regression. Keep this visible at review. No alternate algorithm, timing exemption or speculative fix was applied.

## Reproduction

Use the [standard restricted environment](testing.md), the existing local fixture set and the Qt offscreen plugin. Run serially with scale factor 1 and automatic scaling disabled. Invoke the production photo study for the corresponding input using `photo` for the JPEG, D40 and SX100, `geometry` for the additional D40 case, and `ektar` or `double-x` for those scans. The photo argument order differs from the widget command.

```text
afterimage-tests --gtest_filter=NoiseQualification.*:NoiseProduction.*
afterimage-qt-shell-test -platform offscreen --native-check
afterimage-qt-shell-test -platform offscreen --sharpen-production-check
afterimage-qt-shell-test -platform offscreen --production-native-check
afterimage-qt-shell-test -platform offscreen --production-native-check noise
afterimage-qt-shell-test -platform offscreen --noise-study camera.nef OUTPUT_DIRECTORY photo production
afterimage-qt-shell-test -platform offscreen --production-native-study photo digital.jpg 960 640 2 - sharp
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 960 640 2 - sharp
afterimage-qt-shell-test -platform offscreen --production-native-study photo digital.jpg 960 640 2 - combined
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 960 640 2 - combined
afterimage-qt-shell-test -platform offscreen --production-native-study photo digital.jpg 960 640 1 - noise
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 1600 900 2 - combined
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 2560 1440 1 - combined
```

For the prior build omit the final two arguments of the sharpening studies. Generated panels and logs are local under `out/production-noise`, with one subdirectory per photographic input (`jpeg`, `d40`, `geometry`, `sx100`, `ektar`, `double-x`). The repository contains the reproducible procedures and measurements. Photographs and derivatives stay local.
