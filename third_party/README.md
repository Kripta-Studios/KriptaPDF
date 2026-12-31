# Third-Party Components

This directory contains single-header libraries vendored into `kret-pdf-engine`:

- **`stb_image.h`** by Sean Barrett: dual-licensed under Public Domain (Unlicense) or MIT. Used for JPEG/PNG image decoding.
  Local changes (KriptaPDF, marked in the code): for a four-component JPEG requested with `req_comp` 4,
  `load_jpeg_image` returns the components as they are (YCCK converted to CMYK, as libjpeg's `JCS_CMYK`) and
  reports 4 components, instead of converting to RGB with the Adobe inverted-CMYK convention.
  For JPEGs in memory, a sequential scan with every component and MCU decoded can end at EOF without
  the final EOI marker. Zero padding used for Huffman lookahead does not count as input.
  Local changes for speed (same output, bit for bit; `tests/imagen/jpeg_lectores.c`): baseline scans are read with a 64-bit
  buffer and a wider AC table, blocks with only a DC coefficient skip the IDCT,
  and the conversion to three components is also vectorised. With `STBI__REPARTIR` defined, a complete sequential scan
  and the conversion to RGB are split among threads (`src/kripta_jpeg_hilos.inc`).

At link time, `kret-pdf-engine` also links against the system `zlib` library (zlib license), `libm`, and `pthreads`.
