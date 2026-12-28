/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPEG 2000 que se pinta varias veces se descodifica una (Kripta Studios; bp_muestras_jpx), si se pide igual: la misma parte y la misma
 * reducción. Cada página ha de salir como la de otro documento en el que cada uso tiene su propia imagen, con 1, 2, 4 y 8 hilos, al volver
 * a ella y con poca memoria. */
#include "prueba.h"
#include "bp_internal.h"

enum { LADO = 300, TESELA = 64, USOS = 6, PAGINAS = 8 };

static const uint8_t cabecera[] = { /* SOC, SIZ (tres componentes de 8 bits), COD y QCD, como en jpx_teselas.c */
    0xFF, 0x4F, 0xFF, 0x51, 0, 0x2F, 0, 0, 0, 0, 0, 16, 0, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 0, 0, 16,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 7, 1, 1, 7, 1, 1, 7, 1, 1, 0xFF, 0x52, 0, 0x0C, 0, 0, 0, 1, 1, 2, 2, 2, 0, 1,
    0xFF, 0x5C, 0, 0x0A, 0x40, 0x40, 0x48, 0x48, 0x50, 0x48, 0x48, 0x50};

static void be4(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i));
}

/* 4 x 3 teselas con el contenido al azar: lo que salga, pero siempre lo mismo. */
static size_t ruido(uint8_t *f, int bits) {
    uint32_t s = 28122026;
    memcpy(f, cabecera, sizeof(cabecera));
    f[42] = f[45] = f[48] = (uint8_t)(bits - 1);
    be4(f + 8, 4 * TESELA);
    be4(f + 12, 3 * TESELA);
    be4(f + 24, TESELA);
    be4(f + 28, TESELA);
    uint8_t *p = f + sizeof(cabecera);
    for (int t = 0; t < 12; t++) {
        const uint8_t sot[14] = {0xFF, 0x90, 0, 0x0A, 0, (uint8_t)t, 0, 0, 0, 0, 0, 1, 0xFF, 0x93};
        memcpy(p, sot, 14);
        be4(p + 6, 14 + 400);
        p += 14;
        *p++ = 0xE0;
        for (int k = 1; k < 400; k++) *p++ = (uint8_t)((s = s * 1664525u + 1013904223u) >> 24) % 255;
    }
    *p++ = 0xFF;
    *p++ = 0xD9;
    return (size_t)(p - f);
}

/* Lo que pone cada página: /Iu es la imagen del uso u, y /Gu el estado gráfico que la lleva de máscara suave. */
static const char *const contenido[PAGINAS] = {
    "q 90 0 0 70 5 5 cm /I0 Do Q q 90 0 0 70 105 5 cm /I1 Do Q q 90 0 0 70 205 105 cm /I2 Do Q", /* igual */
    "q 280 0 0 280 5 9 cm /I2 Do Q q 90 0 0 70 5 5 cm /I0 Do Q q 45 0 0 35 105 5 cm /I1 Do Q q 20 0 0 15 200 5 cm /I3 Do Q"
    " q 64 0 0 48 5 100 cm /I4 Do Q q 63 0 0 47 105 100 cm /I5 Do Q", /* reducida: la mitad mide 128 x 96, y se piden dos muestras por píxel */
    "q 90 0 0 70 -40 5 cm /I0 Do Q q 90 0 0 70 260 5 cm /I1 Do Q q 90 0 0 70 260 105 cm /I2 Do Q q 90 0 0 70 105 270 cm /I3 Do Q"
    " q 5 100 90 90 re W n 900 0 0 900 -100 -290 cm /I4 Do Q q 105 100 90 90 re W n 900 0 0 900 -500 -290 cm /I5 Do Q", /* una parte */
    ".2 .4 .8 rg q /G0 gs 0 0 99 300 re f Q q 1 0 0 1 100 0 cm /G1 gs 0 0 99 300 re f Q q 1 0 0 1 200 0 cm /G2 gs 0 0 99 300 re f Q",
    "0 1 0 rg 0 0 300 300 re f q 90 0 0 70 5 5 cm /J0 Do Q q 90 0 0 70 105 5 cm /I1 Do Q q 90 0 0 70 105 105 cm /J2 Do Q"
    " q 90 0 0 70 5 205 cm /J3 Do Q", /* de máscara de otra, y pintada */
    "q 90 0 0 70 5 5 cm /K0 Do Q q 90 0 0 70 105 5 cm /K1 Do Q q 90 0 0 70 105 105 cm /I2 Do Q q 90 0 0 70 5 205 cm /K3 Do Q", /* otros espacios */
    "1 0 0 rg 0 0 300 300 re f q 90 0 0 70 5 5 cm /L0 Do Q q 90 0 0 70 105 5 cm /L1 Do Q q 90 0 0 70 5 105 cm /L2 Do Q", /* con clave de color, de 6 bits */
    "q 90 0 0 70 5 5 cm /I0 Do Q q 100 0 0 80 105 5 cm /I1 Do Q q 75 0 0 58 5 105 cm /I2 Do Q", /* de otra medida, pero todas enteras */
};

/* Con repite, las imágenes de cada letra son la misma en todas partes. */
static void crear(pdf *p, bool repite) {
    static uint8_t f[8192], seis[8192];
    const size_t n = ruido(f, 8), n6 = ruido(seis, 6);
    pdf_arbol(p, PAGINAS, 3, 2);
    const int base = 3 + 2 * PAGINAS; /* por uso: I, G, su grupo, J, K y L */
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        poner(&t, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject <<", LADO, LADO, 4 + 2 * i);
        for (int u = 0; u < USOS; u++) {
            const int o = base + 6 * (repite ? 0 : u);
            poner(&t, " /I%d %d 0 R /J%d %d 0 R /K%d %d 0 R /L%d %d 0 R", u, o, u, o + 3, u, o + 4, u, o + 5);
        }
        poner(&t, " >> /ExtGState <<");
        for (int u = 0; u < USOS; u++) poner(&t, " /G%d %d 0 R", u, base + 6 * (repite ? 0 : u) + 1);
        poner(&t, " >> >> >>");
        pdf_objeto(p, "%s", t.b);
        free(t.b);
        pdf_contenido(p, contenido[i]);
    }
    for (int u = 0; u < USOS; u++) {
        const int o = base + 6 * u;
#define IMAGEN "/Type /XObject /Subtype /Image /Width 256 /Height 192 /Filter /JPXDecode "
        pdf_flujo(p, f, n, IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8");
        pdf_objeto(p, "<< /Type /ExtGState /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >>", o + 2);
        static const char pone[] = "q 80 0 0 60 10 120 cm /I Do Q";
        pdf_flujo(p, pone, sizeof(pone) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 300] /Group << /S /Transparency /CS /DeviceRGB >>"
                  " /Resources << /XObject << /I %d 0 R >> >>", o);
        pdf_flujo(p, f, n, IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8 /SMask %d 0 R", o);
        pdf_flujo(p, f, n, IMAGEN "/Decode [1 0 1 0 1 0]");
        pdf_flujo(p, seis, n6, IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Mask [0 32 0 63 0 63]");
    }
    pdf_acabar(p);
}

int main(void) {
    static uint8_t sola[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const size_t memorias[3] = {0, (size_t)64 * 256 * 192 * 4, (size_t)64 * 256 * 192 * 2}; /* la de siempre, para una entera y para ninguna */
    pdf suyas = {0}, una = {0};
    crear(&suyas, false);
    crear(&una, true);
    for (int memoria = 0; memoria < 3; memoria++) {
        for (int hilos = 1; hilos <= 8; hilos *= 2) {
            bp_doc *const d = pdf_abrir(&una);
            if (memorias[memoria]) d->mem_budget_bytes = memorias[memoria];
            for (int i = 0; i < 2 * PAGINAS; i++) {
                const int pag = i % PAGINAS;
                bp_doc *const c = pdf_abrir(&suyas);
                if (memorias[memoria]) c->mem_budget_bytes = memorias[memoria];
                dibujar(c, pag, LADO, LADO, 1, sola);
                bp_close(c);
                bool hay = false;
                for (size_t j = 0; j < sizeof(sola) && !hay; j++) hay = sola[j] != sola[j % 4];
                COMPROBAR(hay, "página %d: lisa", pag);
                if (i < PAGINAS) { /* en uno recién abierto, donde la primera que se guarda es de esta página */
                    bp_doc *const e = pdf_abrir(&una);
                    if (memorias[memoria]) e->mem_budget_bytes = memorias[memoria];
                    dibujar(e, pag, LADO, LADO, hilos, otra);
                    bp_close(e);
                    COMPROBAR(memcmp(sola, otra, sizeof(sola)) == 0, "página %d, recién abierto, memoria %d, %d hilos: distinta", pag, memoria, hilos);
                }
                const uint64_t antes = d->ig_aciertos;
                dibujar(d, pag, LADO, LADO, hilos, otra);
                COMPROBAR(memcmp(sola, otra, sizeof(sola)) == 0, "página %d, vuelta %d, memoria %d, %d hilos: distinta", pag, i / PAGINAS, memoria, hilos);
                /* la 0, la 3 y la 7 la piden tres veces a la misma reducción */
                COMPROBAR(memoria > 0 || (pag != 0 && pag != 3 && pag != 7) || d->ig_aciertos - antes >= 2, "página %d, vuelta %d, %d hilos: se descodifica cada vez", pag, i / PAGINAS, hilos);
            }
            COMPROBAR(d->ig_bytes <= (d->mem_budget_bytes ? d->mem_budget_bytes / 64 : (size_t)48 << 20), "guarda %zu bytes", d->ig_bytes);
            bp_trim_caches(d);
            COMPROBAR(d->ig_bytes == 0, "bp_trim_caches no las suelta");
            bp_close(d);
        }
    }
    pdf_liberar(&suyas);
    pdf_liberar(&una);
    return resultado("jpx_repetido");
}
