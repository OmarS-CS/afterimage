# RAW support

Darkroom recognizes RAW extensions to group imports. Rendering depends on the camera and encoding and is determined separately by LibRaw.

LibRaw 0.22.3 was qualified with the following public [CC0 camera samples](https://raw.pixls.us/):

| Camera | Encoding |
| --- | --- |
| Canon EOS 350D | CR2 |
| Canon EOS M50 | Compressed CR3 |
| Nikon D40 | 12-bit lossy compressed NEF |
| Sony ILCE-6000 | 12-bit compressed ARW |
| Fujifilm X-T1 | Uncompressed RAF |
| Leica M9 | 8-bit compressed DNG |

The source build uses the built-in decoders. Optional SDK support for encodings such as JPEG XL in DNG is outside this build. See [imaging](imaging.md) for the resource limits and source selection rules. The offscreen lifecycle test also exercises a generated Bayer DNG.
