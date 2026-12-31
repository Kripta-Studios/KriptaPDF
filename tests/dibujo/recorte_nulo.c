/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte que no deja ver nada (Kripta Studios; bp_ld_ruta_doble, ISO 32000-1, 8.5.3.3.3): dos trayectos iguales con la regla
 * par-impar, como los que muchos escaneos con OCR ponen antes del texto que no se ve. Lo que va dentro no se pinta, la página sale igual
 * con 1 hilo, sin lista, y con más, y una ventana suya sale como en la página. Los que se le parecen (con W, distintos, con un tercero,
 * uno solo) recortan lo suyo. Y la lista de la página no se vacía al llegar uno: con 4.000 píxeles de lado, su superficie de 16 bytes
 * por píxel no se llega a escribir. */
#include "prueba.h"

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

enum { LADO = 1000, GRANDE = 4000, CASOS = 9, FORMAS = 4 };

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_SANEADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif

/* clang en x86-64 no lleva a la lista las imágenes ampliadas (BP_SUMA4_ORDEN, en src/sistema/kripta_x86.h): las pinta a mano, y esa memoria no es
 * del recorte. */
#if defined(__clang__) && defined(__x86_64__)
#define IMAGEN_EN_LISTA false
#else
#define IMAGEN_EN_LISTA true
#endif

/* 0 con un saneador, que pone su propia memoria: ahí no se mira. */
static double pico_mib(void) {
#if defined(_WIN32) || defined(CON_SANEADOR)
    return 0.0;
#else
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
#endif
}

static const char *const formas[FORMAS] = {
    "0 0 200 200 re", "20.3 31.7 140.25 90.5 re", "30 30 m 170 40 l 90 160 l h", "60 20 m 60 150 l 140 150 l 140 20 l h",
};

/* El recorte del caso c con la forma f. nulo: con él no se ve nada. */
static bool recorte(texto *t, int c, const char *f) {
    switch (c) {
    case 0: poner(t, "%s %s W* n ", f, f); return true;
    case 1: poner(t, "10 10 150 170 re W n %s %s W* n ", f, f); return true; /* dentro de otro */
    case 2: poner(t, "%s %s W* n 5 5 180 180 re W n ", f, f); return true;  /* y con otro dentro */
    case 3: poner(t, "%s %s W* n 40 40 m 160 50 l 100 150 l h W n ", f, f); return true;
    case 4: poner(t, "0.8 0.3 -0.3 0.8 20 10 cm %s %s W* n ", f, f); return true;
    case 5: poner(t, "%s %s W n ", f, f); return false;
    case 6: poner(t, "%s 60 60 50 50 re W* n ", f); return false; /* dos, pero distintos */
    case 7: poner(t, "%s %s 50 50 90 70 re W* n ", f, f); return false;
    default: poner(t, "%s W* n ", f); return false;
    }
}

static void dentro(texto *t, bool imagen) {
    poner(t, "0.9 0.2 0.1 rg 15 15 120 60 re f 0 0.4 0.8 RG 3 w 10 180 m 190 25 l S 0 g BT /F 30 Tf 20 90 Td (Recorte) Tj ET "
             "/A gs 0.2 0.7 0.3 rg 50 50 m 180 70 l 90 190 l h f ");
    if (imagen) poner(t, "q 60 0 0 60 100 100 cm BI /W 2 /H 2 /CS /G /BPC 8 /F /AHx ID 10C0F040> EI Q ");
    poner(t, "BT 3 Tr /F 12 Tf 30 30 Td (no se ve) Tj 0 Tr ET ");
}

/* con: con lo que va dentro del recorte; imagen: también la imagen. */
static bool pagina(pdf *p, int caso, int forma, bool con, bool imagen, int medida) {
    texto t = {0};
    bool nulo = true;
    poner(&t, "0.8 0.9 1 rg 0 0 200 100 re f 0.3 g 20 20 160 30 re f q ");
    if (con || caso >= 5) nulo = recorte(&t, caso, formas[forma]);
    if (con) dentro(&t, imagen);
    poner(&t, "Q 0.5 0 0.5 rg 90 5 20 190 re f 0 g BT /F 14 Tf 12 150 Td (despues) Tj ET\n");
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Font << /F << /Type /Font"
                  " /Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /A << /ca 0.4 /CA 0.6 >> >> >> >>", medida, medida);
    pdf_flujo(p, t.b, t.n, "%s", "");
    free(t.b);
    pdf_acabar(p);
    return nulo;
}

static void una(int caso, int forma, bool con, int lado, int hilos, uint8_t *px, bool *nulo) {
    pdf p = {0};
    *nulo = pagina(&p, caso, forma, con, lado != GRANDE || IMAGEN_EN_LISTA, 200);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, lado, lado, hilos, px);
    if (*nulo && lado == LADO && hilos == 4) { /* la mitad de abajo, pedida aparte: también lleva lista */
        static uint8_t v[LADO * LADO * 2];
        bp_render_opts o = {.num_threads = hilos, .use_viewport = 1, .vx1 = 1.0, .vy0 = 0.5, .vy1 = 1.0};
        COMPROBAR(bp_render_page(d, 0, LADO, LADO / 2, &o, v) == 0, "no dibuja la ventana");
        COMPROBAR(memcmp(v, px + sizeof(v), sizeof(v)) == 0, "caso %d, forma %d: la ventana no sale como la página", caso, forma);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    bool nulo, otro;
    for (int c = 0; c < CASOS; c++) {
        for (int f = 0; f < FORMAS; f++) {
            una(c, f, true, LADO, 1, a, &nulo);
            for (int h = 2; h <= 8; h *= 2) {
                una(c, f, true, LADO, h, b, &otro);
                COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "caso %d, forma %d: con %d hilos no sale como con 1", c, f, h);
            }
            una(c, f, false, LADO, 4, b, &otro);
            COMPROBAR((memcmp(a, b, sizeof(a)) == 0) == nulo, "caso %d, forma %d: lo de dentro %s", c, f, nulo ? "se ve" : "no se ve");
        }
    }
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u);
    if (!px) exit(2);
    una(0, 0, false, GRANDE, 4, px, &nulo);
    const double antes = pico_mib();
    for (int f = 0; f < FORMAS; f++) una(0, f, true, GRANDE, 4, px, &nulo);
    const double mas = pico_mib() - antes;
    COMPROBAR(mas < 100.0, "el recorte que no deja ver nada pide %.0f MiB más", mas);
    free(px);
    return resultado("recorte_nulo");
}
