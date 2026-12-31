/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página con miles de anotaciones (Kripta Studios; ISO 32000-1, 12.5.2: /Annots no tiene tope). Se dibujan también las
 * que van detrás de miles que no se ven, en su orden, y las que llevan un /ExtGState suyo no lo confunden con uno de la
 * página que se llame igual. Cada página, contra la misma sin las que no se ven o con el dibujo en el contenido. Y un enlace con
 * apariencia se dibuja se escriba como se escriba su /AP. Con 1 y con 8 hilos. Sale con 0 si va bien. */
#include "prueba.h"

/* Enlaces con apariencia, y el último, sin ella: lo que hay en su cadena no lo es. */
static const char *const raros[] = {
    "/Subtype /Link /AP << /N 4 0 R >>",
    "/AP<</N 4 0 R>>/Subtype/Link",
    "/Subtype /Link /A#50 << /N 4 0 R >>",
    "/Subtype /Li#6ek /AP << /N 4 0 R >>",
    "/Subtype /Link /A << /S /URI /URI (a\\)b>>endobj) >> /AP << /N 4 0 R >>",
    "/Subtype /Link /Contents (a(b)c) /NM <2f4150> /AP << /N 4 0 R >>",
    "/Subtype /Link % >> endobj\n /AP << /N 4 0 R >>",
    "/A << /Subtype /Link >> /Subtype /Stamp /AP << /N 4 0 R >>",
    "/Subtype /Link /Contents (/AP << /N 4 0 R >>)",
};
enum { RAROS = sizeof(raros) / sizeof(raros[0]) };
enum { ENLACE = 3, FORMA, ROJO, AZUL, VELO, CONTENIDO, RARO, PRIMERA = RARO + RAROS, LADO = 100 };

static void repetir(texto *t, int obj, int n) {
    for (int i = 0; i < n; i++) poner(t, "%d 0 R ", obj);
}

static void entrada(texto *x, int tipo, size_t donde, int cual) {
    const uint8_t e[6] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, (uint8_t)cual};
    anadir(x, e, sizeof(e));
}

/* Los raros, dentro de un object stream: cada uno en su página, tras un enlace normal que está con ellos. Y dos páginas más, con el sello y sin
 * nada. Son la hoja 5 + k, y los enlaces, los objetos ENLACES + i. */
static void en_object_stream(void) {
    enum { ENLACES = 100, SIN = RAROS, SELLO, HOJAS };
    pdf o = {0};
    texto cab = {0}, t = {0}, x = {0};
    pdf_arbol(&o, HOJAS, 5, 1);
    pdf_objeto(&o, "<< /Type /Annot /Subtype /Stamp /F 4 /Rect [10 10 60 60] /AP << /N 4 0 R >> >>");
    pdf_flujo(&o, "0 0 10 10 re f", 14, "/Type /XObject /Subtype /Form /BBox [0 0 10 10]");
    for (int k = 0; k < HOJAS; k++)
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Annots [%d 0 R %d 0 R] >>", (int)ENLACES,
                   k == SELLO ? 3 : k == SIN ? ENLACES : ENLACES + 1 + k);
    for (int i = 0; i <= RAROS; i++) {
        poner(&cab, "%d %zu ", ENLACES + i, t.n);
        poner(&t, "<< /Type /Annot /F 4 /Rect [10 10 60 60] %s >> ", i ? raros[i - 1] : "/Subtype /Link");
    }
    const size_t cabecera = cab.n;
    anadir(&cab, t.b, t.n);
    pdf_flujo(&o, cab.b, cab.n, "/Type /ObjStm /N %d /First %zu", RAROS + 1, cabecera);
    const size_t xref = o.t.n;
    const int flujo = o.n;
    for (int i = 0; i <= ENLACES + RAROS; i++) {
        if (i >= 1 && i <= flujo) entrada(&x, 1, o.pos[i - 1], 0);
        else if (i == flujo + 1) entrada(&x, 1, xref, 0);
        else if (i >= ENLACES) entrada(&x, 2, (size_t)flujo, i - ENLACES);
        else entrada(&x, 0, 0, 0);
    }
    pdf_flujo(&o, x.b, x.n, "/Type /XRef /Size %d /W [1 4 1] /Root 1 0 R", ENLACES + RAROS + 1);
    poner(&o.t, "startxref\n%zu\n%%%%EOF\n", xref);
    static uint8_t a[LADO * LADO * 4], sello[LADO * LADO * 4], sin[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&o);
    dibujar(d, SELLO, LADO, LADO, 1, sello);
    dibujar(d, SIN, LADO, LADO, 1, sin);
    COMPROBAR(memcmp(sello, sin, sizeof(sin)) != 0, "object stream: no se ve el sello");
    for (int k = 0; k < RAROS; k++) {
        dibujar(d, k, LADO, LADO, 1, a);
        COMPROBAR(memcmp(a, k == RAROS - 1 ? sin : sello, sizeof(a)) == 0, "en un object stream, %s: no sale lo mismo", raros[k]);
    }
    bp_close(d);
    pdf_liberar(&o);
    free(cab.b);
    free(t.b);
    free(x.b);
}

int main(void) {
    en_object_stream();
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
#define RARO_COMO_SELLO(i) {raros[i], {{RARO + (i), 1}}, {{ROJO, 1}}, false}
        RARO_COMO_SELLO(0), RARO_COMO_SELLO(1), RARO_COMO_SELLO(2), RARO_COMO_SELLO(3),
        RARO_COMO_SELLO(4), RARO_COMO_SELLO(5), RARO_COMO_SELLO(6), RARO_COMO_SELLO(7),
        {raros[8], {{RARO + 8, 1}, {AZUL, 1}}, {{AZUL, 1}}, false},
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
    for (int i = 0; i < RAROS; i++) pdf_objeto(&o, "<< /Type /Annot /F 4 /Rect [10 10 60 60] %s >>", raros[i]);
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
