/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las texturas de los formularios que se guardan de una página a otra (Kripta Studios; kripta_formulario_memo.inc): reutilizarlas
 * da el mismo dibujo que volver a hacerlas, y ahorra el trabajo.
 *  - un membrete heredado de /Pages, con otro formulario grande dentro, no se dibuja otra vez en cada página;
 *  - con formularios anidados en copias movidas y giradas, el trabajo no se multiplica en cada nivel;
 *  - con más y con menos copias recortadas dentro de una textura que BP_FORM_REPETICIONES, y justo esas, el dibujo no depende de los
 *    hilos ni de lo dibujado antes.
 *  - un formulario que ya ha salido dentro de otro, y luego suelto, usa siempre la misma textura.
 *  - con más texturas de las que caben en la caché, o vaciándola mientras se dibuja, sale lo mismo;
 *  - una copia movida y otra en su sitio, con imágenes giradas y recortes oblicuos dentro o fuera, no se confunden, ni las de una ventana
 *    con las de la página.
 *  - la copia en su sitio de un formulario con recortes oblicuos sale igual si antes ha salido otra movida;
 *  - con más de BP_FORM_DIRECTOS formularios, y más texturas de las que caben mientras la lista de dibujo las tiene, igual con cualquier
 *    número de hilos.
 *  - la textura de un formulario dibujada dentro de un grupo knockout, donde las imágenes giradas y las juntas van de otra forma, no sirve
 *    fuera de él, ni al revés.
 * Los tiempos son de CPU y se comparan entre sí. Sale con 0 si todo va bien. */
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#include "prueba.h"

enum { W = 408, H = 576, BYTES = W * H * 4 };
static uint8_t una[BYTES], otra[BYTES];

static double segundos(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    const clock_t t = clock();
    dibujar(d, pagina, W, H, hilos, px);
    return (double)(clock() - t) / CLOCKS_PER_SEC;
}

static void iguales(const char *que, int hilos, const char *cuando) {
    int n = 0, peor = 0;
    for (int i = 0; i < BYTES; i++) {
        const int e = abs((int)una[i] - (int)otra[i]);
        n += e > 0;
        if (e > peor) peor = e;
    }
    COMPROBAR(n == 0, "%s, con %d hilos, %s: %d bytes distintos, el peor por %d", que, hilos, cuando, n, peor);
}

/* Páginas con los recursos de /Pages: 3, 4... son las páginas, con el contenido que va detrás de todas; los formularios, desde 40. */
enum { PAGINAS = 12, FORMAS = 3 + 2 * PAGINAS };
static void empezar(pdf *p, const char *recursos, const char *const contenido[PAGINAS]) {
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    texto hijos = {0};
    for (int i = 0; i < PAGINAS; i++) poner(&hijos, "%d 0 R ", 3 + i);
    pdf_objeto(p, "<< /Type /Pages /Count %d /Kids [%s] /MediaBox [0 0 408 576] /Resources << /XObject << %s >> >> >>", PAGINAS, hijos.b, recursos);
    free(hijos.b);
    for (int i = 0; i < PAGINAS; i++) pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 3 + PAGINAS + i);
    for (int i = 0; i < PAGINAS; i++) pdf_contenido(p, contenido[i]);
}

/* Todas las páginas de p, seguidas en un documento y con varios hilos, como cada una sola. */
static void todas(const char *que, pdf *p) {
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *seguido = pdf_abrir(p);
        for (int i = 0; i < 2 * PAGINAS; i++) {
            const int pagina = i < PAGINAS ? i : 2 * PAGINAS - 1 - i; /* de ida y de vuelta */
            if (pagina >= 4) continue; /* las demás son iguales */
            bp_doc *d = pdf_abrir(p);
            dibujar(d, pagina, W, H, 1, una);
            bp_close(d);
            dibujar(seguido, pagina, W, H, hilos, otra);
            char cuando[48];
            snprintf(cuando, sizeof(cuando), "página %d, dibujo %d", pagina + 1, i + 1);
            iguales(que, hilos, cuando);
        }
        bp_close(seguido);
    }
}

/* Con n formularios grandes distintos dentro, además de G. */
static void membrete(int n) {
    static const char *const contenido[PAGINAS] = {"/F Do", "/G Do /F Do", "/F Do q 1 0 0 1 3 2 cm /G Do Q", "/F Do /G Do",
                                                    "/F Do", "/F Do", "/F Do", "/F Do", "/F Do", "/F Do", "/F Do", "/F Do"};
    pdf p = {0};
    char recursos[64];
    snprintf(recursos, sizeof(recursos), "/F %d 0 R /G %d 0 R", FORMAS, FORMAS + 1);
    empezar(&p, recursos, contenido);
    texto f = {0}, dentro = {0};
    poner(&f, "%s", ".9 .95 1 rg 0 0 408 576 re f q .98 0 0 .98 3 4 cm /G Do Q");
    for (int i = 0; i < n; i++) poner(&f, " q .97 0 0 .97 %d %d cm /P%d Do Q", i % 7, i % 5, i);
    for (int i = 0; i < n; i++) poner(&dentro, "/P%d %d 0 R ", i, FORMAS + 2 + i);
    pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /G %d 0 R %s >> >>", FORMAS + 1, n ? dentro.b : "");
    free(f.b);
    free(dentro.b);
    texto g = {0};
    poner(&g, "%s", ".2 .3 .7 rg ");
    for (int i = 0; i < 6000; i++) {
        const int x = i * 7 % 400, y = i * 13 % 570;
        poner(&g, "%d.3 %d.7 m %d %d %d %d %d %d c f ", x, y, x + 9, y + 2, x + 3, y + 11, x - 4, y + 6);
    }
    pdf_flujo(&p, g.b, g.n, "/Type /XObject /Subtype /Form /BBox [0 0 408 576]%s", "");
    free(g.b);
    for (int i = 0; i < n; i++) {
        char raya[64];
        snprintf(raya, sizeof(raya), "0 .4 .%d RG .7 w 20 %d.3 m 380 %d.7 l S", i % 10, 20 + 7 * i, 25 + 8 * i);
        pdf_flujo(&p, raya, strlen(raya), "/Type /XObject /Subtype /Form /BBox [0 0 1400 1500]%s", "");
    }
    pdf_acabar(&p);
    todas("membrete heredado", &p);
    bp_doc *d = pdf_abrir(&p);
    const double primera = segundos(d, 4, 1, una);
    double demas = 0.0;
    for (int i = 5; i < PAGINAS; i++) demas += segundos(d, i, 1, otra);
    bp_close(d);
    COMPROBAR(demas < 3.0 * primera, "membrete heredado con %d más dentro: la primera página, %.4f s; las %d siguientes, %.4f", n, primera, PAGINAS - 5, demas);
    pdf_liberar(&p);
}

/* Cada formulario lleva cuatro copias del anterior: en su sitio, movida, girada y más pequeña. */
static double anidados(int niveles) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 204 288] /Contents 4 0 R /Resources << /XObject << /X %d 0 R >> >> >>", 5 + niveles);
    pdf_contenido(&p, "/X Do q 1 0 0 1 1 1 cm /X Do Q");
    static const char hoja[] = "1 0 0 rg 20 20 m 180 60 l 160 250 l h f";
    static const char copias[] = "/X Do q 1 0 0 1 1 1 cm /X Do Q q .8 .2 -.2 .8 30 5 cm /X Do Q q .7 0 0 .7 9 9 cm /X Do Q";
    pdf_flujo(&p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox [0 0 204 288]%s", "");
    for (int i = 0; i < niveles; i++) {
        pdf_flujo(&p, copias, strlen(copias), "/Type /XObject /Subtype /Form /BBox [0 0 204 288] /Resources << /XObject << /X %d 0 R >> >>", 5 + i);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const double t = segundos(d, 0, 1, una);
    dibujar(d, 0, W, H, 4, otra);
    iguales("formularios anidados", 4, "otra vez");
    bp_close(d);
    pdf_liberar(&p);
    return t;
}

/* n copias de H, con un recorte oblicuo, dentro de T; y T de varios tamaños, dos veces en la misma página y en otro orden en otras. */
static void copias(int n) {
    static const char *const contenido[PAGINAS] = {"q .2 0 0 .2 9 9 cm /T Do Q q .15 .05 -.05 .15 90 40 cm /T Do Q q 1 0 0 1 7 5 cm /H Do Q",
                                                    "q .15 .05 -.05 .15 90 40 cm /T Do Q /H Do q .2 0 0 .2 9 9 cm /T Do Q",
                                                    "q .22 0 0 .22 9 9 cm /U Do Q q .2 0 0 .2 9 9 cm /T Do Q q .17 0 0 .17 9 9 cm /U Do Q",
                                                    "q .2 0 0 .2 9 9 cm /T Do Q q .2 0 0 .2 9 9 cm /T Do Q",
                                                    "", "", "", "", "", "", "", ""};
    pdf p = {0};
    char recursos[96], que[64];
    snprintf(recursos, sizeof(recursos), "/T %d 0 R /H %d 0 R /U %d 0 R", FORMAS, FORMAS + 1, FORMAS + 2);
    empezar(&p, recursos, contenido);
    texto t = {0};
    for (int i = 0; i < n; i++) poner(&t, "%s", "/H Do ");
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /H %d 0 R >> >>", FORMAS + 1);
    free(t.b);
    static const char h[] = "97.8 396.5 m 327.5 374 l 80.8 86.9 l W n .8 .1 .5 rg .6 g 0 0 408 576 re f";
    pdf_flujo(&p, h, strlen(h), "/Type /XObject /Subtype /Form /BBox [0 0 408 576]%s", "");
    static const char u[] = "/T Do q 1 0 0 1 4 3 cm /T Do Q /H Do /T Do";
    pdf_flujo(&p, u, strlen(u), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /H %d 0 R /T %d 0 R >> >>", FORMAS + 1, FORMAS);
    pdf_acabar(&p);
    snprintf(que, sizeof(que), "%d copias recortadas dentro de una textura", n);
    todas(que, &p);
    pdf_liberar(&p);
}

/* U lleva G, demasiado grande para una textura, y va dentro de T y suelto, del mismo tamaño. */
static void dentro_y_suelto(void) {
    static const char *const contenido[PAGINAS] = {"q .5 0 0 .5 3 5 cm /T Do Q q .5 0 0 .5 190 250 cm /U Do Q",
                                                    "q .5 0 0 .5 190 250 cm /U Do Q q .5 0 0 .5 3 5 cm /T Do Q",
                                                    "q .5 0 0 .5 3 5 cm /T Do Q /G Do q .5 0 0 .5 190 250 cm /U Do Q",
                                                    "/G Do q .5 0 0 .5 190 250 cm /U Do Q q .5 0 0 .5 3 5 cm /T Do Q",
                                                    "", "", "", "", "", "", "", ""};
    static const char t[] = "q 1 0 0 1 3 2 cm /U Do Q 0 .6 .2 RG 2 w 5 5 m 390 520 l S", u[] = "q 1 0 0 1 1.3 .7 cm /G Do Q",
                      g[] = "0 0 .6 rg 20.3 30.7 90.4 13.3 re f .8 .3 .1 rg 40.2 400.6 m 377.1 77.7 l 97.7 251.2 l f 0 G .3 w 10 10 m 370 490 l S";
    pdf p = {0};
    char recursos[96];
    snprintf(recursos, sizeof(recursos), "/T %d 0 R /U %d 0 R /G %d 0 R", FORMAS, FORMAS + 1, FORMAS + 2);
    empezar(&p, recursos, contenido);
    pdf_flujo(&p, t, strlen(t), "/Type /XObject /Subtype /Form /BBox [0 0 500 724] /Resources << /XObject << /U %d 0 R >> >>", FORMAS + 1);
    pdf_flujo(&p, u, strlen(u), "/Type /XObject /Subtype /Form /BBox [0 0 380 500] /Resources << /XObject << /G %d 0 R >> >>", FORMAS + 2);
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 1400 1500]%s", "");
    pdf_acabar(&p);
    todas("dentro de otro y suelto", &p);
    pdf_liberar(&p);
}

/* Vacía las cachés mientras otro hilo dibuja, con una pausa entre una vez y la siguiente y hasta un número de veces: sin ellas, cada
 * textura se tira nada más hacerla y un solo dibujo tarda minutos. */
static atomic_bool parar;
static void *vaciar(void *d) {
    const struct timespec pausa = {0, 1000000};
    for (int i = 0; i < 1000 && !atomic_load(&parar); i++) {
        bp_trim_caches((bp_doc *)d);
        nanosleep(&pausa, NULL);
    }
    return NULL;
}

/* Cada nivel lleva n copias del anterior con un recorte oblicuo: las texturas no caben en la caché, y se pasa de BP_FORM_REPETICIONES. */
static void recortados(int n, int niveles) {
    static const char *const copia[] = {"/X Do ", "q 1 0 0 1 1 1 cm /X Do Q ", "q .8 .2 -.2 .8 30 5 cm /X Do Q ", "q .7 0 0 .7 9 9 cm /X Do Q "};
    static const char recorte[] = "20 20 m 180 60 l 160 250 l 40 230 l h W n ";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 204 288] /Contents 4 0 R /Resources << /XObject << /X %d 0 R >> >> >>", 4 + niveles);
    pdf_contenido(&p, "/X Do q 1 0 0 1 1 1 cm /X Do Q");
    for (int k = 0; k < niveles; k++) {
        texto t = {0};
        poner(&t, "%s", recorte);
        if (k == 0) poner(&t, "%s", "1 0 0 rg 0 0 204 288 re f");
        for (int i = 0; k > 0 && i < n; i++) poner(&t, "%s", copia[i % 4]);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 204 288] /Resources << /XObject << /X %d 0 R >> >>", 4 + k);
        free(t.b);
    }
    pdf_acabar(&p);
    char que[64];
    snprintf(que, sizeof(que), "%d copias recortadas en cada nivel", n);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, W, H, 1, una);
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        dibujar(d, 0, W, H, hilos, otra);
        iguales(que, hilos, "otra vez");
    }
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        pthread_t h;
        atomic_store(&parar, false);
        const bool va = pthread_create(&h, NULL, vaciar, d) == 0;
        dibujar(d, 0, W, H, hilos, otra);
        atomic_store(&parar, true);
        if (va) pthread_join(h, NULL);
        iguales(que, hilos, "vaciando las cachés");
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* F lleva K, y K lleva L, con una imagen girada: movidos, en su sitio y dentro de un recorte oblicuo, en distinto orden en cada página. */
static void con_imagen(const char *f, const char *k, const char *l) {
    static const char *const contenido[PAGINAS] = {"q 1 0 0 1 283.6 24.1 cm /F Do Q /F Do", "/F Do /F Do", "/F Do q 1 0 0 1 .4 0 cm /F Do Q",
                                                    "q 1 0 0 1 300 0 cm /K Do Q q 1 0 0 1 .4 0 cm /F Do Q /K Do /F Do",
                                                    "", "", "", "", "", "", "", ""};
    pdf p = {0};
    char recursos[96];
    snprintf(recursos, sizeof(recursos), "/F %d 0 R /K %d 0 R /L %d 0 R /I %d 0 R", FORMAS, FORMAS + 1, FORMAS + 2, FORMAS + 3);
    empezar(&p, recursos, contenido);
    const char *const que[] = {f, k, l};
    for (int i = 0; i < 3; i++) {
        pdf_flujo(&p, que[i], strlen(que[i]), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /K %d 0 R /L %d 0 R /I %d 0 R >> >>",
                  FORMAS + 1, FORMAS + 2, FORMAS + 3);
    }
    char px[12 * 12];
    for (int i = 0; i < 12 * 12; i++) px[i] = (char)(i * 37 + i / 12 * 5);
    pdf_flujo(&p, px, sizeof(px), "/Type /XObject /Subtype /Image /Width 12 /Height 12 /ColorSpace /DeviceGray /BitsPerComponent %d", 8);
    pdf_acabar(&p);
    todas("una imagen girada dentro de formularios", &p);
    pdf_liberar(&p);
}

/* La página después de una ventana de ella: los de dentro, del tamaño de la página, en su sitio y un poco movidos. */
static void tras_ventana(void) {
    enum { NIVELES = 8 };
    static const char copias[] = "0 0 .6 rg 65 30.7 90.4 13.3 re f q /T gs /X Do Q q /T gs 1 0 0 1 1 0 cm /X Do Q q /T gs 1 0 0 1 2 0 cm /X Do Q";
    static const char hoja[] = "0 0 .6 rg 83 30.7 90.4 13.3 re f 0 .5 0 rg 300 300 m 340.5 310 l 310 350 l h f";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 700 800] /Contents 4 0 R /Resources << /XObject << /X %d 0 R >> >> >>", 4 + NIVELES);
    pdf_contenido(&p, "/X Do q 1 0 0 1 3 3 cm /X Do Q");
    for (int i = 0; i < NIVELES; i++) {
        pdf_flujo(&p, i ? copias : hoja, strlen(i ? copias : hoja),
                  "/Type /XObject /Subtype /Form /BBox [0 0 700 800] /Resources << /ExtGState << /T << /ca .9 >> >> /XObject << /X %d 0 R >> >>", 4 + i);
    }
    pdf_acabar(&p);
    enum { w = 300, h = 240 };
    memset(una, 0, sizeof(una));
    memset(otra, 0, sizeof(otra));
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, w, h, 1, una);
    bp_close(d);
    d = pdf_abrir(&p);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    o.use_viewport = 1;
    o.vx1 = o.vy1 = 1.0 / 3.0;
    COMPROBAR(bp_render_page(d, 0, w / 3, h / 3, &o, otra) == 0, "%s", "la ventana no se dibuja");
    dibujar(d, 0, w, h, 1, otra);
    bp_close(d);
    iguales("formularios anidados", 1, "tras una ventana");
    pdf_liberar(&p);
}

/* F, con un recorte oblicuo y otro formulario grande dentro: en su sitio, sola o después de otra copia que apenas se ve. */
static void movida_antes(void) {
    static const char *const contenido[PAGINAS] = {"/F Do", "q 1 0 0 1 407 0 cm /F Do Q 1 g 400 0 8 576 re f /F Do", "", "", "", "", "", "", "", "", "", ""};
    static const char f[] = "30 40 m 370 60 l 350 520 l 50 500 l h W n .8 .3 .1 rg 0 0 408 576 re f /G Do";
    pdf p = {0};
    char recursos[64];
    snprintf(recursos, sizeof(recursos), "/F %d 0 R /G %d 0 R", FORMAS, FORMAS + 1);
    empezar(&p, recursos, contenido);
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /G %d 0 R >> >>", FORMAS + 1);
    texto g = {0};
    poner(&g, "%s", "0 0 .6 rg ");
    for (int i = 0; i < 28; i++) poner(&g, "%d.31 %d.7 90.4 13.3 re f ", 20 + 7 * i, 30 + 19 * i);
    pdf_flujo(&p, g.b, g.n, "/Type /XObject /Subtype /Form /BBox [0 0 1400 1500] /Matrix [1 0 0 1 11.37 12.61]%s", "");
    free(g.b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, 1, una);
        bp_close(d);
        d = pdf_abrir(&p);
        dibujar(d, 1, W, H, hilos, otra);
        bp_close(d);
        iguales("un formulario en su sitio", hilos, "tras otra copia movida");
    }
    for (int k = 0; k < 8; k++) { /* y por ventanas, con 1 y con 4 hilos: la copia movida no se ve en casi ninguna */
        if (k % 4 == 0) memset(otra, 0, sizeof(otra));
        static uint8_t trozo[BYTES];
        const int w = W / 2, h = H / 2;
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = k < 4 ? 1 : 4;
        o.use_viewport = 1;
        o.vx0 = k % 2 * 0.5;
        o.vy0 = k / 2 % 2 * 0.5;
        o.vx1 = o.vx0 + 0.5;
        o.vy1 = o.vy0 + 0.5;
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(bp_render_page(d, 1, w, h, &o, trozo) == 0, "la ventana %d no se dibuja", k);
        bp_close(d);
        for (int y = 0; y < h; y++) memcpy(otra + 4 * ((size_t)(y + k / 2 % 2 * h) * W + (size_t)(k % 2 * w)), trozo + 4 * (size_t)y * (size_t)w, 4 * (size_t)w);
        if (k % 4 == 3) iguales("un formulario en su sitio", o.num_threads, "por ventanas");
    }
    pdf_liberar(&p);
}

/* Lo mismo, donde el formulario no cabe en una textura y el de dentro sí: la copia movida va directa, y la que está en su sitio se dibuja con
 * lo que ha salido hasta ella. La página al doble, y sus cuatro cuartos. */
static void movida_directa(void) {
    static const char *const contenido[PAGINAS] = {"q 1 0 0 1 390 0 cm /F Do Q /F Do", "", "", "", "", "", "", "", "", "", "", ""};
    static const char f[] = "30 40 m 370 60 l 350 520 l 50 500 l h W n .8 .3 .1 rg 0 0 408 576 re f /G Do";
    enum { DW = 2 * W, DH = 2 * H };
    pdf p = {0};
    char recursos[64];
    snprintf(recursos, sizeof(recursos), "/F %d 0 R /G %d 0 R", FORMAS, FORMAS + 1);
    empezar(&p, recursos, contenido);
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /G %d 0 R >> >>", FORMAS + 1);
    texto g = {0};
    poner(&g, "%s", "0 0 .6 rg ");
    for (int i = 0; i < 24; i++) poner(&g, "%d.31 %d.7 90.4 13.3 re f ", 20 + 7 * i, 30 + 19 * i);
    pdf_flujo(&p, g.b, g.n, "/Type /XObject /Subtype /Form /BBox [0 0 410.3 501.7] /Matrix [1 0 0 1 11.37 12.61]%s", "");
    free(g.b);
    pdf_acabar(&p);
    uint8_t *const entera = (uint8_t *)malloc((size_t)DW * DH * 4u);
    COMPROBAR(entera != NULL, "sin memoria");
    bp_doc *d = pdf_abrir(&p);
    if (entera) dibujar(d, 0, DW, DH, 1, entera);
    bp_close(d);
    for (int k = 0; entera && k < 8; k++) {
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = k < 4 ? 1 : 4;
        o.use_viewport = 1;
        o.vx0 = k % 2 * 0.5;
        o.vy0 = k / 2 % 2 * 0.5;
        o.vx1 = o.vx0 + 0.5;
        o.vy1 = o.vy0 + 0.5;
        d = pdf_abrir(&p);
        COMPROBAR(bp_render_page(d, 0, W, H, &o, otra) == 0, "la ventana %d no se dibuja", k);
        bp_close(d);
        int peor = 0;
        for (int y = 0; y < H; y++) {
            const uint8_t *fila = entera + 4 * ((size_t)(y + k / 2 % 2 * H) * DW + (size_t)(k % 2 * W));
            for (int x = 0; x < 4 * W; x++) {
                const int e = abs((int)fila[x] - (int)otra[(size_t)y * W * 4u + (size_t)x]);
                if (e > peor) peor = e;
            }
        }
        COMPROBAR(peor <= 1, "un formulario que no cabe en una textura, tras otra copia: la ventana %d no es la de la página, por %d", k, peor);
    }
    free(entera);
    pdf_liberar(&p);
}

/* Muchos formularios, cada uno con otro grande dentro, y todos dos veces. */
static void muchos(int n) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto xo = {0}, c = {0};
    for (int i = 0; i < 2 * n; i++) poner(&xo, "/F%d %d 0 R ", i, 5 + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    for (int i = 0; i < 2 * n; i++) poner(&c, "q .6 0 0 .6 11 13 cm /F%d Do Q ", i % n);
    pdf_contenido(&p, c.b);
    free(xo.b);
    free(c.b);
    for (int i = 0; i < n; i++) pdf_flujo(&p, "/G Do", 5, "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /G %d 0 R >> >>", 5 + n + i);
    for (int i = 0; i < n; i++) {
        char g[128];
        snprintf(g, sizeof(g), ".%d .2 .6 rg %d.3 %d 30.4 13.3 re f 0 G .4 w %d 100 m 390 390 l S", i % 10, i % 12 * 31, 20 + i / 12 * 27, i * 2);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 1400 1500]%s", "");
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, W, H, 1, una);
    bp_close(d);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        d = pdf_abrir(&p);
        for (int i = 0; i < 2; i++) {
            dibujar(d, 0, W, H, hilos, otra);
            iguales("muchos formularios distintos", hilos, i ? "otra vez" : "la primera vez");
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* R, con una imagen girada y dos rellenos oblicuos que se tocan, dentro del grupo knockout K y suelto, en distinto orden en cada página. */
static void en_knockout(void) {
    static const char *const contenido[PAGINAS] = {"/K Do q .9 0 0 .9 5 7 cm /R Do Q /K Do", "/R Do /K Do /R Do q .9 0 0 .9 5 7 cm /R Do Q", "q .9 0 0 .9 5 7 cm /R Do Q /R Do /K Do /K Do",
                                                    "/K Do /K Do /R Do", "", "", "", "", "", "", "", ""};
    static const char r[] = "q 120.4 31.2 -29.7 140.1 90.3 60.7 cm /I Do Q .3 .6 .2 rg 40 300 m 330 340 l 325 380 l 35 340 l h f 35 340 m 325 380 l 320 420 l 30 380 l h f";
    static const char k[] = "/R Do q .9 0 0 .9 5 7 cm /R Do Q";
    pdf p = {0};
    char recursos[96];
    snprintf(recursos, sizeof(recursos), "/R %d 0 R /K %d 0 R", FORMAS, FORMAS + 1);
    empezar(&p, recursos, contenido);
    pdf_flujo(&p, r, strlen(r), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Resources << /XObject << /I %d 0 R >> >>", FORMAS + 2);
    pdf_flujo(&p, k, strlen(k), "/Type /XObject /Subtype /Form /BBox [0 0 408 576] /Group << /S /Transparency /K true >> /Resources << /XObject << /R %d 0 R >> >>", FORMAS);
    char px[12 * 12];
    for (int i = 0; i < 12 * 12; i++) px[i] = (char)(i * 37 + i / 12 * 5);
    pdf_flujo(&p, px, sizeof(px), "/Type /XObject /Subtype /Image /Width 12 /Height 12 /ColorSpace /DeviceGray /BitsPerComponent %d", 8);
    pdf_acabar(&p);
    todas("un formulario dentro y fuera de un grupo knockout", &p);
    pdf_liberar(&p);
}

int main(void) {
    en_knockout();
    movida_antes();
    movida_directa();
    muchos(150);
    recortados(20, 4);
    con_imagen("/K Do", "q 0 0 300 440 re W n /L Do Q", "52.3 52.8 220.5 124.8 re f q 101.9 11.4 -11.9 119.9 133.3 64.3 cm /I Do Q");
    con_imagen("q 1 -.0426 .0426 1 0 0 cm 60 60 300 400 re W n /K Do Q", "q 95.5 26.8 266 407 re W n .2 .8 .1 rg 0 0 408 576 re f q 228.3 7.2 -6.5 290 174 163.8 cm /I Do Q /L Do Q",
               "q 77.8 112.8 m 396.7 111.5 l 315.9 458.2 l 103.4 511.8 l h W n .5 .3 .6 rg 63.9 97.3 148.9 96.8 re f Q");
    tras_ventana();
    dentro_y_suelto();
    membrete(0);
    membrete(40);
    const double cuatro = anidados(4), diez = anidados(10);
    COMPROBAR(diez < 30.0 * cuatro, "formularios anidados: con 4 niveles, %.3f s; con 10, %.3f", cuatro, diez);
    static const int cuantas[] = {15, 86, 150, 256, 257, 258, 259}; /* la primera no cuenta: el tope es 256 */
    for (int i = 0; i < 7; i++) copias(cuantas[i]);
    return resultado("formularios_paginas");
}
