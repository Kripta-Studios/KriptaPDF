/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del lector del árbol de páginas (Kripta Studios; ISO 32000-1, 7.7.3 y 7.5.7). Incluye bp_pdf.c.
 *  1. slice_maybe_page_ex, que salta de 16 en 16 y de 8 en 8 bytes, dice lo mismo que mirando byte a byte.
 *  2. En un árbol encadenado (cada /Pages, con unas hojas y el siguiente /Pages) guardado en object streams con los números
 *     de objeto barajados, el índice tiene las páginas en su orden y los /MediaBox y /Rotate donde tocan, con 1, 2 y 5
 *     hilos, y también si algún /Count miente y hay que recorrerlo en profundidad.
 * Sale con 0 si todo va bien. */
#include "documento/bp_pdf.c"

#include "prueba.h"

enum { NODOS = 900, POR_FLUJO = 100, PRIMERO = 40, MAXPAG = NODOS * 3 + 3 };
static const char fichero[] = "kripta_encadenadas.pdf";
static uint32_t semilla = 2463534242u;

static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return (semilla >> 8) % n;
}

static int de_uno_en_uno(const uint8_t *p, size_t n) {
    if (n < 5) return 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '#') return 2;
        if (i < 3 || i + 1 >= n || memcmp(p + i - 3, "/Page", 5) != 0) continue;
        if (i + 2 == n || (k_pdf_cls[p[i + 2]] & BP_CC_SEP)) return is_confirmed_flat_page(p, p + i) ? 1 : 2;
        if (p[i + 2] == 's' && (i + 3 == n || (k_pdf_cls[p[i + 3]] & BP_CC_SEP))) return 2;
    }
    return 0;
}

static void probar_busqueda(void) {
    static const char *const trozos[] = {"/Page", "/Pages", "/Type/Page", "<</Type /Page ", "<< /Type /Pages>>", "g", "ggg", "#",
                                         "/Pag", "age ", "/PageLabel", "0 R ", "xxxxxxxxxxxxxxxxx", " ", "]", ">>", "ABCDEFGHI"};
    enum { CUANTOS = sizeof(trozos) / sizeof(*trozos) };
    int vistos[3] = {0, 0, 0};
    for (int k = 0; k < 200000; k++) {
        char b[256];
        size_t n = 0;
        for (int i = (int)azar(9); i >= 0; i--) {
            const char *t = trozos[azar(CUANTOS)];
            if (*t == '#' && azar(6)) continue;
            memcpy(b + n, t, strlen(t));
            n += strlen(t);
        }
        if (n && !azar(3)) n -= azar((uint32_t)(n < 6 ? n : 6));
        uint8_t *justo = (uint8_t *)malloc(n ? n : 1); /* sin un byte de más: leer fuera lo ve ASan */
        if (!justo) return;
        memcpy(justo, b, n);
        const int da = slice_maybe_page_ex(justo, n), es = de_uno_en_uno(justo, n);
        COMPROBAR(da == es, "«%.*s»: %d y no %d", (int)n, b, da, es);
        vistos[es]++;
        free(justo);
        if (fallos > 5) return;
    }
    COMPROBAR(vistos[0] && vistos[1] && vistos[2], "casos sin probar: %d %d %d", vistos[0], vistos[1], vistos[2]);
}

typedef struct arbol {
    int n, hoja[MAXPAG], ancho[MAXPAG], giro[MAXPAG];
} arbol;

static void entrada(texto *x, int tipo, size_t donde, int cual) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8),
                          (uint8_t)donde, (uint8_t)(cual >> 8), (uint8_t)cual};
    anadir(x, e, sizeof(e));
}

/* mentira: qué nodo da un /Count que no es, o -1. En *a, las páginas en su orden, con lo que heredan. */
static pdf encadenado(int mentira, arbol *a) {
    static int hojas[NODOS], num[NODOS * 4];
    static char obj[NODOS * 4][160];
    int total = 0, objetos = 0;
    for (int i = 0; i < NODOS; i++) total += hojas[i] = 1 + (int)(azar(4) == 0) * (1 + (int)azar(2));
    objetos = NODOS + total;
    const int flujos = (objetos + POR_FLUJO - 1) / POR_FLUJO, xref = 2 + flujos, tamano = PRIMERO + 1000 + objetos;
    for (int i = 0; i < objetos; i++) num[i] = PRIMERO + 1000 + i;
    for (int i = objetos - 1; i > 0; i--) { const int j = (int)azar((uint32_t)i + 1), t = num[i]; num[i] = num[j]; num[j] = t; }
    /* num[i]: el nodo i; num[NODOS + k]: la hoja k */
    int k = 0, ancho = 100, giro = 0;
    a->n = total;
    for (int i = 0; i < NODOS; i++) {
        texto t = {0};
        const int quedan = total - k;
        poner(&t, "<</Type/Pages/Count %d/Kids[", i == mentira ? (quedan > 5 ? quedan - 3 : quedan + 3) : quedan);
        for (int h = 0; h < hojas[i]; h++) poner(&t, "%d 0 R ", num[NODOS + k + h]);
        if (i + 1 < NODOS) poner(&t, "%d 0 R", num[i + 1]);
        poner(&t, "]");
        if (i == 0 || azar(60) == 0) poner(&t, "/MediaBox[0 0 %d 50]", ancho = 60 + (int)azar(400));
        if (azar(70) == 0) poner(&t, "/Rotate %d", giro = 90 * (int)azar(4));
        poner(&t, ">>");
        snprintf(obj[i], sizeof(obj[i]), "%.*s", (int)t.n, t.b);
        free(t.b);
        for (int h = 0; h < hojas[i]; h++, k++) {
            snprintf(obj[NODOS + k], sizeof(obj[0]), azar(2) ? "<</Type/Page/Parent %d 0 R>>" : "<< /Parent %d 0 R /Type /Page >>", num[i]);
            a->hoja[k] = num[NODOS + k];
            a->ancho[k] = ancho;
            a->giro[k] = giro;
        }
    }
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages %d 0 R >>", num[0]);
    static size_t donde[NODOS * 4];
    static int orden[NODOS * 4];
    for (int i = 0; i < objetos; i++) orden[i] = i;
    for (int i = objetos - 1; i > 0; i--) { const int j = (int)azar((uint32_t)i + 1), t = orden[i]; orden[i] = orden[j]; orden[j] = t; }
    for (int f = 0; f < flujos; f++) {
        const int i0 = f * POR_FLUJO, i1 = i0 + POR_FLUJO < objetos ? i0 + POR_FLUJO : objetos;
        texto c = {0}, d = {0};
        for (int i = i0; i < i1; i++) {
            poner(&c, "%d %zu ", num[orden[i]], d.n);
            poner(&d, "%s ", obj[orden[i]]);
            donde[num[orden[i]] - PRIMERO - 1000] = ((size_t)(2 + f) << 16) | (size_t)(i - i0);
        }
        const size_t cabecera = c.n;
        anadir(&c, d.b, d.n);
        pdf_flujo(&p, c.b, c.n, "/Type /ObjStm /N %d /First %zu", i1 - i0, cabecera);
        free(c.b);
        free(d.b);
    }
    texto x = {0};
    const size_t aqui = p.t.n;
    for (int i = 0; i < tamano; i++) {
        if (i >= 1 && i < xref) entrada(&x, 1, p.pos[i - 1], 0);
        else if (i == xref) entrada(&x, 1, aqui, 0);
        else if (i >= PRIMERO + 1000) entrada(&x, 2, donde[i - PRIMERO - 1000] >> 16, (int)(donde[i - PRIMERO - 1000] & 0xFFFF));
        else entrada(&x, 0, 0, 0);
    }
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R", tamano);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", aqui);
    free(x.b);
    return p;
}

static int que_vale(const int *paginas, int n, int pag) {
    int k = -1;
    while (k + 1 < n && paginas[k + 1] <= pag) k++;
    return k;
}

static void probar_arbol(int mentira) {
    static arbol a;
    pdf p = encadenado(mentira, &a);
    FILE *f = fopen(fichero, "wb");
    COMPROBAR(f && fwrite(p.t.b, 1, p.t.n, f) == p.t.n, "no se puede escribir %s", fichero);
    if (f) fclose(f);
    char err[256] = "";
    bp_doc *d = bp_open_file(fichero, err, sizeof(err));
    COMPROBAR(d, "bp_open_file: %s", err);
    static const int hilos[] = {1, 2, 5};
    for (int h = 0; d && h < 3; h++) {
        bp_indice_liberar(&d->tree_idx);
        memset(&d->tree_idx, 0, sizeof(d->tree_idx));
        d->num_threads = hilos[h];
        COMPROBAR(bp_build_page_tree_index(d), "%d hilos: sin índice", hilos[h]);
        const bp_page_tree_index *t = &d->tree_idx;
        COMPROBAR(t->count == a.n, "%d hilos: %d páginas y no %d", hilos[h], t->count, a.n);
        for (int i = 0; i < a.n && i < t->count && fallos < 6; i++) {
            const int m = que_vale(t->mb_pages, t->mb_count, i), r = que_vale(t->rot_pages, t->rot_count, i);
            COMPROBAR(t->page_objs[i] == a.hoja[i], "%d hilos, página %d: objeto %d y no %d", hilos[h], i, t->page_objs[i], a.hoja[i]);
            COMPROBAR(m >= 0 && t->mb_rects[m][2] == a.ancho[i], "%d hilos, página %d: otro /MediaBox", hilos[h], i);
            COMPROBAR((r < 0 ? 0 : t->rot_vals[r]) == a.giro[i], "%d hilos, página %d: otro /Rotate", hilos[h], i);
        }
    }
    if (d) bp_close(d);
    remove(fichero);
    pdf_liberar(&p);
}

int main(void) {
    probar_busqueda();
    for (int k = 0; k < 4 && !fallos; k++) {
        probar_arbol(-1);
        probar_arbol((int)azar(NODOS));
    }
    return resultado("paginas_encadenadas");
}
