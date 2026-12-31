/* SPDX-License-Identifier: AGPL-3.0-only */
/* Con qué se infla por trozos: bp_zstream y bp_inflate*, que son zlib-ng (BP_USE_ZLIB_NG), el inflado propio
 * (KRIPTA_INFLADO, kripta_profile.h) o la zlib del sistema. Kripta Studios, 2026-12-24.
 *
 * El propio tiene el contrato de zlib 1.3, solo con ventana de 32 KiB (window_bits 15 o -15) y con Z_NO_FLUSH o Z_BLOCK.
 * En cada llamada, también con flujos cortados o corruptos, coinciden con los de zlib los bytes dados, el código devuelto
 * y, si no es un error, la entrada gastada y data_type (sin el bit 256). No pone msg, adler ni los totales, y puede
 * escribir detrás de lo que da, siempre dentro de avail_out. */
#ifndef KRIPTA_INFLADO_H
#define KRIPTA_INFLADO_H
#include <stdbool.h>

/* libdeflate elige sus funciones para esta CPU en la primera llamada, y las apunta sin cerrojo: dos hilos a la vez serían una
 * carrera. Aquí las elige una sola vez, y hay que llamar a esto antes que a ella. false: no había memoria, y se sigue sin ella (su
 * libdeflate_adler32 sí se puede usar). Solo con KRIPTA_K7. */
bool bp_libdeflate_lista(void);

#ifdef BP_USE_ZLIB_NG
#include <zlib-ng.h>
typedef zng_stream bp_zstream;
#define bp_inflateInit(s)          zng_inflateInit(s)
#define bp_inflateInit2(s, w)      zng_inflateInit2((s), (w))
#define bp_inflate(s, f)           zng_inflate((s), (f))
#define bp_inflateReset(s)         zng_inflateReset(s)
#define bp_inflateEnd(s)           zng_inflateEnd(s)
#define bp_inflatePrime(s, b, v)   zng_inflatePrime((s), (b), (v))
#define bp_inflateSetDict(s, d, l) zng_inflateSetDictionary((s), (d), (l))
#elif defined(KRIPTA_INFLADO)
#include <stdint.h>
#include <zlib.h>
typedef z_stream bp_zstream;
int bp_inflateInit2(bp_zstream *s, int window_bits);
int bp_inflate(bp_zstream *s, int flush);
int bp_inflateReset(bp_zstream *s);
int bp_inflateEnd(bp_zstream *s);
int bp_inflatePrime(bp_zstream *s, int bits, int valor);
int bp_inflateSetDict(bp_zstream *s, const uint8_t *dic, unsigned len);
#define bp_inflateInit(s)          bp_inflateInit2((s), 15)
#else
#include <zlib.h>
typedef z_stream bp_zstream;
#define bp_inflateInit(s)          inflateInit(s)
#define bp_inflateInit2(s, w)      inflateInit2((s), (w))
#define bp_inflate(s, f)           inflate((s), (f))
#define bp_inflateReset(s)         inflateReset(s)
#define bp_inflateEnd(s)           inflateEnd(s)
#define bp_inflatePrime(s, b, v)   inflatePrime((s), (b), (v))
#define bp_inflateSetDict(s, d, l) inflateSetDictionary((s), (d), (l))
#endif

#endif /* KRIPTA_INFLADO_H */
