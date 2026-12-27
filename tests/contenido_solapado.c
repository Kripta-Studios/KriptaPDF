/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del /Contents grande en varios flujos comprimidos (Kripta Studios): se descomprimen solapados, sus trozos se leen en
 * varios hilos y estos adelantan lo que saben del dibujo suponiendo el estado gráfico (rótulos que se ven, polígonos de menos de un
 * píxel, colores). Se acierte o no, el dibujo es el de un solo hilo, que no adelanta nada:
 *  - rótulos con la misma fuente y matriz de principio a fin, y otros en los que cambian a mitad de trozo la fuente, el cuerpo,
 *    la CTM, los espaciados, el modo, el alfa, el recorte o el color, y Tj seguidos, que dependen de lo que avanza el anterior;
 *  - polígonos diminutos con la CTM que se supone y con otra;
 *  - flujos vacíos, de un trozo (1 MiB) justo, con un bloque final sin bytes, pequeños entre dos grandes, y uno que no es Deflate;
 *  - un flujo dañado o cortado, el primero o el de en medio: lo que va detrás no cambia de sitio.
 *  - una fuente cuyas letras cuestan tanto de construir que se acaban los pasos de la página (KF_MAX_PASOS): las letras que se
 *    quedan sin ellos son siempre las mismas, las últimas del contenido.
 * Casi todo son comentarios que no se comprimen: las bandas, sin las que no se adelantan rótulos, piden 16 MiB comprimidos.
 * Y dos documentos a la vez, para que los hilos se crucen. Sale con 0 si todo va bien. */
#include "prueba.h"
#include <pthread.h>
#include <zlib.h>

enum { LADO = 240, TROZO = 1 << 20, LETRAS = 94, FLUJOS = 6, PX = LADO * LADO * 4 };

static unsigned azar(unsigned *s) { return (*s = *s * 1103515245u + 12345u) >> 16; }

typedef enum tipo { IGUALES, CAMBIAN, POLIGONOS, MEZCLA, CARAS } tipo;

static void rotulo(texto *d, unsigned *s, int fuente, int cuerpo) {
    static const char *const palabra[] = {"Kripta", "a(b)c", "\\101\\102", "x", "", "gigante 7", "...", "Wj"};
    poner(d, "BT /F%d %d Tf 1 0 0 1 %u %u Tm (%s) Tj ET\n", fuente, cuerpo, azar(s) % LADO, azar(s) % LADO, palabra[azar(s) % 8]);
}

static void cambio(texto *d, unsigned *s) {
    switch (azar(s) % 12) {
    case 0: poner(d, "q 0.9 0.1 -0.1 0.9 5 5 cm\n"); for (int i = 0; i < 40; i++) rotulo(d, s, 1, 9); poner(d, "Q\n"); break;
    case 1: poner(d, "%u Tc\n", azar(s) % 3); break;
    case 2: poner(d, "%u Tw\n", azar(s) % 5); break;
    case 3: poner(d, "%u Tz\n", 80 + azar(s) % 40); break;
    case 4: poner(d, "%u Ts\n", azar(s) % 4); break;
    case 5: poner(d, "q %u Tr 0.3 w\n", azar(s) % 4); for (int i = 0; i < 9; i++) rotulo(d, s, 1, 8); poner(d, "Q\n"); break;
    case 6: poner(d, "q /G gs\n"); for (int i = 0; i < 20; i++) rotulo(d, s, 1, 8); poner(d, "Q\n"); break;
    case 7: poner(d, "q %u %u 90 70 re W n\n", azar(s) % 150, azar(s) % 150); for (int i = 0; i < 30; i++) rotulo(d, s, 1, 8); poner(d, "Q\n"); break;
    case 8: poner(d, "0.%u 0.2 0.%u rg\n", azar(s) % 10, azar(s) % 10); break;
    case 9: poner(d, "/DeviceGray cs 0.%u sc\n", azar(s) % 10); break;
    case 10: poner(d, "/DeviceRGB cs 0.%u 0 1 sc\n", azar(s) % 10); break;
    case 11: poner(d, "BT /F2 7 Tf 1 0 0 1 %u %u Tm (uno) Tj (dos) Tj 0 -8 Td [(tr) -90 (es)] TJ (cuatro) ' ET\n", azar(s) % LADO, azar(s) % LADO); break;
    }
}

static void poligono(texto *d, unsigned *s) {
    const unsigned x = azar(s) % LADO, y = azar(s) % LADO;
    poner(d, "/DeviceRGB cs 0.%u 0.4 0.%u sc %u.2 %u.3 m %u.%u %u.4 l %u.5 %u.9 l h f\n", azar(s) % 10, azar(s) % 10, x, y, x,
          6 + azar(s) % 4, y, x, y);
}

/* n bytes justos: DIBUJO de órdenes, repartidas, y lo demás, comentarios. */
enum { DIBUJO = 700 * 1024 };
static void comentario(texto *d, unsigned *s, size_t n) {
    hacer_sitio(d, n);
    for (size_t i = 0; i + 1 < n; i++) d->b[d->n++] = i % 1000 == 0 ? '%' : i % 1000 == 999 ? '\n' : (char)(33 + azar(s) % 94);
    d->b[d->n++] = '\n';
}

static texto contenido(tipo que, size_t n, unsigned s) {
    texto d = {0};
    if (n == 0) {
        hacer_sitio(&d, 1);
        d.b[0] = '\0';
        return d;
    }
    poner(&d, "Q Q q %s 0 0 1 0 0 cm\n", s % 2 == 0 && que != IGUALES ? "0.9" : "1");
    const size_t veces = n / DIBUJO;
    size_t dibujo = 0;
    unsigned ruido = s + 1;
    for (unsigned k = 0; d.n + 8192 < n; k++) {
        const size_t antes = d.n;
        switch (que) {
        case IGUALES: rotulo(&d, &s, 1, 8); break;
        case CAMBIAN:
            if (k % 97 == 0) cambio(&d, &s);
            rotulo(&d, &s, 1 + (int)(k / 5000 % 2), 6 + (int)(k / 3000 % 5));
            break;
        case POLIGONOS: poligono(&d, &s); break;
        case MEZCLA:
            if (k % 400 == 0) cambio(&d, &s);
            if (k % 3 == 0) rotulo(&d, &s, 1, k % 7 == 0 ? 8 : 0);
            else poligono(&d, &s);
            break;
        case CARAS: { /* un rótulo con la fuente y, tras él, cada letra una vez, de ocho en ocho */
            for (unsigned c = k == 0 ? 0 : 8 * (k - 1); c < (k == 0 ? 1 : 8 * k) && c < LETRAS; c++) {
                if (c % 8 == 0) poner(&d, "BT /F3 20 Tf 1 0 0 1 0 0 Tm (!) Tj ET\n");
                const char l = (char)(33 + c * 37 % LETRAS); /* tal cual: un rótulo con códigos \ooo no se adelanta */
                if (l != '(' && l != ')' && l != '\\') poner(&d, "BT /F3 20 Tf 1 0 0 1 %u %u Tm (%c) Tj ET\n", c % 10 * 24, c / 10 * 24, l);
            }
            const size_t hueco = k == 0 ? 3 * (size_t)TROZO : TROZO * 3 / 4, sitio = n - d.n - 7000;
            comentario(&d, &ruido, hueco < sitio ? hueco : sitio);
            continue;
        }
        }
        dibujo += d.n - antes;
        if (dibujo > 3000 && veces > 1) {
            const size_t sitio = n - d.n - 8000, quiere = dibujo * (veces - 1);
            if (d.n + 8192 < n) comentario(&d, &ruido, quiere < sitio ? quiere : sitio);
            dibujo = 0;
        }
    }
    comentario(&d, &ruido, n - d.n);
    d.b[d.n] = '\0';
    return d;
}

/* El programa de /F3, un CFF: cada letra es una caja y, antes, tres millones de operaciones que no dejan nada. */
static void cff_numero(texto *t, int v) {
    const uint8_t b[] = {28, (uint8_t)((unsigned)v >> 8), (uint8_t)v};
    anadir(t, b, 3);
}
static void cff_indice(texto *t, const texto *v, int n) {
    unsigned p = 1;
    anadir(t, (const uint8_t[]){(uint8_t)(n >> 8), (uint8_t)n}, 2);
    if (n == 0) return;
    anadir(t, "\4", 1);
    for (int i = 0; i <= n; i++) {
        anadir(t, (const uint8_t[]){(uint8_t)(p >> 24), (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p}, 4);
        if (i < n) p += (unsigned)v[i].n;
    }
    for (int i = 0; i < n; i++) anadir(t, v[i].b, v[i].n);
}
static texto cff_cara(void) {
    enum { G = LETRAS + 1 };
    texto subr[4] = {{0}}, letra[G] = {{0}}, nombre = {0}, dicc = {0}, r = {0};
    for (int i = 0; i < 200; i++) { cff_numero(&subr[0], 0); anadir(&subr[0], "\14\22", 2); } /* 0 drop */
    for (int k = 1; k < 4; k++) for (int i = 0; i < 20; i++) { cff_numero(&subr[k], k - 1 - 107); anadir(&subr[k], "\35", 1); }
    for (int k = 0; k < 4; k++) anadir(&subr[k], "\13", 1);
    for (int i = 0; i < G; i++) {
        if (i > 0) {
            const int v[] = {20 * (i % 20), 3 * i, 300 + i, 300 + 2 * i, -300 - i};
            cff_numero(&letra[i], 3 - 107);
            anadir(&letra[i], "\35", 1);
            cff_numero(&letra[i], v[0]); cff_numero(&letra[i], v[1]); anadir(&letra[i], "\25", 1);
            for (int k = 2; k < 5; k++) { cff_numero(&letra[i], v[k]); anadir(&letra[i], k == 3 ? "\7" : "\6", 1); }
        }
        anadir(&letra[i], "\16", 1);
    }
    anadir(&nombre, "CARA", 4);
    anadir(&r, "\1\0\4\4", 4);
    cff_indice(&r, &nombre, 1);
    enum { DICC = 13 }; /* su índice, 2 + 1 + 8 bytes más; charset y Encoding, los de siempre, y Private, vacío */
    texto globales = {0};
    cff_indice(&globales, subr, 4);
    const size_t sitio = r.n + 11 + DICC + 2 + globales.n;
    anadir(&dicc, (const uint8_t[]){29, (uint8_t)(sitio >> 24), (uint8_t)(sitio >> 16), (uint8_t)(sitio >> 8), (uint8_t)sitio, 17,
                                     139, 15, 139, 16, 139, 139, 18}, DICC);
    cff_indice(&r, &dicc, 1);
    cff_indice(&r, NULL, 0); /* sin textos: los nombres son los de siempre */
    anadir(&r, globales.b, globales.n);
    cff_indice(&r, letra, G);
    for (int k = 0; k < 4; k++) free(subr[k].b);
    for (int i = 0; i < G; i++) free(letra[i].b);
    free(nombre.b); free(dicc.b); free(globales.b);
    return r;
}

typedef enum forma { NORMAL, SIN_COMPRIMIR, FINAL_VACIO, CORTADO, ROTO } forma;
typedef struct flujo { tipo que; size_t n; forma como; } flujo;

static void meter(pdf *p, const flujo *f, unsigned s) {
    texto c = contenido(f->que, f->n, s);
    if (f->como == SIN_COMPRIMIR) {
        pdf_flujo(p, c.b, c.n, "%s", " ");
        free(c.b);
        return;
    }
    const uLong cabe = compressBound((uLong)c.n) + 64;
    uint8_t *z = (uint8_t *)malloc(cabe);
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (!z || deflateInit(&zs, 1) != Z_OK) exit(2);
    zs.next_in = (Bytef *)c.b;
    zs.avail_in = (uInt)c.n;
    zs.next_out = z;
    zs.avail_out = (uInt)cabe;
    if (f->como == FINAL_VACIO) deflate(&zs, Z_FULL_FLUSH); /* y luego, un bloque final sin bytes */
    if (deflate(&zs, Z_FINISH) != Z_STREAM_END) exit(2);
    size_t n = zs.total_out;
    deflateEnd(&zs);
    if (f->como == CORTADO) n = n * 3 / 5;
    if (f->como == ROTO) for (size_t i = n / 2; i < n / 2 + 40; i++) z[i] ^= 0x5a;
    pdf_flujo(p, (const char *)z, n, "/Filter /FlateDecode");
    free(z);
    free(c.b);
}

static pdf pdf_de(const flujo *f, int n) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto lista = {0};
    poner(&lista, " ");
    for (int i = 0; i < n; i++) poner(&lista, "%d 0 R ", 4 + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents [%s] /Resources << /ExtGState << /G << /ca 0.5 >> >>"
                   " /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"
                   " /F2 << /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >>"
                   " /F3 << /Type /Font /Subtype /Type1 /BaseFont /CARA /FontDescriptor %d 0 R >> >> >> >>", LADO, LADO, lista.b, 4 + n);
    for (int i = 0; i < n; i++) meter(&p, &f[i], 17u + 5u * (unsigned)i);
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /CARA /Flags 32 /FontBBox [0 0 1000 1000] /ItalicAngle 0 /Ascent 900"
                   " /Descent -200 /CapHeight 700 /StemV 80 /FontFile3 %d 0 R >>", 5 + n);
    texto cara = cff_cara();
    pdf_flujo(&p, cara.b, cara.n, "/Subtype /Type1C");
    free(cara.b);
    pdf_acabar(&p);
    free(lista.b);
    return p;
}

typedef struct caso { const char *nombre; int n; flujo f[FLUJOS]; } caso;

static void probar(const caso *c, int vueltas) {
    static const int hilos[] = {4, 8, 16};
    pdf p = pdf_de(c->f, c->n);
    uint8_t *uno = (uint8_t *)malloc(PX), *px = (uint8_t *)malloc(PX);
    if (!uno || !px) exit(2);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, uno);
    int tinta = 0;
    for (int i = 0; i < PX; i += 4) tinta += uno[i] != 255 || uno[i + 1] != 255 || uno[i + 2] != 255;
    COMPROBAR(tinta > LADO * LADO / 50, "%s: casi no pinta (%d píxeles)", c->nombre, tinta);
    for (int v = 0; v < vueltas * 3; v++) {
        if (v % 3 == 0 && v > 0) { /* con la fuente por cargar y sin contornos guardados */
            bp_close(d);
            d = pdf_abrir(&p);
        }
        dibujar(d, 0, LADO, LADO, hilos[v % 3], px);
        int distintos = 0;
        for (int i = 0; i < PX; i += 4) distintos += memcmp(px + i, uno + i, 4) != 0;
        COMPROBAR(distintos == 0, "%s: %d píxeles distintos con 1 y con %d hilos", c->nombre, distintos, hilos[v % 3]);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(uno);
    free(px);
}

#define MB *(size_t)TROZO / 4
static const caso casos[] = {
    {"rótulos iguales", 3, {{IGUALES, 1 MB, NORMAL}, {IGUALES, 11 MB, NORMAL}, {IGUALES, 90 MB, NORMAL}}},
    {"rótulos que cambian", 3, {{IGUALES, 2 MB, NORMAL}, {CAMBIAN, 41 MB, NORMAL}, {CAMBIAN, 50 MB, NORMAL}}},
    {"polígonos", 2, {{POLIGONOS, 30 MB, NORMAL}, {POLIGONOS, 60 MB, NORMAL}}},
    {"mezcla", 4, {{MEZCLA, 22 MB, NORMAL}, {MEZCLA, 40 * 1024, NORMAL}, {MEZCLA, 31 MB, NORMAL}, {MEZCLA, 42 MB, NORMAL}}},
    {"tamaños justos", 6, {{MEZCLA, 4 MB, NORMAL}, {MEZCLA, 0, NORMAL}, {IGUALES, 24 MB, FINAL_VACIO}, {MEZCLA, TROZO + 1, FINAL_VACIO},
                           {POLIGONOS, TROZO - 1, NORMAL}, {CAMBIAN, 60 MB, NORMAL}}},
    {"sin bandas", 3, {{MEZCLA, 4 MB, NORMAL}, {CAMBIAN, 15 MB, NORMAL}, {MEZCLA, 16 MB, NORMAL}}},
    {"uno sin comprimir", 3, {{MEZCLA, 32 MB, NORMAL}, {MEZCLA, 7 MB, SIN_COMPRIMIR}, {MEZCLA, 51 MB, NORMAL}}},
    {"el primero, roto", 3, {{MEZCLA, 31 MB, ROTO}, {MEZCLA, 15 MB, NORMAL}, {CAMBIAN, 44 MB, NORMAL}}},
    {"el de en medio, roto", 4, {{IGUALES, 18 MB, NORMAL}, {CAMBIAN, 26 MB, ROTO}, {CAMBIAN, 25 MB, NORMAL}, {MEZCLA, 23 MB, NORMAL}}},
    {"el de en medio, cortado", 3, {{IGUALES, 28 MB, NORMAL}, {CAMBIAN, 35 MB, CORTADO}, {IGUALES, 49 MB, NORMAL}}},
    {"letras caras", 1, {{CARAS, 112 MB, NORMAL}}},
    {"el último, cortado", 2, {{IGUALES, 48 MB, NORMAL}, {IGUALES, 56 MB, CORTADO}}},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static void *otro(void *arg) {
    probar(arg, 1);
    return NULL;
}

int main(void) {
    for (int i = 0; i < CASOS; i++) probar(&casos[i], 2);
    pthread_t h;
    if (pthread_create(&h, NULL, otro, (void *)&casos[0]) == 0) {
        probar(&casos[1], 1);
        pthread_join(h, NULL);
    }
    return resultado("contenido_solapado");
}
