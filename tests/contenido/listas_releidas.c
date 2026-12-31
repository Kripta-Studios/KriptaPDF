/* SPDX-License-Identifier: AGPL-3.0-only */
/* Memoria de una página que repite miles de veces la referencia a una lista larga de números (Kripta Studios): la primera lectura
 * se queda en la arena de la página, y las demás no pueden dejar otra copia cada una. Con ellas, cada página de éstas pide cientos
 * de MB. */
#include <sys/resource.h>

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

#define OCHO "5 0 R 5 0 R 5 0 R 5 0 R 5 0 R 5 0 R 5 0 R 5 0 R"

int main(void) {
    static const caso casos[] = {
        {"/BBox de un formulario", DO, "[0 0 50 50 @]", FORMULARIO "/BBox 5 0 R", ROJO},
        {"/Matrix de un formulario", DO, "[1 0 0 1 0 0 @]", FORMULARIO "/BBox [0 0 50 50] /Matrix 5 0 R", ROJO},
        {"/BBox de una apariencia", NULL, "/Subtype /Stamp /AP << /N 6 0 R >>", NULL, "[0 0 50 50 @]", FORMULARIO "/BBox 5 0 R", ROJO},
        {"/Rect de una anotación", NULL, "/Subtype /Square /C [1 0 0] /Border 5 0 R", NULL, "[0 0 2 @]", NULL, NULL},
        {"/QuadPoints de un subrayado", NULL, "/Subtype /Highlight /C [1 0 0] /QuadPoints 5 0 R", NULL, "[0 9 9 9 0 0 9 0 @]", NULL, NULL},
        {"esquinas que son listas", NULL, "/Subtype /Highlight /C [1 0 0] /QuadPoints [" OCHO "]", NULL, "[@]", NULL, NULL},
        {"puntos que son listas", NULL, "/Subtype /Ink /C [1 0 0] /InkList [[" OCHO "]]", NULL, "[@]", NULL, NULL},
        {"/D de un ExtGState", "/G gs 0 0 m 9 9 l S\n", NULL, "/ExtGState << /G << /D [5 0 R 0] >> >>", "[1 1 @]", NULL, NULL},
        {"/Decode de una imagen", PONER, "[0 1 @]", IMAGEN "/BitsPerComponent 8 /Decode 5 0 R", "abcdefgh"},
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
    free(ceros.b);
    return resultado("listas_releidas");
}
