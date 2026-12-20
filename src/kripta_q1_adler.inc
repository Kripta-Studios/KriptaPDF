/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_ADLER (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q2.md §3). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_stream.c lo incluye solo con KRIPTA_Q1_ADLER.
 *
 * FlateDecode sin calcular la suma Adler-32 del envoltorio zlib, como hacen muchos lectores
 * (Quijote 2, pdf.js, MuPDF en modo tolerante). Se valida la cabecera de 2 bytes igual que zlib
 * (método 8, ventana de 32 KiB, FCHECK, sin diccionario) y el cuerpo se descomprime como deflate
 * crudo desde el byte 2.
 *
 * Qué cambia con un flujo dañado. En K0 la suma no decide nada en bp_flate_run: si no cuadra,
 * zlib devuelve Z_DATA_ERROR con toda la salida ya escrita y bp_flate_run la acepta igual
 * (out_pos > 0); si el flujo se corta dentro de la suma, también acepta lo descomprimido. Así que
 * para todo flujo con salida no vacía el resultado es byte a byte el de K0. Los únicos casos en que
 * K0 decidiría distinto son los de salida vacía (un deflate vacío con suma errónea: K0 reintenta
 * en crudo desde el byte 0); ahí se vuelve a la ruta de K0 entera. Errores dentro del cuerpo: el
 * crudo falla en el mismo punto que K0 y, si no había salida, también se vuelve a la ruta de K0
 * (que devuelve -2 y el llamador reintenta en crudo desde el byte 0, como siempre).
 * Lecturas: solo src[0..src_len), igual que K0; la salida crece por realloc como en K0. */
#ifndef KRIPTA_Q1_ADLER_INC
#define KRIPTA_Q1_ADLER_INC

/* Cabecera zlib que zlib aceptaría sin pedir diccionario, con ventana de 32 KiB (CINFO 7). */
static inline bool q1_adler_cabecera(const uint8_t *src, size_t src_len) {
    if (!src || src_len < 3) return false;
    const unsigned cmf = src[0], flg = src[1];
    return (cmf & 0x0Fu) == 8u && (cmf >> 4) == 7u && ((cmf << 8) | flg) % 31u == 0u && !(flg & 0x20u);
}

#endif
