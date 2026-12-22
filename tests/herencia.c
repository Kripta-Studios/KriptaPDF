/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de /CropBox heredado (Kripta Studios; ISO 32000-1, tabla 30 y 7.7.3.4): una página sin él toma el de su
 * antepasado más cercano que lo tenga. Cada árbol se escribe dos veces, con las cajas en los nodos /Pages y con la que
 * corresponde en cada página, y las dos se dibujan igual: plano, y tan hondo que se resuelve con el índice del árbol, con
 * los nodos sueltos y dentro de un flujo de objetos. Sale con 0 si todo va bien. */
#include "pares.h"

enum { NIVELES = 40, PAGINAS = NIVELES + 1, LADO = 100, NOBJ = 4 + 2 * PAGINAS };

/* Caja que hereda la página i: el nodo del nivel n lleva la suya si n es 2 o 30; en el nivel 7 la página trae otra. */
static int caja(int i) { return i == 7 ? 3 : i >= 30 ? 2 : i >= 2 ? 1 : 0; }
static const char *const cajas[] = {"", "/CropBox [20 20 80 80]", "/CropBox [0 40 60 100]", "/CropBox [50 0 100 50]"};

/* Objetos: 1 catálogo, 2 contenido, y por nivel n el nodo 3+2n (página n, y el nodo siguiente) y la página 4+2n. Con
 * `antes`, el nodo siguiente va delante de la página: al volver de un subárbol deja de valer su caja. */
static pares_buf arbol(int niveles, bool heredado, bool antes, bool flujo) {
    pares_buf o = {0}, s = {0}, ind = {0};
    size_t off[NOBJ + 2] = {0};
    pares_poner(&o, "%%PDF-1.7\n");
    off[2] = o.n;
    pares_flujo(&o, 2, "", "1 0 0 rg 0 0 45 45 re f 0 0 1 rg 45 45 30 30 re f 0 .5 0 rg 10 70 30 20 re f 0 g 60 5 30 20 re f");
    int n = 0;
    for (int k = 0; k <= 2 * niveles; k++) {
        const int num = k ? 2 + k : 1, v = (k - 1) / 2;
        const size_t ini = s.n;
        if (!flujo && k) off[num] = o.n;
        if (k == 0) {
            off[1] = o.n;
            pares_poner(&o, "1 0 obj\n<< /Type /Catalog /Pages 3 0 R >>\nendobj\n");
            continue;
        }
        pares_buf *d = flujo ? &s : &o;
        if (!flujo) pares_poner(d, "%d 0 obj\n", num);
        if (k & 1) {
            const bool ultimo = v == niveles - 1;
            pares_poner(d, "<< /Type /Pages /Count %d ", niveles - v);
            if (v) pares_poner(d, "/Parent %d 0 R ", 1 + 2 * v);
            else pares_poner(d, "/MediaBox [0 0 100 100] ");
            if (ultimo) pares_poner(d, "/Kids [%d 0 R] ", num + 1);
            else pares_poner(d, "/Kids [%d 0 R %d 0 R] ", num + (antes ? 2 : 1), num + (antes ? 1 : 2));
            pares_poner(d, "%s >>\n", heredado && (v == 2 || v == 30) ? cajas[v == 2 ? 1 : 2] : "");
        } else {
            pares_poner(d, "<< /Type /Page /Parent %d 0 R /Contents 2 0 R %s >>\n", num - 1,
                        cajas[heredado && caja(v) != 3 ? 0 : caja(v)]);
        }
        if (!flujo) pares_poner(d, "endobj\n");
        else pares_poner(&ind, "%d %zu ", num, ini);
        n++;
    }
    const int os = 3 + 2 * niveles, total = flujo ? os + 2 : os;
    if (flujo) {
        off[os] = o.n;
        pares_poner(&o, "%d 0 obj\n<< /Type /ObjStm /N %d /First %zu /Length %zu >>\nstream\n%s%s\nendstream\nendobj\n", os, n,
                    ind.n, ind.n + s.n, ind.b, s.b);
    }
    const size_t xref = o.n;
    if (flujo) {
        off[os + 1] = xref;
        pares_poner(&o, "%d 0 obj\n<< /Type /XRef /Size %d /W [1 4 2] /Root 1 0 R /Filter /ASCIIHexDecode /Length %d >>\nstream\n",
                    os + 1, total, 14 * total + 1);
        for (int i = 0; i < total; i++) {
            if (i >= 3 && i < os) pares_poner(&o, "02%08X%04X", (unsigned)os, (unsigned)(i - 3));
            else pares_poner(&o, "%02X%08X%04X", i ? 1u : 0u, (unsigned)off[i], 0u);
        }
        pares_poner(&o, ">\nendstream\nendobj\n");
    } else {
        pares_poner(&o, "xref\n0 %d\n0000000000 65535 f \n", total);
        for (int i = 1; i < total; i++) pares_poner(&o, "%010zu 00000 n \n", off[i]);
        pares_poner(&o, "trailer\n<< /Size %d /Root 1 0 R >>\n", total);
    }
    pares_poner(&o, "startxref\n%zu\n%%%%EOF\n", xref);
    free(s.b);
    free(ind.b);
    return o;
}

int main(void) {
    static uint8_t im[2][LADO * LADO * 4];
    int fallos = 0;
    for (int caso = 0; caso < 8; caso++) {
        const int niveles = caso & 4 ? NIVELES : 4;
        bp_doc *d[2];
        pares_buf pdf[2];
        for (int k = 0; k < 2; k++) {
            char err[256] = "";
            pdf[k] = arbol(niveles, k != 0, (caso & 1) != 0, (caso & 2) != 0);
            d[k] = bp_open_memory((const uint8_t *)pdf[k].b, pdf[k].n, err, sizeof(err));
            if (!d[k] || bp_page_count(d[k]) != niveles) {
                fprintf(stderr, "FALLO: caso %d: no se abre: %s\n", caso, err);
                return 1;
            }
        }
        int cajas_vistas = 0;
        uint8_t antes_im[LADO * LADO * 4] = {0};
        for (int p = 0; p < niveles; p++) {
            for (int k = 0; k < 2; k++) {
                bp_render_opts op;
                memset(&op, 0, sizeof(op));
                op.num_threads = 1;
                if (bp_render_page(d[k], p, LADO, LADO, &op, im[k]) != 0) fallos++;
            }
            if (memcmp(im[0], im[1], sizeof(im[0])) != 0) {
                fprintf(stderr, "FALLO: caso %d, página %d: la caja heredada no es la misma\n", caso, p + 1);
                fallos++;
            }
            cajas_vistas += memcmp(im[0], antes_im, sizeof(antes_im)) != 0;
            memcpy(antes_im, im[0], sizeof(antes_im));
        }
        if (cajas_vistas < (niveles == 4 ? 2 : 5)) {
            fprintf(stderr, "FALLO: caso %d: solo %d cambios de caja\n", caso, cajas_vistas);
            fallos++;
        }
        for (int k = 0; k < 2; k++) {
            bp_close(d[k]);
            free(pdf[k].b);
        }
    }
    printf("herencia: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
