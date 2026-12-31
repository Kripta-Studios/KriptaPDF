/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cientos de formularios, uno dentro de otro (Kripta Studios; ISO 32000-1, 8.10.1: no hay tope). Lo que pinta el último sale igual que en la
 * página, también si cada uno mueve lo de dentro, si son grupos y si el color viene de fuera; con 1 y con 8 hilos, al repetirlo y por
 * ventanas. Un ciclo se corta, y uno que se dobla en cada nivel no cuesta lo que pesa. Sale con 0 si va bien. */
#include "coste.h"

/* Sin sitio para la pila de sobra, la página sale sin lo de más adentro, pero lo dice. */
#if defined(__linux__)
#include <sys/resource.h>
#include <unistd.h>
static bool acotar(long mb) { /* a esos MB más de los que ya se usan */
    long pag = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return false;
    const bool leido = fscanf(f, "%ld", &pag) == 1;
    fclose(f);
    struct rlimit r;
    if (!leido || getrlimit(RLIMIT_AS, &r) != 0) return false;
    r.rlim_cur = (rlim_t)pag * (rlim_t)sysconf(_SC_PAGESIZE) + ((rlim_t)mb << 20);
    return setrlimit(RLIMIT_AS, &r) == 0;
}
#else
static bool acotar(long mb) {
    (void)mb;
    return false;
}
#endif

enum { LADO = 100, CONTENIDO = 4, PRIMERO = 5 };
#define PAPEL "1 .9 .5 rg 0 0 100 100 re f 0 .4 .8 rg "
#define HOJA "20 20 50 40 re f 0 .5 0 rg 60 50 20 30 re f"

/* n formularios: cada uno hace `cada`, y el último, la hoja. ciclo: el último hace el primero. */
static pdf cadena(int n, const char *cada, const char *grupo, const char *hoja, bool ciclo) {
    pdf o = {0};
    pdf_arbol(&o, 1, 3, 1);
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /F %d 0 R >> >> /Contents %d 0 R >>",
               PRIMERO, CONTENIDO);
    pdf_contenido(&o, PAPEL "/F Do");
    for (int i = 0; i < n; i++) {
        const bool ultimo = i == n - 1;
        const char *c = ultimo && !ciclo ? hoja : cada;
        pdf_flujo(&o, c, strlen(c), "/Type /XObject /Subtype /Form /BBox [%s] %s /Resources << /XObject << /F %d 0 R >> >>",
                  strstr(cada, "cm ") && !ciclo ? "-400 -400 500 500" : "0 0 100 100", grupo, ultimo ? PRIMERO : PRIMERO + i + 1);
    }
    pdf_acabar(&o);
    return o;
}

static int peor_de(const uint8_t *a, const uint8_t *b, size_t n) {
    int peor = 0;
    for (size_t j = 0; j < n; j++) {
        const int e = abs((int)a[j] - (int)b[j]);
        if (e > peor) peor = e;
    }
    return peor;
}

int main(void) {
    static const struct {
        const char *nombre;
        int n;
        const char *cada, *grupo, *hoja; /* la hoja, como si los de fuera no movieran nada */
    } casos[] = {
        {"48", 48, "/F Do", "", HOJA},
        {"49", 49, "/F Do", "", HOJA},
        {"300", 300, "/F Do", "", HOJA},
        {"500", 500, "/F Do", "", HOJA},
        {"40 grupos", 40, "/F Do", "/Group << /S /Transparency >>", "0 .4 .8 rg " HOJA},
        {"300 grupos", 300, "/F Do", "/Group << /S /Transparency >>", "0 .4 .8 rg " HOJA},
        {"300 que mueven", 300, "q 1 0 0 1 -1 1 cm /F Do Q", "", "1 0 0 1 299 -299 cm " HOJA},
        {"300 y algo detrás", 300, "q /F Do Q 0 0 0 rg 90 90 4 4 re f", "", HOJA " 0 0 0 rg 90 90 4 4 re f"},
    };
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], v[LADO * LADO * 4];
    for (int i = 0; i < (int)(sizeof(casos) / sizeof(casos[0])); i++) {
        pdf p = cadena(casos[i].n, casos[i].cada, casos[i].grupo, casos[i].hoja, false), q = {0};
        pdf_arbol(&q, 1, 3, 1);
        pdf_objeto(&q, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
        texto t = {0};
        poner(&t, PAPEL "%s%s", strstr(casos[i].hoja, "cm ") ? "1 0 0 1 -299 299 cm " : "", casos[i].hoja);
        pdf_contenido(&q, t.b);
        free(t.b);
        pdf_acabar(&q);
        bp_doc *e = pdf_abrir(&q), *d = pdf_abrir(&p);
        dibujar(e, 0, LADO, LADO, 1, b);
        dibujar(d, 0, LADO, LADO, 1, a);
        COMPROBAR(peor_de(a, b, sizeof(a)) <= 2, "%s: diferencia máxima %d", casos[i].nombre, peor_de(a, b, sizeof(a)));
        for (int hilos = 1; hilos <= 8; hilos += 7) {
            dibujar(d, 0, LADO, LADO, hilos, v);
            COMPROBAR(memcmp(a, v, sizeof(a)) == 0, "%s: distinta al repetirla con %d hilos", casos[i].nombre, hilos);
        }
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    /* Ciclos de uno, de siete y de sesenta: solo se ve lo que pinta cada uno antes de llamar al siguiente. */
    static const int ciclos[] = {1, 7, 60};
    static const uint8_t azul[3] = {0, 102, 204}, papel[3] = {255, 230, 128};
    for (int i = 0; i < 3; i++) {
        pdf p = cadena(ciclos[i], "20 20 60 60 re f /F Do", "", "", true);
        ver_coste("ciclo", &p, LADO, azul, 1.0);
        pdf_liberar(&p);
    }
    pdf p = cadena(400, "/F Do 1 0 0 1 1 0 cm /F Do", "", "0 0 5 5 re f", false);
    ver_coste("se dobla", &p, LADO, papel, 3.0);
    pdf_liberar(&p);
    p = cadena(300, "/F Do", "", HOJA, false);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, a);
    COMPROBAR(bp_render_incomplete() == 0, "300 niveles: dice que falta algo y no falta");
    if (!ANALIZADOR && acotar(200)) { /* la pila son 256 */
        const bp_render_opts uno = {.num_threads = 1};
        memset(b, 0, sizeof(b));
        const int r = bp_render_page(d, 0, LADO, LADO, &uno, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) != 0, "300 niveles, sin memoria: ha cabido, y así no se prueba nada");
        COMPROBAR(r != 0 && bp_render_incomplete() == 1, "300 niveles, sin memoria: falta algo y da %d, sin decirlo", r);
        COMPROBAR(b[3] == 255, "300 niveles, sin memoria: no deja lo que sí se ha podido pintar");
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("formularios_hondos");
}
