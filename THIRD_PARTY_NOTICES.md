# Third-party notices

Afterimage's Apache 2.0 license covers the project's own source. These dependencies have separate terms.

| Component | Version or source | License |
| --- | --- | --- |
| QtBase | [5.15.19](https://download.qt.io/archive/qt/5.15/5.15.19/submodules/) | LGPL 3.0 for the shared Qt libraries in Afterimage ZIPs. QtBase includes its own third-party notices. |
| LibRaw | [0.22.3](https://www.libraw.org/news/libraw-0-22-3-release) | CDDL 1.0 for the shared decoder in Afterimage ZIPs. See LibRaw's `COPYRIGHT` for incorporated code. |
| LittleCMS | [2.19](https://github.com/mm2/Little-CMS/releases/tag/lcms2.19) | MIT. Afterimage links the base engine statically and includes its `LICENSE` in the package. |
| sRGB2014.icc | [ICC RGB registry](https://registry.color.org/rgb-registry/srgbprofiles) | The ICC's general profile license permits copying, distribution, and embedding. Afterimage preserves the original profile bytes. |
| SQLite | [3.54.1](https://www.sqlite.org/copyright.html) | Public domain |
| Stephan Brumme's hash-library | [Pinned source](https://github.com/stbrumme/hash-library/tree/d389d18112bcf7e4786ec5e8723f3658a7f433d7) | zlib license |
| Adobe XMP Toolkit SDK | [2025.03](https://github.com/adobe/XMP-Toolkit-SDK/releases/tag/v2025.03) | BSD 3-Clause. Afterimage links XMPCore and XMPFiles statically. |
| Expat | [2.11.0](https://github.com/libexpat/libexpat/releases/tag/R_2_11_0) | MIT. Statically linked for metadata XML parsing. |
| zlib | [1.4](https://github.com/madler/zlib/releases/tag/v1.4) | zlib license. Statically linked for Adobe XMP Toolkit. |
| utf8proc | [2.12.0](https://github.com/JuliaStrings/utf8proc/releases/tag/v2.12.0) | MIT for the static library and the Unicode data license for its tables. The package includes the upstream notice in `metadata-notices/utf8proc.txt`. |
| RSA Data Security, Inc. MD5 Message-Digest Algorithm | Adobe SDK `third-party/zuid/interfaces/MD5.*` | RSA attribution and license reproduced in `metadata-notices/RSA-MD5.txt`. Used for the Adobe Extended XMP packet digest. |
| GoogleTest | [v1.14.0](https://github.com/google/googletest/tree/v1.14.0) | BSD 3-Clause. Used for testing. |
| Microsoft Visual C++ runtime | v142 release redistributable | [Microsoft redistribution terms](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files) |

Qt copyright belongs to The Qt Company and its contributors. LibRaw copyright belongs to LibRaw LLC and its contributors. The ZIPs carry the corresponding QtBase and LibRaw archives, applicable license texts, this notice, and the generated LibRaw source files. The shared libraries can be replaced with compatible versions.

Afterimage modifies two LibRaw 0.22.3 files at build time. In `losslessjpeg.cpp`, it undefines the header's `ZERO` macro before the local definition. In `file_write.cpp`, it bounds TIFF date formatting. The generated files retain the upstream notices and add Afterimage's modification notice. See [CMakeLists.txt](CMakeLists.txt) for the build recipe.

Afterimage adjusts the Adobe SDK's CMake scripts in the build tree to use its pinned static dependencies and normal archive targets. The SDK source code and license notices remain intact. The builds omit Adobe's prebuilt plug-ins. See the [metadata build recipe](cmake/MetadataDependencies.cmake) and [dependency pins](docs/metadata.md#parser-and-limits).
