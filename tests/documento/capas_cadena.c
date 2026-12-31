/* SPDX-License-Identifier: AGPL-3.0-only */
/* Capas a miles (Kripta Studios; ISO 32000-1, 8.11): cien mil expresiones de visibilidad que se llaman unas a otras, o que se
 * llaman a sí mismas, cien mil capas apagadas, y miles de secuencias ocultas en una página. Todo, desde un hilo con 512 KB de pila,
 * donde una función que se llame a sí misma por cada una no cabe. */
#include <pthread.h>

#include "prueba.h"

enum { N = 100000, SI = 3, NO = 4, PRIMERO = 5, LADO = 60 };
#define FONDO "1 0.8 0 rg 0 0 100 100 re f "
#define TROZO "0 0.4 0.2 rg 10 10 70 70 re f "

/* El catálogo, las páginas, que irán desde el objeto primera, y dos capas, SI y NO. Faltan los objetos desde PRIMERO. */
static void empezar(pdf *p, const char *capas, int paginas, int primera) {
    texto hijas = {0};
    for (int i = 0; i < paginas; i++) poner(&hijas, " %d 0 R", primera + 2 * i);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << %s >> >>", capas);
    pdf_objeto(p, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] >>", paginas, hijas.b);
    free(hijas.b);
    pdf_objeto(p, "<< /Type /OCG /Name (si) >>");
    pdf_objeto(p, "<< /Type /OCG /Name (no) >>");
}

/* Las páginas, con lo que en cada una es la /A de su contenido, y el final. */
static void acabar(pdf *p, const int *usa, const char *const *contenido, int paginas, int primera) {
    COMPROBAR(p->n == primera - 1, "las páginas empiezan en %d", p->n + 1);
    for (int i = 0; i < paginas; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R /Resources << /Properties << /A %d 0 R >> >> >>",
                   primera + 2 * i + 1, usa[i]);
        pdf_contenido(p, contenido[i]);
    }
    pdf_acabar(p);
}

/* ¿Es la página i como la primera (0: oculto), como la segunda (1: visible), o como ninguna (2)? */
static int como(bp_doc *d, int i, int hilos) {
    static uint8_t im[3][LADO * LADO * 4];
    memset(im, 0, sizeof(im));
    dibujar(d, 0, LADO, LADO, hilos, im[0]);
    dibujar(d, 1, LADO, LADO, hilos, im[1]);
    dibujar(d, i, LADO, LADO, hilos, im[2]);
    COMPROBAR(memcmp(im[0], im[1], sizeof(im[0])) != 0, "las dos primeras páginas son iguales");
    return memcmp(im[2], im[0], sizeof(im[0])) == 0 ? 0 : memcmp(im[2], im[1], sizeof(im[0])) == 0 ? 1 : 2;
}

static const char OC[] = FONDO "/OC /A BDC " TROZO "EMC";

static void cadenas(void) {
    /* [/Not siguiente] N veces, y al final NO: lo que se ve cambia con cada una */
    enum { LISTAS = PRIMERO, OCMD = LISTAS + N, SUELTOS = OCMD + N, CICLO = SUELTOS + 3, PAG = CICLO + 5 };
    const int usa[] = {SI, SI, SUELTOS, SUELTOS + 1, SUELTOS + 2, OCMD, OCMD + N / 2, CICLO, CICLO + 1, CICLO + 3, CICLO + 4};
    const char *const contenido[] = {FONDO, FONDO TROZO, OC, OC, OC, OC, OC, OC, OC, OC, OC};
    const int bien[] = {0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0};
    enum { PAGINAS = sizeof(usa) / sizeof(usa[0]) };
    pdf p = {0};
    empezar(&p, "/OCGs [3 0 R 4 0 R] /D << /OFF [4 0 R] >>", PAGINAS, PAG);
    for (int i = 0; i < N; i++) pdf_objeto(&p, "[/Not %d 0 R]", i + 1 < N ? LISTAS + i + 1 : NO);
    for (int i = 0; i < N; i++) pdf_objeto(&p, "<< /Type /OCMD /VE [/And %d 0 R] >>", i + 1 < N ? OCMD + i + 1 : NO);
    pdf_objeto(&p, "<< /Type /OCMD /VE %d 0 R >>", LISTAS);
    pdf_objeto(&p, "<< /Type /OCMD /VE [/Or 4 0 R %d 0 R] >>", LISTAS + 1);
    pdf_objeto(&p, "<< /Type /OCMD /VE [/And [/Or 3 0 R 4 0 R] [/Not [/And 3 0 R %d 0 R]]] >>", LISTAS + 1);
    /* tres que se llaman en corro, otra que lleva a ellas, y una que no */
    pdf_objeto(&p, "<< /Type /OCMD /VE [/And 4 0 R %d 0 R] >>", CICLO + 1);
    pdf_objeto(&p, "<< /Type /OCMD /VE [/Or 4 0 R %d 0 R] >>", CICLO + 2);
    pdf_objeto(&p, "[/Not [/Not %d 0 R]]", CICLO);
    pdf_objeto(&p, "<< /Type /OCMD /VE [/And 4 0 R %d 0 R] >>", CICLO + 2);
    pdf_objeto(&p, "<< /Type /OCMD /VE [/And 4 0 R 3 0 R] >>");
    acabar(&p, usa, contenido, PAGINAS, PAG);
    for (int vez = 0; vez < 4; vez++) { /* lo que se ve no depende de por dónde se empieza */
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < PAGINAS; k++) {
            const int i = vez & 1 ? PAGINAS - 1 - k : k, r = como(d, i, vez & 2 ? 8 : 1);
            COMPROBAR(r == bien[i], "cadenas, vez %d, página %d: %d y no %d", vez, i, r, bien[i]);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* 300.000 [/Not siguiente]: lo que se ve de la mitad no depende de haber preguntado antes por el principio. */
static void honda(void) {
    enum { M = 300000, PAG = PRIMERO + M + 2, PAGINAS = 4 };
    const int usa[] = {SI, SI, PRIMERO + M, PRIMERO + M + 1};
    const char *const contenido[] = {FONDO, FONDO TROZO, OC, OC};
    pdf p = {0};
    empezar(&p, "/OCGs [3 0 R 4 0 R] /D << /OFF [4 0 R] >>", PAGINAS, PAG);
    for (int i = 0; i < M; i++) pdf_objeto(&p, "[/Not %d 0 R]", i + 1 < M ? PRIMERO + i + 1 : NO);
    pdf_objeto(&p, "<< /Type /OCMD /VE %d 0 R >>", PRIMERO);
    pdf_objeto(&p, "<< /Type /OCMD /VE %d 0 R >>", PRIMERO + M / 2);
    acabar(&p, usa, contenido, PAGINAS, PAG);
    for (int vez = 0; vez < 2; vez++) {
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 2; k++) {
            const int i = 2 + (k ^ vez), r = como(d, i, 1);
            COMPROBAR(r == 0, "honda, vez %d, página %d: %d", vez, i, r);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* Una secuencia oculta con un q sin cerrar que ya no cabe en la pila del intérprete, en la página y en un formulario: lo que va
 * detrás del EMC se ve. */
static void llena(void) {
    enum { DE = 56, A = 62 }; /* los q que ya hay */
    static const char detras[] = "0 0.4 0.2 rg 10 10 40 40 re f q 0.5 0 0 0.5 30 30 cm /G Do Q /H sh 0.9 0 0 rg 60 5 20 20 re f";
    for (int n = DE; n <= A; n++) {
        for (int dentro = 1; dentro <= 5; dentro += 4) {
            texto con = {0}, sin = {0};
            for (int i = 0; i < n; i++) {
                poner(&con, "q ");
                poner(&sin, "q ");
            }
            poner(&con, "/OC /A BDC ");
            for (int i = 0; i < dentro; i++) poner(&con, "q 0 0 80 80 re W n ");
            poner(&con, "0 0 1 rg 0 0 100 100 re f EMC %s", detras);
            poner(&sin, "%s", detras);
            pdf p = {0};
            pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [3 0 R] /D << /OFF [3 0 R] >> >> >>");
            pdf_objeto(&p, "<< /Type /Pages /Count 4 /MediaBox [0 0 100 100] /Kids [7 0 R 9 0 R 11 0 R 13 0 R] /Resources << /Properties << /A 3 0 R >>"
                           " /XObject << /C 4 0 R /S 5 0 R /G 6 0 R >> /Shading << /H << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 100 0]"
                           " /BBox [5 60 60 90] /Function << /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [0.8] /N 1 >> >> >> >> >>");
            pdf_objeto(&p, "<< /Type /OCG /Name (no) >>");
            pdf_flujo(&p, con.b, strlen(con.b), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
            pdf_flujo(&p, sin.b, strlen(sin.b), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
            pdf_flujo(&p, TROZO, strlen(TROZO), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
            const char *const cont[] = {con.b, sin.b, "/C Do", "/S Do"};
            for (int i = 0; i < 4; i++) {
                pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 8 + 2 * i);
                pdf_contenido(&p, cont[i]);
            }
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            static uint8_t im[2][LADO * LADO * 4];
            for (int i = 0; i < 4; i += 2) {
                dibujar(d, i, LADO, LADO, 1, im[0]);
                dibujar(d, i + 1, LADO, LADO, 1, im[1]);
                COMPROBAR(memcmp(im[0], im[1], sizeof(im[0])) == 0, "%d q, y %d más ocultos, %s: cambia lo de detrás", n, dentro,
                          i ? "en un formulario" : "en la página");
            }
            bp_close(d);
            pdf_liberar(&p);
            free(con.b);
            free(sin.b);
        }
    }
}

/* La última y la primera de N capas, apagadas por /OFF, por /BaseState o por /AS, y una encendida. */
static void muchas(void) {
    texto todas = {0};
    for (int i = 0; i < N; i++) poner(&todas, " %d 0 R", PRIMERO + i);
    const int ultima = PRIMERO + N - 1, PAG = PRIMERO + N, usa[] = {SI, SI, ultima, PRIMERO, SI};
    const char *const contenido[] = {FONDO, FONDO TROZO, OC, OC, OC};
    static const char *const como_se_apaga[][2] = {{"/OFF [", "]"}, {"/BaseState /OFF /ON [3 0 R] /Nada [", "]"},
                                                   {"/AS [<< /Event /View /Category [/View] /OCGs [", "] >>]"}};
    for (int k = 0; k < 3; k++) {
        pdf p = {0};
        texto capas = {0};
        poner(&capas, "/OCGs [3 0 R 4 0 R%s] /D << %s%s%s >>", todas.b, como_se_apaga[k][0], todas.b, como_se_apaga[k][1]);
        empezar(&p, capas.b, 5, PAG);
        for (int i = 0; i < N; i++) pdf_objeto(&p, "<< /Type /OCG /Name (x) /Usage << /View << /ViewState /OFF >> >> >>");
        acabar(&p, usa, contenido, 5, PAG);
        bp_doc *d = pdf_abrir(&p);
        for (int i = 2; i < 5; i++) {
            const int r = como(d, i, 1);
            COMPROBAR(r == (i == 4), "%d capas, forma %d, página %d: %d", N, k, i, r);
        }
        bp_close(d);
        free(capas.b);
        pdf_liberar(&p);
    }
    free(todas.b);
}

/* Miles de secuencias ocultas entre lo que se ve, con recortes, q y Q dentro, y formularios que ocultan otras: igual que sin ellas. */
static void secuencias(void) {
    enum { VECES = 20000, G = 700 };
    texto con = {0}, sin = {0};
    poner(&con, FONDO);
    poner(&sin, FONDO);
    for (int i = 0; i < VECES; i++) {
        static const char *const ocultas[] = {
            "/OC /A BDC 0 0 1 rg 10 10 50 50 re f EMC ", "/OC /A BDC q 20 20 30 30 re W n 0 0 1 rg 0 0 90 90 re f Q EMC ",
            "q /OC /A BDC 0 0 1 rg 0 0 90 90 re f Q 0 0 99 99 re f EMC ", "/OC /A BDC /F Do 5 5 5 5 re f EMC ", "/F Do ",
            "q /OC /A BDC 30 30 40 40 re W n 0 0 90 90 re f EMC Q ", "/OC /A BDC q q 0 0 1 RG 0 0 m 90 90 l S EMC "};
        if (i % 7 != 6 || i < 100) poner(&con, "%s", ocultas[i % 7]);
        texto *const t[2] = {&con, &sin};
        for (int k = 0; k < 2; k++) poner(t[k], "q %d 0 0 rg %d %d 3 2 re f Q ", i & 1, i % 97, i / 97 % 97);
    }
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [3 0 R 4 0 R] /D << /OFF [4 0 R] >> >> >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 2 /MediaBox [0 0 100 100] /Kids [6 0 R 8 0 R] /Resources << /Properties << /A 4 0 R >>"
                   " /XObject << /F 5 0 R >> >> >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (si) >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (no) >>");
    static const char forma[] = "/OC /A BDC 0 0 1 rg 0 0 50 50 re f EMC /OC /A BDC 10 10 80 80 re f";
    pdf_flujo(&p, forma, strlen(forma), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Properties << /A 4 0 R >> >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 7 0 R >>");
    pdf_contenido(&p, con.b);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 9 0 R >>");
    pdf_contenido(&p, sin.b);
    pdf_acabar(&p);
    uint8_t *a = (uint8_t *)calloc(G * G, 4), *b = (uint8_t *)calloc(G * G, 4);
    if (!a || !b) exit(2);
    bp_doc *d = pdf_abrir(&p);
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        dibujar(d, 0, G, G, hilos, a);
        dibujar(d, 1, G, G, hilos, b);
        COMPROBAR(memcmp(a, b, G * G * 4u) == 0, "%d secuencias ocultas, %d hilos: cambian lo que se ve", VECES, hilos);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(b);
    free(con.b);
    free(sin.b);
}

static void *todo(void *nada) {
    cadenas();
    honda();
    muchas();
    llena();
    secuencias();
    return nada;
}

int main(void) {
    pthread_attr_t a;
    pthread_t h;
    if (pthread_attr_init(&a) != 0 || pthread_attr_setstacksize(&a, 512u * 1024u) != 0 || pthread_create(&h, &a, todo, NULL) != 0) return 2;
    pthread_join(h, NULL);
    pthread_attr_destroy(&a);
    return resultado("capas_cadena");
}
