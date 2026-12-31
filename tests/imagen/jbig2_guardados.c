/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los /JBIG2Globals guardados por documento (Kripta Studios; bp_jbig2): cada página de un documento que ya ha dibujado otras
 * tiene que salir, byte a byte, como desde un documento recién abierto, que no tiene nada guardado. Páginas con unos globales,
 * con otros, con los dos, con unos rotos, sin ninguno, con muchas imágenes que citan los mismos, con diccionarios grandes y
 * con la cuenta de la página agotada antes de llegar a ellos; en cualquier orden, con 1, 2, 4 y 8 hilos, por ventanas y con
 * varios hilos del programa dibujando a la vez el mismo documento. Sale con 0 si todo va bien. */
#include "prueba.h"
#include <pthread.h>
#include "jbig2_segmentos.h"

enum { LADO = 64, PX = LADO * LADO * 4 };

#define UNA(im) "q 40 0 0 32 0 0 cm /" im " Do Q "
#define OTRA(im) "q 20 0 0 16 40 40 cm /" im " Do Q "
#define GRANDE(im) "q 64 0 0 64 0 0 cm /" im " Do Q "
#define DIEZ(im) OTRA(im) UNA(im) OTRA(im) UNA(im) OTRA(im) UNA(im) OTRA(im) UNA(im) OTRA(im) UNA(im)
#define AGOTAR UNA("Agota") UNA("Agota") UNA("Agota") UNA("Agota")
static const struct {
    const char *nombre, *contenido;
} paginas[] = {
    {"unos globales", UNA("A")},
    {"otros globales", UNA("B")},
    {"los dos", UNA("A") OTRA("B")},
    {"globales rotos", UNA("C")},
    {"sin globales", UNA("D")},
    {"diccionarios grandes", GRANDE("G")},
    {"muchas imágenes con los mismos", DIEZ("A") DIEZ("A") DIEZ("A") OTRA("B")},
    {"otros diccionarios grandes", GRANDE("H") UNA("A")},
    {"la cuenta agotada antes", AGOTAR AGOTAR AGOTAR UNA("A") OTRA("B") GRANDE("G")},
    {"y otra vez los primeros", OTRA("A") UNA("B")},
};
enum { N = sizeof(paginas) / sizeof(paginas[0]), PAGINA = 4, FLUJOS = PAGINA + 2 * N, AGOTADA = 8 };
/* Los flujos, en el orden en que se escriben. */
enum { G_UNOS = FLUJOS, G_OTROS, G_ROTOS, G_GRANDES, G_GRANDES2, IM_A, IM_B, IM_C, IM_D, IM_G, IM_H, IM_AGOTA };

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    texto t = {0};
    uint8_t g[128], otros[128], b[256];
    const size_t ng = de_hex(hex_globales, g, sizeof(g)), nb = de_hex(hex_local, b, sizeof(b));
    memcpy(otros, g, ng);
    for (size_t i = 30; i < ng; i++) otros[i] = (uint8_t)(otros[i] * 7u + 13u); /* los mismos segmentos con otros símbolos */

    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    for (int i = 0; i < N; i++) poner(&t, "%d 0 R ", PAGINA + 2 * i);
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s] /MediaBox [0 0 %d %d] /Resources 3 0 R >>", N, t.b, LADO, LADO);
    pdf_objeto(&p, "<< /XObject << /A %d 0 R /B %d 0 R /C %d 0 R /D %d 0 R /G %d 0 R /H %d 0 R /Agota %d 0 R >> >>", IM_A, IM_B, IM_C,
               IM_D, IM_G, IM_H, IM_AGOTA);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", PAGINA + 2 * i + 1);
        pdf_contenido(&p, paginas[i].contenido);
    }
    /* Los globales: los del dibujo, otros, unos cortados, y dos con diccionarios grandes (uno exporta los de otro). */
    pdf_flujo(&p, g, ng, "%s", "");
    pdf_flujo(&p, otros, ng, "%s", "");
    pdf_flujo(&p, g, ng - 9, "%s", "");
    texto gr = {0}, gr2 = {0};
    diccionario(&gr, 2, 0, 65808);
    diccionario(&gr, 3, 2, 65808);
    pdf_flujo(&p, gr.b, gr.n, "%s", "");
    diccionario(&gr2, 2, 0, 70000);
    pdf_flujo(&p, gr2.b, gr2.n, "%s", "");

#define IMAGEN "/Type /XObject /Subtype /Image /Width 40 /Height 32 /ColorSpace /DeviceGray /BitsPerComponent 1 /Filter /JBIG2Decode "
#define CON "/DecodeParms << /JBIG2Globals %d 0 R >> "
    pdf_flujo(&p, b, nb, IMAGEN CON, G_UNOS);
    pdf_flujo(&p, b, nb, IMAGEN CON, G_OTROS);
    pdf_flujo(&p, b, nb, IMAGEN CON, G_ROTOS);
    const size_t nd = de_hex(hex_entera, b, sizeof(b));
    pdf_flujo(&p, b, nd, IMAGEN "%s", "");
    /* Una imagen de 64 x 64 que cita los diccionarios grandes: otro que exporta los suyos, texto sin instancias y una genérica. */
    texto im = {0};
    pagina(&im, LADO, LADO);
    diccionario(&im, 4, 3, 65808);
    texto_vacio(&im, 5, 4, LADO, LADO);
    generica(&im, 6, LADO, LADO);
    pdf_flujo(&p, im.b, im.n, "/Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceGray /BitsPerComponent 1 "
                              "/Filter /JBIG2Decode " CON, G_GRANDES);
    im.n = 0;
    pagina(&im, LADO, LADO);
    texto_vacio(&im, 5, 2, LADO, LADO);
    generica(&im, 6, LADO, LADO / 2);
    pdf_flujo(&p, im.b, im.n, "/Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceGray /BitsPerComponent 1 "
                              "/Filter /JBIG2Decode " CON, G_GRANDES2);
    /* Una región que dice medir 64 x 16777215: se lleva todo el trabajo que le toca a su imagen. Doce dejan la página sin él. */
    static const uint8_t medidas[8] = {0, 0, 0, 64, 0, 0xFF, 0xFF, 0xFF};
    memcpy(b + 41, medidas, sizeof(medidas));
    pdf_flujo(&p, b, nd, IMAGEN "%s", "");
    pdf_acabar(&p);
    free(t.b);
    free(gr.b);
    free(gr2.b);
    free(im.b);
    return p;
}

/* Todas las páginas, cada hilo empezando por una distinta, con un hilo del motor. */
typedef struct a_la_vez {
    bp_doc *d;
    int desde;
    uint8_t (*px)[PX];
} a_la_vez;

static void *dibujar_todas(void *arg) {
    const a_la_vez *v = (const a_la_vez *)arg;
    for (int k = 0; k < N; k++) {
        const int p = (v->desde * 3 + k) % N;
        dibujar(v->d, p, LADO, LADO, 1, v->px[p]);
    }
    return NULL;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    /* Cada página, desde un documento recién abierto. */
    static uint8_t nueva[N][PX], otra[PX];
    for (int p = 0; p < N; p++) {
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, p, LADO, LADO, 1, nueva[p]);
        bp_close(d);
    }
    COMPROBAR(memcmp(nueva[0], nueva[1], PX) != 0, "los dos globales dan la misma imagen: la prueba no distingue cuál se usa");
    COMPROBAR(memcmp(nueva[0], nueva[4], PX) != 0 || memcmp(nueva[0], nueva[3], PX) != 0, "todas las páginas salen iguales");
    COMPROBAR(strstr(paginas[AGOTADA].contenido, "Agota") != NULL, "la página de la cuenta agotada no es la %d", AGOTADA + 1);
    COMPROBAR(memcmp(nueva[AGOTADA], nueva[2], PX) != 0, "la cuenta no se agota: detrás de las doce imágenes se sigue dibujando");

    /* Las mismas, seguidas en un solo documento: hacia delante, hacia atrás y salteadas, con 1, 2, 4 y 8 hilos. */
    bp_doc *d = pdf_abrir(&doc);
    for (int vuelta = 0; vuelta < 4; vuelta++)
        for (int k = 0; k < N; k++) {
            const int p = vuelta == 0 ? k : vuelta == 1 ? N - 1 - k : (k * 3 + vuelta) % N;
            dibujar(d, p, LADO, LADO, 1 << vuelta, otra);
            COMPROBAR(memcmp(otra, nueva[p], PX) == 0, "%s (página %d), vuelta %d con %d hilos: no sale como recién abierto", paginas[p].nombre,
                      p + 1, vuelta + 1, 1 << vuelta);
        }
    /* Por ventanas. La de la cuenta agotada no: una ventana no descodifica las imágenes que le quedan fuera, y no la agota. */
    for (int p = 0; p < N; p++)
        if (p != AGOTADA) comprobar_ventanas(d, p, LADO, 16);
    /* Varios hilos del programa a la vez: unos guardan globales mientras otros los usan o los cambian. */
    enum { A_LA_VEZ = 4 };
    static uint8_t suyas[A_LA_VEZ][N][PX];
    a_la_vez v[A_LA_VEZ];
    pthread_t hilo[A_LA_VEZ];
    bool lanzado[A_LA_VEZ] = {false};
    for (int i = 0; i < A_LA_VEZ; i++) {
        v[i] = (a_la_vez){d, i, suyas[i]};
        lanzado[i] = pthread_create(&hilo[i], NULL, dibujar_todas, &v[i]) == 0;
        if (!lanzado[i]) dibujar_todas(&v[i]);
    }
    for (int i = 0; i < A_LA_VEZ; i++)
        if (lanzado[i]) pthread_join(hilo[i], NULL);
    for (int i = 0; i < A_LA_VEZ; i++)
        for (int p = 0; p < N; p++)
            COMPROBAR(memcmp(suyas[i][p], nueva[p], PX) == 0, "%s (página %d), con %d dibujando a la vez: no sale igual", paginas[p].nombre,
                      p + 1, A_LA_VEZ);
    /* Al soltar lo guardado se vuelve a hacer, y sale lo mismo. */
    bp_trim_caches(d);
    for (int p = N - 1; p >= 0; p--) {
        dibujar(d, p, LADO, LADO, 8, otra);
        COMPROBAR(memcmp(otra, nueva[p], PX) == 0, "%s (página %d), tras soltar lo guardado: no sale igual", paginas[p].nombre, p + 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("jbig2_guardados");
}
