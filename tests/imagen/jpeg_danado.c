/* SPDX-License-Identifier: AGPL-3.0-only */
/* DCTDecode cortado o con el final dañado (Kripta Studios; ISO 32000-1, 7.4.8; ITU-T T.81): se pinta lo que se ha podido leer, y lo que
 * falta, como un bloque sin coeficientes (128 en cada componente, A.3.1), que es lo que dejan libjpeg y los lectores que lo usan. De base y
 * progresivo, de una y tres componentes, con y sin intervalos de reinicio, sin marcador final o con otro en su sitio, y con un código
 * imposible en medio. Sale lo mismo con 1, 2, 4 y 8 hilos, por ventanas, y reducido de uno grande. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64, GRANDE = 2560, CHICO = 320 };

typedef struct {
    int lado, comps;
    bool progresivo;
    bool reinicio;     /* un intervalo por fila de MCU */
    int bloques;       /* los MCU que trae: al llegar ahí se corta */
    int mala;          /* la fila de MCU que empieza con un código imposible, o -1 */
    const char *fin;   /* lo que va detrás de los datos */
    size_t nfin;
} caso_jpeg;

static struct { uint8_t *b; size_t n, cap; unsigned v; int bits; } sal;

static void meter(unsigned v, int n) {
    while (n-- > 0) {
        sal.v = sal.v << 1 | (v >> n & 1u);
        if (++sal.bits < 8) continue;
        if (sal.n + 2 > sal.cap) sal.b = realloc(sal.b, sal.cap = 2 * sal.cap + 4096);
        if (!sal.b) exit(2);
        sal.b[sal.n++] = (uint8_t)sal.v;
        if ((sal.v & 255u) == 255u) sal.b[sal.n++] = 0;
        sal.bits = 0;
    }
}

/* Todos los bloques a 148: la diferencia DC del primero de cada intervalo es 20 («10» y cinco bits) y las demás cero («0»); y de base,
 * detrás, el fin de bloque («0»). «11» no es ningún código. Las otras componentes, siempre a cero. */
static pdf documento(const caso_jpeg *c) {
    texto j = {0};
    uint8_t cab[128];
    const int m = c->lado / 8;
    anadir(&j, "\xff\xd8\xff\xdb\x00\x43\x00", 7);
    for (int i = 0; i < 64; i++) anadir(&j, "\x08", 1);
    const uint8_t sof[10] = {0xff, c->progresivo ? 0xc2 : 0xc0, 0, (uint8_t)(8 + 3 * c->comps), 8, (uint8_t)(c->lado >> 8), (uint8_t)c->lado,
                             (uint8_t)(c->lado >> 8), (uint8_t)c->lado, (uint8_t)c->comps};
    anadir(&j, sof, sizeof(sof));
    for (int k = 1; k <= c->comps; k++) {
        const uint8_t comp[3] = {(uint8_t)k, 0x11, 0};
        anadir(&j, comp, sizeof(comp));
    }
    anadir(&j, cab, de_hex("ffc400150001010000000000000000000000000000" "0005" "ffc40014100100000000000000000000000000000000", cab, sizeof(cab)));
    const uint8_t dri[6] = {0xff, 0xdd, 0, 4, (uint8_t)(m >> 8), (uint8_t)m};
    if (c->reinicio) anadir(&j, dri, sizeof(dri));
    const uint8_t sos[5] = {0xff, 0xda, 0, (uint8_t)(6 + 2 * c->comps), (uint8_t)c->comps};
    anadir(&j, sos, sizeof(sos));
    for (int k = 1; k <= c->comps; k++) {
        const uint8_t comp[2] = {(uint8_t)k, 0};
        anadir(&j, comp, sizeof(comp));
    }
    anadir(&j, c->progresivo ? "\x00\x00\x00" : "\x00\x3f\x00", 3);
    sal.n = 0;
    sal.bits = 0;
    for (int b = 0; b < c->bloques; b++) {
        if (c->reinicio && b > 0 && b % m == 0) {
            while (sal.bits) meter(1, 1);
            anadir(&j, sal.b, sal.n);
            sal.n = 0;
            const uint8_t rst[2] = {0xff, (uint8_t)(0xd0 + (b / m + 7) % 8)};
            anadir(&j, rst, sizeof(rst));
        }
        if (c->mala == b / m && b % m == 0) meter(3, 2);
        for (int k = 0; k < c->comps; k++) {
            const bool primero = k == 0 && (c->reinicio ? b % m == 0 : b == 0);
            meter(primero ? 0x54 : 0, primero ? 7 : 1);
            if (!c->progresivo) meter(0, 1);
        }
    }
    while (sal.bits) meter(1, 1);
    anadir(&j, sal.b, sal.n);
    anadir(&j, c->fin, c->nfin);

    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Resources << /XObject << /I 5 0 R >> >> /Contents 4 0 R >>");
    pdf_contenido(&p, "64 0 0 64 0 0 cm /I Do");
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /%s /Width %d /Height %d /BitsPerComponent 8 /Filter /DCTDecode",
              c->comps == 1 ? "DeviceGray" : "DeviceRGB", c->lado, c->lado);
    pdf_acabar(&p);
    free(j.b);
    return p;
}

/* El MCU (x, y) es de los que han llegado. El que se corta puede haberse leído o no: -1. */
static int llega(const caso_jpeg *c, int x, int y) {
    const int m = c->lado / 8, b = y * m + x;
    if (c->mala >= 0 && (c->reinicio ? y == c->mala : y >= c->mala)) return 0;
    return b < c->bloques ? 1 : b < c->bloques + 8 && y == (c->bloques - 1) / m ? -1 : 0;
}

static void caso(const char *nombre, caso_jpeg c) {
    static uint8_t px[CHICO * CHICO * 4], otra[CHICO * CHICO * 4];
    const int n = c.lado > LADO ? CHICO : LADO, m = c.lado / 8;
    pdf p = documento(&c);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, n, n, 1, px);
    int malos = 0, donde = 0, sale = 0;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            const uint8_t *q = px + ((size_t)y * n + x) * 4;
            const int a = llega(&c, x * m / n, y * m / n), e = a ? 148 : 128;
            if (a < 0 || (abs(q[0] - e) <= 1 && abs(q[1] - e) <= 1 && abs(q[2] - e) <= 1)) continue;
            /* al reducir, los del borde llevan de los dos */
            if (n < c.lado && (y * m % n < 2 * m || n - y * m % n < 2 * m || x * m % n < 2 * m) && q[0] >= 127 && q[0] <= 149) continue;
            if (!malos++) { donde = y * n + x; sale = q[0]; }
        }
    COMPROBAR(malos == 0, "%s: %d píxeles mal; el primero, (%d, %d), sale a %d", nombre, malos, donde % n, donde / n, sale);
    for (int h = 2; h <= 8; h *= 2) {
        bp_doc *e = pdf_abrir(&p);
        dibujar(e, 0, n, n, h, otra);
        COMPROBAR(memcmp(px, otra, (size_t)n * n * 4) == 0, "%s: con %d hilos sale otra cosa que con uno", nombre, h);
        bp_close(e);
    }
    comprobar_ventanas(d, 0, n, n / 4);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static const struct { const char *nombre, *b; size_t n; } fin[] = {
        {"con EOI", "\xff\xd9", 2}, {"sin nada", "", 0}, {"con un 0xff", "\xff", 1}, {"con FFF3", "\xff\xf3", 2}, {"con FF01", "\xff\x01", 2},
        {"con FFC8", "\xff\xc8\x00", 3}, {"con otro SOS cortado", "\xff\xda\x00", 3}, {"con un DHT cortado", "\xff\xc4\x00\x20\x00", 5}};
    char nombre[160];
    for (int comps = 1; comps <= 3; comps += 2)
        for (int pro = 0; pro < 2; pro++)
            for (int rei = 0; rei < 2; rei++)
                for (size_t f = 0; f < sizeof(fin) / sizeof(fin[0]); f++) {
                    static const int trae[4] = {64, 40, 37, 1};
                    for (int t = 0; t < 4; t++) {
                        snprintf(nombre, sizeof(nombre), "%d componentes, %s, %s, %d bloques, %s", comps, pro ? "progresivo" : "de base",
                                 rei ? "reinicios" : "sin reinicios", trae[t], fin[f].nombre);
                        caso(nombre, (caso_jpeg){LADO, comps, pro, rei, trae[t], -1, fin[f].b, fin[f].n});
                    }
                    snprintf(nombre, sizeof(nombre), "%d componentes, %s, %s, código imposible en la fila 3, %s", comps, pro ? "progresivo" : "de base",
                             rei ? "reinicios" : "sin reinicios", fin[f].nombre);
                    if (rei) caso(nombre, (caso_jpeg){LADO, comps, pro, rei, 64, 3, fin[f].b, fin[f].n});
                }
    const int todos = (GRANDE / 8) * (GRANDE / 8);
    for (int rei = 0; rei < 2; rei++) {
        caso("grande, entero, con FFF3", (caso_jpeg){GRANDE, 3, false, rei, todos, -1, "\xff\xf3", 2});
        caso("grande, cortado", (caso_jpeg){GRANDE, 3, false, rei, todos / 2, -1, "", 0});
    }
    free(sal.b);
    return resultado("jpeg_danado");
}
