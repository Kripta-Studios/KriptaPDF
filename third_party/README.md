# Third-Party Components

This directory contains single-header libraries vendored into `kret-pdf-engine`:

- **`stb_image.h`** by Sean Barrett: dual-licensed under Public Domain (Unlicense) or MIT. Used for JPEG/PNG image decoding.
  Local change (KriptaPDF, marked in the code): for a four-component JPEG requested with `req_comp` 4,
  `load_jpeg_image` returns the components as they are (YCCK converted to CMYK, as libjpeg's `JCS_CMYK`) and
  reports 4 components, instead of converting to RGB with the Adobe inverted-CMYK convention.

At link time, `kret-pdf-engine` also links against the system `zlib` library (zlib license), `libm`, and `pthreads`.
