# rpng

A fast PNG decoder for the original Xbox. It takes a PNG file in memory and writes it straight into an A8R8G8B8 texture, linear or swizzled. It reads every kind of PNG: grey, RGB, palette, with or without alpha, 1 to 16 bits per channel and interlaced.

## How to use it

Add `src/rpng.c` and `src/rpng_x86.obj` to your project, then:

```c
rpng_info info;

if (rpng_get_info(file, size, &info) == RPNG_OK) {
    void *work = malloc(info.work_size);

    /* D3DFMT_LIN_A8R8G8B8 */
    rpng_decode_linear(file, size, locked.pBits, locked.Pitch, work);

    /* or D3DFMT_A8R8G8B8, where tex_w and tex_h are powers of two */
    rpng_decode_swizzled(file, size, locked.pBits, tex_w, tex_h, work);

    free(work);
}
```

The image is written directly into the locked texture. With swizzled textures, an image smaller than the texture is placed in the top left corner.

The `work` memory can be reused between images, but each thread needs its own.

Mipmaps and scaling are not supported. Corrupted files return an error, but checksums are not verified.

## Speed

Measured on a real Xbox, in milliseconds. The file is already in RAM, so reading it from the disk is not included.

| Image | rpng | libpng | stb_image |
|---|---|---|---|
| Photo, 640x480 RGB | 20.6 | 103.8 | 162.0 |
| Photo, 640x480 RGBA | 23.6 | 120.0 | 188.8 |
| Menu, 640x480 RGBA | 9.0 | 76.6 | 80.9 |
| Menu, 640x480 palette | 3.8 | 40.5 | 27.8 |
| Icon, 256x256 RGBA | 1.9 | 15.6 | 13.7 |
| Icon, 128x128 RGBA | 0.7 | 4.4 | 3.2 |
| Icon, 64x64 RGBA | 0.24 | 1.6 | 1.0 |

These are for linear textures, swizzled ones take up to 4% longer. libpng 1.6.37 and stb_image 2.27 were built with `-O2`. `D3DXCreateTextureFromFileEx` hasn't been compared yet.

## RAM

This is the most each decoder allocates while it works, in KB, without counting the file and the texture.

| Image | rpng | libpng | stb_image |
|---|---|---|---|
| 640x480 RGBA | 83 | 53 | 2400 |
| 256x256 RGBA | 77 | 50 | 512 |
| 128x128 RGBA | 75 | 46 | 128 |
| 64x64 RGBA | 27 | 43 | 32 |

rpng never allocates anything by itself, `work` is all it needs plus about 1 KB of stack. Bigger images barely change it: 93 KB for 1280x720. Interlaced images are the exception, as they also need room for the whole image (width x height x 4 bytes).

## Building

The `.obj` is already built. To make it again you need NASM:

    nasm -f win32 src/rpng_x86.asm -o src/rpng_x86.obj

`rpng.c` is plain C89, so the XDK should take it, but so far it has only been built with nxdk and GCC.

The tests run on Linux and compare the output with libpng. They expect nxdk in `~/Documenti/nxdk`, set `NXDK_DIR` if yours is somewhere else.

    cd test && make && ./build/paeth && ./build/test image.png

## License

zlib, see [LICENSE](LICENSE).
