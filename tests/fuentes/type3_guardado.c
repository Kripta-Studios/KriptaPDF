/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los CharProcs que se guardan descodificados (Kripta Studios; src/fuentes/kripta_fuente_type3.inc). Cada página tiene que salir
 * igual en un documento recién abierto que tras dibujar las demás en cualquier orden, tras vaciar las cachés y a la vez que otras:
 * letras con filtros de varias clases, estropeadas, enormes o que faltan; una fuente cuyas letras no caben en lo que se guarda; y
 * una página que se queda sin poder descodificar a mitad del texto, que tiene que perder las mismas letras. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

#include <pthread.h>

enum { LADO = 200, BLANCOS = 500 << 20, PAGINAS = 4, LETRAS = 9, OTRAS = 150 };
enum { PAG = 3, CONT = PAG + PAGINAS, F1 = CONT + PAGINAS, F2, BOMBA, L1, L2 = L1 + LETRAS };

/* n blancos en formato zlib, con un solo bloque: uno y, detrás, copias de 258 del anterior. */
static texto zlib_blancos(size_t n) {
    texto z = {0};
    uint64_t bits = 0;
    int hay = 0;
    anadir(&z, "\x78\x01", 2);
#define PON(v, k) do { bits |= (uint64_t)(v) << hay; hay += (k); while (hay >= 8) { anadir(&z, &(uint8_t){(uint8_t)bits}, 1); bits >>= 8; hay -= 8; } } while (0)
    PON(3, 3);
    PON(0x0A, 8);
    size_t i = 1;
    for (; i + 258 <= n; i += 258) PON(0xA3, 13);
    for (; i < n; i++) PON(0x0A, 8);
    PON(0, 7);
    PON(0, 7);
#undef PON
    const uint64_t m = 65521, a = (1 + 32 * (n % m)) % m, k = n % (2 * m);
    const uint64_t b = (n % m + 32 * ((k * (k + 1) / 2) % m)) % m;
    const uint8_t adler[4] = {(uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&z, adler, sizeof(adler));
    return z;
}

static pdf documento(void) {
    pdf p = {0};
    texto c = {0}, z = zlib_blancos(BLANCOS);
    pdf_arbol(&p, PAGINAS, PAG, 1);
    for (int i = 0; i < PAGINAS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /Font << /F %d 0 R /G %d 0 R >> /XObject << /B %d 0 R >> >> >>",
                   CONT + i, F1, F2, BOMBA);
    pdf_contenido(&p, "0 0 1 rg BT /F 30 Tf 5 150 Td (ABCDE) Tj 0 -40 Td (FGHI) Tj 0 -40 Td 1 0 0 rg (AABBA) Tj ET");
    pdf_contenido(&p, "BT /F 20 Tf 5 170 Td (IHGFEDCBA) Tj 0 -40 Td (EEDDCC) Tj 0 -40 Td 0 1 0 rg /F 9 Tf (GHGHABCDEFGHI) Tj ET");
    poner(&c, "BT /G 10 Tf 12 TL 5 185 Td <");
    for (int i = 0; i < 2 * OTRAS; i++) poner(&c, i % 15 == 14 ? "%02X> Tj T* <" : "%02X", (i * 7) % OTRAS);
    poner(&c, "> Tj ET");
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "q 5 0 0 5 0 0 cm /B Do Q q 5 0 0 5 1 0 cm /B Do Q q 5 0 0 5 2 0 cm /B Do Q q 5 0 0 5 3 0 cm /B Do Q 0 0 1 rg BT /F 5 Tf 5 TL 0 195 Td ");
    for (int i = 0; i < 25; i++) poner(&c, "(GGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGGG) Tj T* ");
    poner(&c, "ET");
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 65 /LastChar 73 "
              "/Widths [1000 1000 1000 1000 1000 1000 1000 1000 1000] /Encoding << /Differences [65 /a /b /c /d /e /f /g /h /i] >> /CharProcs <<");
    for (int i = 0; i < LETRAS; i++)
        if (i != 5) poner(&c, " /%c %d 0 R", (char)(97 + i), L1 + i);
    pdf_objeto(&p, "%s >> >>", c.b);
    c.n = 0;
    poner(&c, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 0 /LastChar %d /Widths [", OTRAS - 1);
    for (int i = 0; i < OTRAS; i++) poner(&c, "1000 ");
    poner(&c, "] /Encoding << /Differences [0");
    for (int i = 0; i < OTRAS; i++) poner(&c, " /x%d", i);
    poner(&c, "] >> /CharProcs <<");
    for (int i = 0; i < OTRAS; i++) poner(&c, " /x%d %d 0 R", i, L2 + i);
    pdf_objeto(&p, "%s >> >>", c.b);
    /* cuatro veces 500 MB que la imagen no necesita: quedan 50 MB, que son 839 letras G de las 1000 */
    /* Con otro filtro detrás, los blancos se sacan todos: de una imagen, el último solo da lo que cabe en sus medidas. */
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /BitsPerComponent 8 /ColorSpace /DeviceGray /Filter [/FlateDecode /DCTDecode]");
    for (int i = 0; i < LETRAS + OTRAS; i++) {
        c.n = 0;
        poner(&c, "1000 0 0 0 1000 1000 d1 %d 0 %d 900 re f", 10 * (i % 40), 200 + 5 * (i % 97));
        if (i == 6) c.n = 0, poner(&c, "1000 0 0 0 1000 1000 d1 0 0 900 900 re f%59900s", " ");
        if (i == 7) poner(&c, "%70000s", " ");
        if (i >= LETRAS) poner(&c, "%40000s", " ");
        texto f = zlib_sin_comprimir(c.b, c.n);
        if (i == 1) pdf_flujo(&p, c.b, c.n, "%s", "");
        else if (i == 3) {
            f.n = 0;
            for (size_t k = 0; k < c.n; k++) poner(&f, "%02x", (unsigned)(uint8_t)c.b[k]);
            pdf_flujo(&p, f.b, f.n, "/Filter /ASCIIHexDecode");
        } else pdf_flujo(&p, f.b, i == 8 ? f.n - 9 : f.n, "%s", i == 2 ? "/Filter [/FlateDecode]" : i == 4 ? "/Filter /FlateDecode /DecodeParms << /Predictor 1 >>" : "/Filter /FlateDecode");
        free(f.b);
    }
    pdf_acabar(&p);
    free(c.b);
    free(z.b);
    return p;
}

static uint8_t sola[PAGINAS][LADO * LADO * 4];
typedef struct { bp_doc *d; int de; bool bien; } hilo;
static void *varias(void *arg) {
    hilo *h = (hilo *)arg;
    uint8_t *px = (uint8_t *)malloc(sizeof(sola[0]));
    h->bien = px != NULL;
    for (int v = 0; px && v < 12; v++) {
        const int i = (h->de + v) % 3; /* la que se agota, no: tarda */
        dibujar(h->d, i, LADO, LADO, 1, px);
        h->bien = h->bien && memcmp(px, sola[i], sizeof(sola[0])) == 0;
        if (v % 5 == 4) bp_trim_caches(h->d);
    }
    free(px);
    return NULL;
}

int main(void) {
    static uint8_t px[LADO * LADO * 4];
    static const uint8_t blanco[3] = {255, 255, 255}, azul[3] = {0, 0, 255};
    pdf p = documento();
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, LADO, LADO, 1, sola[i]);
        bp_close(d);
    }
    comprobar_punto(sola[3], LADO, 4, 2, 197, azul, 0);  /* la primera letra se ve */
    comprobar_punto(sola[3], LADO, 4, 197, 77, blanco, 0); /* y las que ya no se pueden descodificar, no */
    bp_doc *d = pdf_abrir(&p);
    static const int orden[] = {0, 1, 2, 3, 2, 1, 0, 3, 0};
    for (size_t k = 0; k < sizeof(orden) / sizeof(orden[0]); k++) {
        dibujar(d, orden[k], LADO, LADO, 1, px);
        COMPROBAR(memcmp(px, sola[orden[k]], sizeof(px)) == 0, "la página %d cambia en el paso %zu", 1 + orden[k], k);
    }
    bp_close(d);
    d = pdf_abrir(&p);
    pthread_t th[3];
    hilo h[3];
    for (int i = 0; i < 3; i++) {
        h[i] = (hilo){d, i, false};
        COMPROBAR(pthread_create(&th[i], NULL, varias, &h[i]) == 0, "sin hilos");
    }
    for (int i = 0; i < 3; i++) {
        pthread_join(th[i], NULL);
        COMPROBAR(h[i].bien, "una página cambia si se dibuja a la vez que otras");
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("type3_guardado");
}
