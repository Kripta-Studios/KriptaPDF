/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página con miles de anotaciones (Kripta Studios; ISO 32000-1, 12.5.2: /Annots no tiene tope). Se dibujan también las
 * que van detrás de miles que no se ven, en su orden, y las que llevan un /ExtGState suyo no lo confunden con uno de la
 * página que se llame igual. Cada página, contra la misma sin las que no se ven o con el dibujo en el contenido. Con 1 y con
 * 8 hilos. Sale con 0 si va bien. */
#include "prueba.h"

enum { ENLACE = 3, FORMA, ROJO, AZUL, VELO, CONTENIDO, PRIMERA, LADO = 100 };

static void repetir(texto *t, int obj, int n) {
    for (int i = 0; i < n; i++) poner(t, "%d 0 R ", obj);
}

int main(void) {
    static const struct {
        const char *nombre;
        int a[4][2], b[4][2]; /* {objeto, veces} */
        bool con_estado;      /* la página a trae un /ExtGState que se llama como los que ponemos */
    } casos[] = {
        {"un sello tras 4.999 enlaces", {{ENLACE, 4999}, {ROJO, 1}}, {{ROJO, 1}}, false},
        {"uno tras 40.000", {{ENLACE, 40000}, {ROJO, 1}}, {{ROJO, 1}}, false},
        {"el último, encima de 6.000", {{ROJO, 6000}, {AZUL, 1}}, {{ROJO, 1}, {AZUL, 1}}, false},
        {"velos, con los estados de la página", {{ROJO, 1}, {VELO, 40}}, {{ROJO, 1}, {VELO, 40}}, true},
        {"pocos velos, con los estados de la página", {{ROJO, 1}, {VELO, 3}}, {{ROJO, 1}, {VELO, 3}}, true},
    };
    enum { N = sizeof(casos) / sizeof(casos[0]) };
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * N; i++) poner(&hijas, " %d 0 R", PRIMERA + i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] >>", 2 * N, hijas.b);
    free(hijas.b);
    pdf_objeto(&o, "<< /Type /Annot /Subtype /Link /Border [0 0 0] /Rect [1 1 2 2] >>");
    pdf_flujo(&o, "0 0 10 10 re f", 14, "/Type /XObject /Subtype /Form /BBox [0 0 10 10]");
    pdf_objeto(&o, "<< /Type /Annot /Subtype /Stamp /F 4 /Rect [10 10 60 60] /AP << /N 4 0 R >> >>");
    pdf_objeto(&o, "<< /Type /Annot /Subtype /Square /F 4 /Rect [30 30 90 90] /C [0 0 1] /IC [0 0 1] >>");
    pdf_objeto(&o, "<< /Type /Annot /Subtype /Square /F 4 /Rect [5 40 95 70] /C [0 .6 0] /IC [0 .6 0] /CA 0.03 >>");
    pdf_contenido(&o, "1 .9 .5 rg 0 0 100 100 re f");
    for (int i = 0; i < 2 * N; i++) {
        texto lista = {0};
        for (int k = 0; k < 4; k++) {
            const int *par = i & 1 ? casos[i / 2].b[k] : casos[i / 2].a[k];
            repetir(&lista, par[0], par[1]);
        }
        const bool estado = casos[i / 2].con_estado && !(i & 1);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R /Resources << %s >> /Annots [%s] >>", CONTENIDO,
                   estado ? "/ExtGState << /KA0 << /ca 1 /CA 1 >> /KA7 << /ca 1 /CA 1 >> /Z << /ca 0 >> >>" : "", lista.b);
        free(lista.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], c[LADO * LADO * 4], nada[LADO * LADO * 4];
    for (int i = 0; i < N; i++) {
        dibujar(d, 2 * i, LADO, LADO, 1, a);
        dibujar(d, 2 * i, LADO, LADO, 8, c);
        dibujar(d, 2 * i + 1, LADO, LADO, 1, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%s: no sale lo mismo", casos[i].nombre);
        COMPROBAR(memcmp(a, c, sizeof(a)) == 0, "%s: distinta con 1 y con 8 hilos", casos[i].nombre);
        for (size_t k = 0; k < sizeof(nada); k += 4) memcpy(nada + k, a, 4); /* el papel, que se ve en la esquina */
        COMPROBAR(memcmp(a, nada, sizeof(a)) != 0, "%s: no se ve ninguna", casos[i].nombre);
    }
    bp_close(d);
    pdf_liberar(&o);
    printf("anotaciones_muchas: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
