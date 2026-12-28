/* SPDX-License-Identifier: AGPL-3.0-only */
/* Memoria de una página que repite miles de veces la referencia a una lista larga (Kripta Studios). Lo que se lee se queda en la arena
 * de la página: la lista tiene que estar ahí una vez, no una por anotación, por Do o por gs. Y el árbol de un mosaico se suelta al
 * acabar cada relleno. Con una copia por uso, cada página de éstas pide cientos de MB. */
#include <sys/resource.h>

#include "bp_internal.h"
#include "prueba.h"

#define VECES 4000
#define LARGA 2000 /* 4 KB: por debajo de lo que guarda la caché del documento */
#define TOPE_MB 60

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

#if defined(__SANITIZE_ADDRESS__)
#define CON_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CON_ASAN 1
#endif
#endif
#ifndef CON_ASAN
#define CON_ASAN 0 /* con ASan, lo liberado se queda en cuarentena y el pico no dice nada */
#endif

typedef struct caso {
    const char *nombre;
    const char *uso;      /* se repite en el contenido */
    const char *anotacion; /* o en /Annots */
    const char *recursos;
    const char *lista;    /* el objeto 5: %s, los números */
    const char *dic, *datos; /* el objeto 6 */
} caso;

#define FORMULARIO "/Type /XObject /Subtype /Form "
#define ROJO "1 0 0 rg 0 0 50 50 re f"
#define DO "/F Do\n", NULL, "/XObject << /F 6 0 R >>"
#define IMAGEN "/Type /XObject /Subtype /Image /Width 8 /Height 1 /ColorSpace /DeviceGray "
#define PONER "q 50 0 0 50 0 0 cm /F Do Q\n", NULL, "/XObject << /F 6 0 R >>"

static void ver(const caso *c, const char *numeros) {
    pdf p = {0};
    texto con = {0}, an = {0}, lista = {0};
    for (int i = 0; i < VECES; i++) {
        if (c->uso) poner(&con, "%s", c->uso);
        if (c->anotacion) poner(&an, "<< /Type /Annot /Rect [0 0 50 50] %s >> ", c->anotacion);
    }
    poner(&con, "1 0 0 rg 50 50 50 50 re f ");
    const char *corte = strstr(c->lista, "@");
    poner(&lista, "%.*s%s%s", (int)(corte - c->lista), c->lista, numeros, corte + 1);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << %s >> /Annots [%s] >>",
               c->recursos ? c->recursos : "", an.b ? an.b : "");
    pdf_contenido(&p, con.b);
    pdf_objeto(&p, "%s", lista.b);
    if (c->dic) pdf_flujo(&p, c->datos, strlen(c->datos), "%s", c->dic);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *px = (uint8_t *)calloc(100u * 100u, 4u);
    if (!px) exit(2);
    const size_t antes = pico_mb();
    dibujar(d, 0, 100, 100, 4, px);
    const size_t mas = pico_mb() - antes;
    COMPROBAR(CON_ASAN || mas <= TOPE_MB, "%s: el pico de memoria crece %zu MB (tope %d)", c->nombre, mas, TOPE_MB);
    static const uint8_t rojo[3] = {255, 0, 0};
    comprobar_punto(px, 100, 0, 75, 75, rojo, 0);
    free(px);
    bp_close(d);
    pdf_liberar(&p);
    free(con.b);
    free(an.b);
    free(lista.b);
}

enum { LADO = 700 };

static void abrir_y_dibujar(pdf *p, uint8_t *px) {
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, LADO, LADO, 4, px);
    bp_close(d);
    pdf_liberar(p);
}

/* Dos lecturas del mismo diccionario son dos valores y un contenido; las de una lista, ni eso. */
static void dos_lecturas(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] >>");
    pdf_objeto(&p, "[1 2 3]");
    pdf_objeto(&p, "<< /A 1 >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    bp_arena a;
    bp_arena_init(&a, 4096);
    const bp_val *u = bp_load_obj(d, &a, 5), *v = bp_load_obj(d, &a, 5), *lista = bp_load_obj(d, &a, 4);
    COMPROBAR(u && v && lista && u->type == BP_VAL_DICT && v->type == BP_VAL_DICT, "no se leen los objetos");
    if (u && v && lista) {
        COMPROBAR(u != v, "dos lecturas con la misma dirección");
        COMPROBAR(u->u.dict.kvs == v->u.dict.kvs, "el diccionario se analiza dos veces");
        COMPROBAR(lista == bp_load_obj(d, &a, 4), "la lista se copia en cada lectura");
    }
    bp_arena_free(&a);
    bp_close(d);
    pdf_liberar(&p);
}

/* Dos gs que citan la misma máscara, o el mismo ExtGState con ella dentro, se ven igual que si citan dos iguales. */
static void mascara_compartida(bool dentro) {
#define SOMBRA "/Resources << /Shading << /S << /ShadingType 3 /Coords [50 50 5 50 60 40] /ColorSpace /DeviceRGB /Extend [true false] " \
    "/Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [1 1 1] /N 1 >> >> >> "
    static uint8_t px[2][LADO * LADO * 4];
    for (int copia = 0; copia < 2; copia++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                       SOMBRA "/ExtGState << %s %d 0 R %s >> >> >>",
                   dentro ? "/A 6 0 R /B" : "/A << /SMask 6 0 R >> /B << /SMask", copia ? 7 : 6, dentro ? "" : ">>");
        pdf_contenido(&p, "q /A gs /S sh Q q /B gs 0 0 1 rg 0 0 100 100 re f Q");
        static const char forma[] = "/S sh";
        pdf_flujo(&p, forma, sizeof(forma) - 1,
                  "/Type /XObject /Subtype /Form /BBox [18.07 19.09 54.23 96.54] /Matrix [.63 0 0 1 0 0] " SOMBRA ">>");
        for (int i = 0; i < 2; i++) pdf_objeto(&p, dentro ? "<< /SMask << /S /Luminosity /G 5 0 R >> >>" : "<< /S /Luminosity /G 5 0 R >>");
        abrir_y_dibujar(&p, px[copia]);
    }
    int distintos = 0;
    for (int i = 0; i < LADO * LADO; i++) distintos += memcmp(px[0] + 4 * i, px[1] + 4 * i, 4) != 0;
    COMPROBAR(!distintos, "/SMask%s: %d píxeles cambian al citar dos veces el mismo", dentro ? " dentro" : "", distintos);
}

/* Un formulario que se dibuja a sí mismo y, con Multiply, otro: el /Resources, que va dentro, es cada vez el mismo. */
static void en_circulo(void) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /H 5 0 R >> >> >>");
    pdf_contenido(&p, "/H Do");
    static const char h[] = "/H Do /S Do", s[] = "/M gs .7 .2 .5 rg 0 0 100 100 re f";
    pdf_flujo(&p, h, sizeof(h) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /H 5 0 R /S 6 0 R >> >>");
    pdf_flujo(&p, s, sizeof(s) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ExtGState << /M << /BM /Multiply >> >> >>");
    abrir_y_dibujar(&p, px);
    static const uint8_t color[3] = {179, 51, 128};
    comprobar_punto(px, LADO, 0, LADO / 2, LADO / 2, color, 1);
}

/* Una página que solo pone un formulario dos veces, y encima un sello. Las anotaciones se miran cuando ya se sabe que el contenido es corto: con uno
 * corto y con uno largo, el sello sale con cualquier número de hilos. */
static void sello_encima(bool largo) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> "
                   "/Annots [<< /Type /Annot /Subtype /Stamp /Rect [50 50 90 90] /AP << /N 6 0 R >> >>] >>");
    texto t = {0};
    poner(&t, "q .5 0 0 .5 0 0 cm /F Do Q q .5 0 0 .5 50 50 cm /F Do Q");
    for (int i = 0; largo && i < 5000; i++) poner(&t, " ");
    pdf_contenido(&p, t.b);
    free(t.b);
    static const char gris[] = ".5 g 0 0 100 100 re f";
    pdf_flujo(&p, gris, sizeof(gris) - 1, FORMULARIO "/BBox [0 0 100 100]");
    pdf_flujo(&p, ROJO, sizeof(ROJO) - 1, FORMULARIO "/BBox [0 0 50 50]");
    pdf_acabar(&p);
    static const uint8_t rojo[3] = {255, 0, 0}, medio[3] = {128, 128, 128};
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        uint8_t *const sale = hilos == 1 ? una : otra;
        dibujar(d, 0, LADO, LADO, hilos, sale);
        bp_close(d);
        comprobar_punto(sale, LADO, 0, LADO * 7 / 10, LADO * 7 / 10, rojo, 0);
        comprobar_punto(sale, LADO, 0, LADO / 5, LADO / 5, medio, 1);
        COMPROBAR(memcmp(una, sale, sizeof(una)) == 0, "sello sobre un contenido %s: distinto con %d hilos", largo ? "largo" : "corto", hilos);
    }
    pdf_liberar(&p);
}

int main(void) {
    static const caso casos[] = {
        {"/BBox de un formulario", DO, "[0 0 50 50 @]", FORMULARIO "/BBox 5 0 R", ROJO},
        {"/Matrix de un formulario", DO, "[1 0 0 1 0 0 @]", FORMULARIO "/BBox [0 0 50 50] /Matrix 5 0 R", ROJO},
        {"/Matrix que no se deja leer", DO, "[1 0 0 1 0 0 @ >>", FORMULARIO "/BBox [0 0 50 50] /Matrix 5 0 R", ROJO},
        {"/BBox de una apariencia", NULL, "/Subtype /Stamp /AP << /N 6 0 R >>", NULL, "[0 0 50 50 @]", FORMULARIO "/BBox 5 0 R", ROJO},
        {"/Rect de una anotación", NULL, "/Subtype /Square /C [1 0 0] /Border 5 0 R", NULL, "[0 0 2 [3 2] @]", NULL, NULL},
        {"/QuadPoints de un subrayado", NULL, "/Subtype /Highlight /C [1 0 0] /QuadPoints 5 0 R", NULL, "[0 9 9 9 0 0 9 0 @]", NULL, NULL},
        {"/D de un ExtGState", "/G gs 0 0 m 9 9 l S\n", NULL, "/ExtGState << /G << /D [5 0 R 0] >> >>", "[1 1 @]", NULL, NULL},
        {"/Decode de una imagen", PONER, "[0 1 @]", IMAGEN "/BitsPerComponent 8 /Decode 5 0 R", "abcdefgh"},
        {"/DecodeParms de un fax", PONER, "<< /K 0 /Columns 8 /X [@] >>", IMAGEN "/BitsPerComponent 1 /Filter /CCITTFaxDecode /DecodeParms 5 0 R", "5555"},
        {"/Domain de una función", "/C cs .5 sc 0 0 9 9 re f\n", NULL, "/ColorSpace << /C [/Separation /X /DeviceGray 6 0 R] >>", "[0 1 @]",
         "/FunctionType 4 /Range [0 1] /Domain 5 0 R", "{ 1 exch sub }"},
        {"/Coords de un sombreado", "/S sh\n", NULL, "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceGray /Coords 5 0 R /Function << /FunctionType 2 /Domain [0 1] /N 1 >> >> >>",
         "[0 0 100 100 @]", NULL, NULL},
        {"/BBox de un mosaico", "/Pattern cs /P scn 0 0 9 9 re f\n", NULL, "/Pattern << /P 6 0 R >>", "[0 0 50 50 @]",
         "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /XStep 50 /YStep 50 /BBox 5 0 R /Resources << >>", ROJO},
    };
    texto ceros = {0};
    for (int i = 0; i < LARGA; i++) poner(&ceros, "0 ");
    static const caso nada = {"nada", "/G gs\n", NULL, "/ExtGState << /G 5 0 R >>", "<< /ca 1 /X [@] >>", NULL, NULL};
    ver(&nada, ceros.b); /* lo que ocupa el motor en marcha */
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) ver(&casos[i], ceros.b);
    /* Una celda con mucho dibujo: la lista son sus rectángulos. */
    texto celda = {0};
    for (int i = 0; i < 2000; i++) poner(&celda, "%d %d m %d %d l %d %d l f ", i % 50, i / 50, i % 50 + 1, i / 50, i % 50, i / 50 + 1);
    const caso mosaico = {"celda de un mosaico", "/Pattern cs /P scn 0 0 9 9 re f\n", NULL, "/Pattern << /P 6 0 R >>", "[@]",
                          "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /XStep 50 /YStep 50 /BBox [0 0 50 50] /Resources << >>", celda.b};
    ver(&mosaico, "0");
    free(celda.b);
    free(ceros.b);
    dos_lecturas();
    mascara_compartida(false);
    mascara_compartida(true);
    en_circulo();
    sello_encima(false);
    sello_encima(true);
    return resultado("lecturas_repetidas");
}
