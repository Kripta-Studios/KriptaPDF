/* SPDX-License-Identifier: AGPL-3.0-only */
/* Segmentos JBIG2 hechos a mano para las pruebas (Kripta Studios; ITU-T T.88, 7.2): cabeceras, diccionarios de símbolos Huffman,
 * regiones de texto sin instancias y regiones genéricas sin datos. Detrás de prueba.h. */
#ifndef KRIPTA_JBIG2_SEGMENTOS_H
#define KRIPTA_JBIG2_SEGMENTOS_H

/* El dibujo de tests/imagen/jbig2.c: un diccionario de símbolos aritmético, la región de texto que lo usa (40 x 32) y otra imagen
 * igual que no necesita ninguno. */
static const char hex_globales[] =
    "000000020000000000002d000003fffdff02fefefe00000004000000044a7f4065ce8cc89ce6f176a4fa5a6591d295a035733dded39440b0";
static const char hex_local[] =
    "0000000130000100000013000000280000002000000000000000000000000000000306200201000000260000002800000020000000000000"
    "00000000100000000fa95a2a8559988622404a02b47ae2d7";
static const char hex_entera[] =
    "0000000130000100000013000000280000002000000000000000000000000000000226000100000073000000280000002000000000000000"
    "00000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22a70fd4c6833044375c6e35bcf7146d4e8374342404cd5"
    "558809d4e5f706da06baf82904eaf7f3fef3db1f7fff7fff7fff70c86757fa143790a2fdbfc3e8e440d0e152";

static inline void entero(texto *t, uint32_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) {
        const uint8_t b = (uint8_t)(v >> (8 * i));
        anadir(t, &b, 1);
    }
}

/* La cabecera de un segmento de la página 1, que cita a otro si cita > 0. Los números van en 4 bytes. */
static inline void segmento(texto *t, uint32_t num, int tipo, uint32_t cita, size_t largo) {
    entero(t, 100000 + num, 4);
    entero(t, (uint32_t)tipo, 1);
    entero(t, cita ? 0x20 : 0, 1);
    if (cita) entero(t, 100000 + cita, 4);
    entero(t, 1, 1);
    entero(t, (uint32_t)largo, 4);
}

static inline void pagina(texto *t, uint32_t w, uint32_t h) {
    segmento(t, 1, 48, 0, 19);
    entero(t, w, 4);
    entero(t, h, 4);
    for (int i = 0; i < 11; i++) entero(t, 0, 1);
}

static inline void region(texto *t, uint32_t w, uint32_t h) {
    entero(t, w, 4);
    entero(t, h, 4);
    for (int i = 0; i < 9; i++) entero(t, 0, 1); /* en (0, 0) y con OR */
}

typedef struct bits {
    texto *t;
    int libres;
} bits;

static inline void poner_bits(bits *b, uint32_t v, int n) {
    while (n-- > 0) {
        if (b->libres == 0) {
            entero(b->t, 0, 1);
            b->libres = 8;
        }
        b->libres--;
        b->t->b[b->t->n - 1] = (char)(b->t->b[b->t->n - 1] | (int)(((v >> n) & 1u) << b->libres));
    }
}

/* Una racha de la tabla B.1: 0 o al menos 65808. */
static inline void racha(bits *b, uint32_t v) {
    if (v == 0) {
        poner_bits(b, 0, 5);
    } else {
        poner_bits(b, 7, 3);
        poner_bits(b, v - 65808, 32);
    }
}

/* Un diccionario Huffman que exporta n símbolos: nuevos y de ancho 0, o los del segmento que cita. */
static inline void diccionario(texto *t, uint32_t num, uint32_t cita, uint32_t n) {
    texto d = {0};
    entero(&d, 1, 2);
    entero(&d, n, 4);
    entero(&d, cita ? 0 : n, 4);
    bits b = {&d, 0};
    if (!cita) {
        poner_bits(&b, 0, 1);                                  /* altura 1 (B.4) */
        for (uint32_t i = 0; i < n; i++) poner_bits(&b, 0, 1); /* anchos 0 (B.2) */
        poner_bits(&b, 63, 6);                                 /* no hay más */
        poner_bits(&b, 0, 5);                                  /* mapa colectivo sin comprimir */
        b.libres = 0;
    }
    racha(&b, 0);
    racha(&b, n);
    segmento(t, num, 0, cita, d.n);
    anadir(t, d.b, d.n);
    free(d.b);
}

/* Una región genérica inmediata sin datos: pasado el final se leen unos, y sale un dibujo fijo. */
static inline void generica(texto *t, uint32_t num, uint32_t w, uint32_t h) {
    static const uint8_t at[8] = {3, 0xFF, 0xFD, 0xFF, 2, 0xFE, 0xFE, 0xFE};
    segmento(t, num, 38, 0, 17 + 1 + sizeof(at));
    region(t, w, h);
    entero(t, 0, 1); /* aritmética, plantilla 0, sin predicción típica */
    anadir(t, at, sizeof(at));
}

/* Una región de texto Huffman sin instancias, que cita el diccionario cita. */
static inline void texto_vacio(texto *t, uint32_t num, uint32_t cita, uint32_t w, uint32_t h) {
    segmento(t, num, 6, cita, 17 + 6 + 4);
    region(t, w, h);
    entero(t, 0x200, 2);
    entero(t, 0, 4);
    entero(t, 0, 4);
}

#endif
