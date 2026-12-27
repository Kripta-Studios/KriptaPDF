/* SPDX-License-Identifier: AGPL-3.0-only */
/* Memoria de lo que se prepara en cada uso de un objeto (Kripta Studios): los guiones largos y los espacios por defecto de un formulario, el
 * árbol de una celda de mosaico y el diccionario de una imagen en línea. Usado miles de veces, lo que sobra no se queda hasta el final de
 * la página. Lo que sí sirve, entero: funciones hondas y anchas en el espacio de una imagen en línea. Y miles de listas de guiones distintas
 * no se buscan una por una. */
#include <math.h>
#include <sys/resource.h>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#endif
#include <time.h>
#include <unistd.h>

#include "prueba.h"

#define LARGA 9000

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

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

typedef struct caso {
    const char *nombre;
    const char *recursos;  /* de la página */
    const char *contenido; /* veces veces; sin él, el formulario 5 a tantas escalas distintas */
    const char *dic5, *datos5; /* el formulario o la celda */
    const char *obj6;
    int veces, tope_mb;
} caso;

/* s, con LARGA ceros donde lleva @ y LARGA claves donde lleva #. */
static texto desplegar(const char *s) {
    texto t = {0};
    poner(&t, "%s", "");
    for (; *s; s++) {
        if (*s != '@' && *s != '#') poner(&t, "%c", *s);
        for (int i = 0; (*s == '@' || *s == '#') && i < LARGA; i++) poner(&t, *s == '#' ? "/a%d 0 " : "0 ", i);
    }
    return t;
}

static void medir(const caso *c) {
    pdf p = {0};
    texto con = {0}, una = desplegar(c->contenido ? c->contenido : ""), datos = desplegar(c->datos5), seis = desplegar(c->obj6);
    for (int i = 0; i < c->veces; i++) {
        if (c->contenido) anadir(&con, una.b, una.n);
        else poner(&con, "q %.4f 0 0 %.4f 0 0 cm /F Do Q\n", 1.0 + i * 1e-3, 1.0 + i % 499 * 7e-3);
    }
    poner(&con, " 1 0 0 rg 50 50 50 50 re f");
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << %s >> >>", c->recursos);
    pdf_contenido(&p, con.b);
    pdf_flujo(&p, datos.b, datos.n, "%s", c->dic5);
    pdf_objeto(&p, "%s", seis.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[100 * 100 * 4];
    const size_t antes = pico_mb();
    dibujar(d, 0, 100, 100, 4, px);
    const size_t mas = pico_mb() - antes;
    if (getenv("VERLO")) fprintf(stderr, "%s: %zu -> +%zu MB\n", c->nombre, antes, mas);
    COMPROBAR(CON_ASAN || mas <= (size_t)c->tope_mb, "%s: el pico de memoria crece %zu MB (tope %d)", c->nombre, mas, c->tope_mb);
    static const uint8_t rojo[3] = {255, 0, 0};
    comprobar_punto(px, 100, 0, 75, 75, rojo, 0);
    bp_close(d);
    pdf_liberar(&p);
    free(con.b);
    free(una.b);
    free(datos.b);
    free(seis.b);
}

/* Cada caso, en su proceso: el pico no baja. En Windows no hay fork: la prueba se vuelve a llamar con el número del caso. */
#ifdef _WIN32
static const char *programa;
static int pedido; /* 0: todos; GRABADOS, los mosaicos grabados */
#define GRABADOS 1000
static void ver(const caso *c) {
    static int numero;
    if (++numero == pedido) {
        medir(c);
        exit(resultado(c->nombre));
    }
    if (pedido) return;
    char n[12];
    snprintf(n, sizeof(n), "%d", numero);
    const intptr_t s = _spawnl(_P_WAIT, programa, "memoria_por_uso", n, NULL);
    COMPROBAR(s == 0, "%s: estado %d", c->nombre, (int)s);
}
#else
static void ver(const caso *c) {
    fflush(NULL);
    const pid_t p = fork();
    if (p == 0) {
        fallos = 0; /* los de los casos de antes */
        medir(c);
        exit(resultado(c->nombre));
    }
    int s = 1;
    COMPROBAR(p > 0 && waitpid(p, &s, 0) == p && s == 0, "%s: estado %d", c->nombre, s);
}
#endif

/* Rellenos de mosaico grabados para pintarse por franjas: cada uno de los 4 mosaicos lee 45 objetos de 14 KB, y el último se usa 60 veces. Lo
 * leído no espera con ellos. */
static void grabados(void) {
    enum { MOSAICOS = 4, ESTADOS = 45, USOS = 60, LADO = 600 };
    texto larga = {0}, con = {0}, rec = {0};
    for (int i = 0; i < 7000; i++) poner(&larga, "%s", " 0");
    for (int i = 0; i < MOSAICOS; i++) poner(&rec, "/P%d %d 0 R ", i, 5 + i);
    for (int i = 0; i < USOS; i++)
        poner(&con, "/Pattern cs /P%d scn %d %d 25 25 re f\n", i < MOSAICOS ? i : MOSAICOS - 1, i % 20 * 30, i / 20 * 30);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /Pattern << %s>> >> >>", rec.b);
    pdf_contenido(&p, con.b);
    for (int i = 0; i < MOSAICOS; i++) {
        texto g = {0}, c = {0};
        for (int k = 0; k < ESTADOS; k++) {
            poner(&g, "/G%d %d 0 R ", k, 5 + MOSAICOS + i * ESTADOS + k);
            poner(&c, "/G%d gs ", k);
        }
        poner(&c, "%s", "1 0 0 rg 0 0 9 9 re f");
        pdf_flujo(&p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 9 9] /XStep 9 /YStep 9 /Resources << /ExtGState << %s>> >>", g.b);
        free(g.b);
        free(c.b);
    }
    for (int i = 0; i < MOSAICOS * ESTADOS; i++) pdf_objeto(&p, "<< /X [%s] >>", larga.b);
    pdf_acabar(&p);
    uint8_t *px = (uint8_t *)malloc(LADO * LADO * 4);
    if (!px) exit(2);
    bp_doc *d = pdf_abrir(&p);
    const size_t antes = pico_mb();
    dibujar(d, 0, LADO, LADO, 4, px);
    const size_t mas = pico_mb() - antes;
    if (getenv("VERLO")) fprintf(stderr, "mosaicos grabados: %zu -> +%zu MB\n", antes, mas);
    COMPROBAR(CON_ASAN || mas <= 200, "mosaicos grabados: el pico de memoria crece %zu MB (tope 200)", mas);
    static const uint8_t rojo[3] = {255, 0, 0};
    comprobar_punto(px, LADO, 0, 310, 70, rojo, 0);
    bp_close(d);
    pdf_liberar(&p);
    free(px);
    free(larga.b);
    free(con.b);
    free(rec.b);
}

/* Un formulario de FIGURAS triángulos, citado veces veces en una celda. */
static void celda(int veces) {
    enum { FIGURAS = 1000 };
    texto cita = {0}, forma = {0};
    for (int i = 0; i < veces; i++) poner(&cita, "/F Do ");
    for (int i = 0; i < FIGURAS; i++) poner(&forma, "%d %d m %d %d l %d %d l f ", i % 50, i / 50, i % 50 + 1, i / 50, i % 50, i / 50 + 1);
    texto dic = {0}, seis = {0};
    poner(&dic, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 50 50] /XStep 50 /YStep 50 /Resources << /XObject << /F 6 0 R >> >>");
    poner(&seis, "<< /Type /XObject /Subtype /Form /BBox [0 0 50 50] /Length %zu >>\nstream\n%s\nendstream", forma.n, forma.b);
    const caso c = {"formularios en una celda", "/Pattern << /P 5 0 R >>", "/Pattern cs /P scn 0 0 99 99 re f", dic.b, cita.b, seis.b, 1, 200};
    ver(&c);
    free(cita.b);
    free(forma.b);
    free(dic.b);
    free(seis.b);
}

/* Una imagen en línea cuyo espacio es rojo por una función de tipo 3 dentro de otra, `hondo` veces, con `ancho` tramos la última. */
static void funcion_en_linea(int hondo, int ancho) {
    static uint8_t px[100 * 100 * 4];
    texto c = {0};
    poner(&c, "%s", "q 90 0 0 90 5 5 cm BI /W 1 /H 1 /BPC 8 /CS [/Separation /q /DeviceRGB ");
    for (int i = 0; i < hondo; i++) poner(&c, "%s", "<< /FunctionType 3 /Domain [0 1] /Bounds [] /Encode [0 1] /Functions [");
    poner(&c, "%s", "<< /FunctionType 3 /Domain [0 1] /Bounds [");
    for (int i = 1; i < ancho; i++) poner(&c, "%.6f ", (double)i / ancho);
    poner(&c, "%s", "] /Encode [");
    for (int i = 0; i < ancho; i++) poner(&c, "%s", "0 1 ");
    poner(&c, "%s", "] /Functions [");
    for (int i = 0; i < ancho; i++) poner(&c, "%s", "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 0 0] /C1 [1 0 0] >> ");
    for (int i = 0; i <= hondo; i++) poner(&c, "%s", "] >> ");
    poner(&c, "%s", "] ID a EI Q");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "%s", "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << >> >>");
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, 100, 100, 1, px);
    static const uint8_t rojo[3] = {255, 0, 0};
    comprobar_punto(px, 100, 0, 50, 50, rojo, 0);
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
}

/* La CPU de n trazos, cada uno con su lista de 40 guiones; la menor de tres. */
static double listas_distintas(int n) {
    static uint8_t px[100 * 100 * 4];
    texto c = {0};
    for (int i = 0; i < n; i++) {
        poner(&c, "%s", "[");
        for (int k = 0; k < 40; k++) poner(&c, "%d ", 1 + (i * 7 + k * k + (i >> k % 13)) % 9);
        poner(&c, "%d] 0 d 0 0 m 1 1 l S\n", 10 + i);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "%s", "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    double menor = 1e9;
    for (int i = 0; i < 3; i++) {
        bp_doc *d = pdf_abrir(&p);
        const clock_t t = clock();
        dibujar(d, 0, 100, 100, 1, px);
        menor = fmin(menor, (double)(clock() - t) / CLOCKS_PER_SEC);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(c.b);
    return menor;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    programa = _pgmptr;
    pedido = argc > 1 ? atoi(argv[1]) : 0;
    if (pedido == GRABADOS) {
        grabados();
        return resultado("mosaicos grabados");
    }
#else
    (void)argc, (void)argv;
#endif
#define FORMA(r) "/Type /XObject /Subtype /Form /BBox [0 0 50 50] /Resources << " r " >>"
#define DEFECTO "/DefaultRGB [/CalRGB << /WhitePoint [.9505 1 1.089] /Gamma [1.8 1.8 1.8] >>]"
#define F5 "/XObject << /F 5 0 R >>"
    /* «formularios» es lo que gasta dibujar tantos, sin lo que se prueba */
    static const caso casos[] = {
        {"imagen en línea", "", "q 9 0 0 9 0 0 cm BI /W 1 /H 1 /BPC 8 /CS /G /X [@] ID a EI Q ", "", "", "[]", 1000, 60},
        {"formularios", F5, NULL, FORMA(""), "0 0 1 rg 0 0 9 9 re f", "[]", 2000, 1000},
        {"guiones largos", F5, NULL, FORMA("/ExtGState << /G << /D [6 0 R 0] >> >>"), "/G gs 0 0 m 9 9 l S", "[5 6 9 1 8 4 1 3 2 @]", 2000, 120},
        {"guiones largos con d", F5, NULL, FORMA(""), "[5 6 9 1 8 4 1 3 2 @] 0 d 0 0 m 9 9 l S", "[]", 2000, 120},
        {"espacio por defecto", F5, NULL, FORMA("/ColorSpace << " DEFECTO " /C 6 0 R >>"), "/C cs 0 sc 0 0 9 9 re f",
         "[/Indexed /DeviceRGB 1 <000000ff0000> @]", 2000, 120},
        {"sombreado con espacio por defecto", F5, NULL, FORMA("/ColorSpace << " DEFECTO " >> /Shading << /S 6 0 R >>"), "/S sh",
         "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 50 50] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> # >>",
         2000, 120},
    };
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) ver(&casos[i]);
    celda(1500);
    fflush(NULL);
#ifdef _WIN32
    char n[12];
    snprintf(n, sizeof(n), "%d", GRABADOS);
    const intptr_t estado = _spawnl(_P_WAIT, programa, "memoria_por_uso", n, NULL);
    COMPROBAR(estado == 0, "mosaicos grabados: estado %d", (int)estado);
#else
    const pid_t hijo = fork();
    if (hijo == 0) {
        fallos = 0;
        grabados();
        exit(resultado("mosaicos grabados"));
    }
    int estado = 1;
    COMPROBAR(hijo > 0 && waitpid(hijo, &estado, 0) == hijo && estado == 0, "mosaicos grabados: estado %d", estado);
#endif
    funcion_en_linea(12, 1);
    funcion_en_linea(0, 400);
    const double pocas = listas_distintas(5000), muchas = listas_distintas(40000);
    COMPROBAR(muchas <= 20.0 * pocas + 0.1, "ocho veces más listas de guiones: %.3f s y %.3f s", pocas, muchas);
    return resultado("memoria_por_uso");
}
