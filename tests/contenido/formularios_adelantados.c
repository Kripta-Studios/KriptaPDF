/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los formularios que se inflan por adelantado (src/imagen/kripta_imagen_adelantada.inc): con ellos sale lo mismo que con un hilo,
 * que no adelanta nada. Los hay buenos, cortados, con la suma mal, con otros filtros, ocultos, fuera de la página y que dan mucho más
 * de lo que ocupan; en documentos nuevos y en uno ya usado, en orden y al revés. Se usan de verdad, no queda memoria apartada, y los que
 * se tiran hacen que se deje de adelantar. Sale con 0 si todo va bien. */
#include "prueba.h"
#include "bp_internal.h"

enum { LADO = 220, PAGINAS = 5, FORMAS = 10, PRIMERA = 3, FORMA = PRIMERA + 2 * PAGINAS, CAPA = FORMA + FORMAS };

static uint32_t semilla = 20261229u;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

/* Curvas de colores hasta pasar de n bytes. */
static texto curvas(size_t n) {
    texto t = {0};
    while (t.n < n) {
        poner(&t, "%.2f %.2f %.2f rg %.1f %.1f m", azar(0, 1), azar(0, 1), azar(0, 1), azar(0, 200), azar(0, 200));
        for (int i = 0; i < 4; i++)
            poner(&t, " %.1f %.1f %.1f %.1f %.1f %.1f c", azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200));
        poner(&t, " f\n");
    }
    return t;
}

/* Bits de un bloque deflate de códigos fijos. */
typedef struct { texto t; uint32_t b; int n; } bits;
static void meter(bits *s, uint32_t v, int n) {
    for (int i = 0; i < n; i++) {
        s->b |= (v >> i & 1u) << s->n;
        if (++s->n == 8) {
            const uint8_t c = (uint8_t)s->b;
            anadir(&s->t, &c, 1);
            s->b = 0;
            s->n = 0;
        }
    }
}
static void codigo(bits *s, uint32_t v, int n) { for (int i = n; i-- > 0;) meter(s, v >> i & 1u, 1); }

/* n veces 258 espacios y después c. */
static texto bomba(int n, const char *c) {
    bits s = {0};
    uint32_t a = 1, b = 0;
    anadir(&s.t, "\x78\x01", 2);
    meter(&s, 1, 1);
    meter(&s, 1, 2);
    codigo(&s, 0x30u + ' ', 8);
    for (int i = 0; i < n; i++) {
        codigo(&s, 0xC5, 8); /* 258 */
        codigo(&s, 0, 5);    /* del byte de antes */
    }
    for (const char *p = c; *p; p++) codigo(&s, 0x30u + (uint8_t)*p, 8);
    codigo(&s, 0, 7);
    if (s.n) meter(&s, 0, 8 - s.n);
    for (int64_t i = 0; i < 1 + (int64_t)n * 258; i++) {
        a = (a + ' ') % 65521u;
        b = (b + a) % 65521u;
    }
    for (const char *p = c; *p; p++) {
        a = (a + (uint8_t)*p) % 65521u;
        b = (b + a) % 65521u;
    }
    const uint8_t adler[4] = {(uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&s.t, adler, sizeof(adler));
    return s.t;
}

static pdf hacer(void) {
    static const char *const pinta[PAGINAS] = {
        "/F0 Do /F1 Do /F2 Do /F0 Do", "/F3 Do /F4 Do /F5 Do /F6 Do", "/F7 Do q 1 0 0 1 900 900 cm /F0 Do Q q 0 0 0 0 re W n /F1 Do Q",
        "/F8 Do /F9 Do /F1 Do", "/F2 Do /F9 Do /F8 Do /F7 Do /F6 Do /F5 Do /F4 Do /F3 Do /F1 Do /F0 Do"};
    pdf p = {0};
    texto k = {0}, x = {0};
    for (int i = 0; i < PAGINAS; i++) poner(&k, " %d 0 R", PRIMERA + 2 * i);
    for (int i = 0; i < FORMAS; i++) poner(&x, "/F%d %d 0 R", i, FORMA + i);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [%d 0 R] /D << /OFF [%d 0 R] >> >> >>", CAPA, CAPA);
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s ] >>", PAGINAS, k.b);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /XObject << %s >> >> >>",
                   PRIMERA + 2 * i + 1, x.b);
        texto c = curvas(3000);
        poner(&c, "%s\n", pinta[i]);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int i = 0; i < FORMAS; i++) {
        texto c = curvas(i == 9 ? 2000 : 60000 + (size_t)i * 9000), z = i == 8 ? bomba(32000, "1 0 0 rg 20 20 90 90 re f ") : zlib_sin_comprimir(c.b, c.n);
        size_t n = z.n;
        if (i == 3) z.b[n - 1] ^= 1;
        if (i == 4) n = n * 2 / 3;
        char capa[40] = "";
        if (i == 7) snprintf(capa, sizeof(capa), "/OC %d 0 R", CAPA);
        if (i == 6) {
            texto h = {0};
            for (size_t j = 0; j < n; j++) poner(&h, "%02x", (unsigned)(uint8_t)z.b[j]);
            poner(&h, ">");
            free(z.b);
            z = h;
            n = h.n;
        }
        pdf_flujo(&p, z.b, n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency /I true >> %s /Filter %s", capa,
                  i == 5 ? "[/FlateDecode]" : i == 6 ? "[/ASCIIHexDecode /FlateDecode]" : i == 2 ? "/FlateDecode /DecodeParms << /Predictor 1 >>" : "/FlateDecode");
        free(z.b);
        free(c.b);
    }
    pdf_objeto(&p, "<< /Type /OCG /Name (capa) >>");
    pdf_acabar(&p);
    free(k.b);
    free(x.b);
    return p;
}

static void sin_restos(bp_doc *d, const char *que) {
    bp_adelanto_esperar(d);
    COMPROBAR(d->adl_vivos == 0, "%s: quedan %d bytes apartados", que, (int)d->adl_vivos);
}

int main(void) {
    static uint8_t bien[PAGINAS][LADO * LADO * 4], px[LADO * LADO * 4];
    pdf p = hacer();
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, LADO, LADO, 1, bien[i]);
        COMPROBAR(d->adl_cogidas[2] + d->adl_tiradas[2] == 0, "con un hilo se adelanta");
        bp_close(d);
    }
    uint64_t cogidas = 0;
    const int hilos[] = {2, 3, 4, 8};
    for (int v = 0; v < SEGUN_SANEADOR(2, 1, 1) || (cogidas == 0 && v < 40); v++)
        for (int h = 0; h < 4; h++)
            for (int i = 0; i < PAGINAS; i++) {
                bp_doc *d = pdf_abrir(&p);
                dibujar(d, i, LADO, LADO, hilos[h], px);
                COMPROBAR(memcmp(px, bien[i], sizeof(px)) == 0, "página %d distinta con %d hilos, vuelta %d", i + 1, hilos[h], v + 1);
                sin_restos(d, "nuevo");
                cogidas += d->adl_cogidas[2];
                bp_close(d);
            }
    COMPROBAR(cogidas > 0, "no se usa ninguno");
    for (int h = 0; h < 4; h++) {
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 4 * PAGINAS; k++) {
            const int i = k / PAGINAS % 2 ? PAGINAS - 1 - k % PAGINAS : k % PAGINAS;
            dibujar(d, i, LADO, LADO, hilos[h], px);
            COMPROBAR(memcmp(px, bien[i], sizeof(px)) == 0, "página %d distinta con %d hilos en un documento usado, vez %d", i + 1, hilos[h], k + 1);
        }
        const uint64_t antes = d->adl_tiradas[2] + d->adl_cogidas[2];
        d->adl_tiradas[2] += 1000;
        dibujar(d, 4, LADO, LADO, hilos[h], px);
        COMPROBAR(memcmp(px, bien[4], sizeof(px)) == 0, "distinta al dejar de adelantar");
        sin_restos(d, "usado");
        COMPROBAR(d->adl_tiradas[2] + d->adl_cogidas[2] <= antes + 1000 + 8, "se sigue adelantando");
        bp_close(d);
    }
    for (int k = 0; k < 6; k++) { /* cerrar enseguida, con hilos a medias */
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 2, LADO, LADO, 8, px);
        bp_close(d);
    }
    pdf_liberar(&p);
    return resultado("formularios_adelantados");
}
