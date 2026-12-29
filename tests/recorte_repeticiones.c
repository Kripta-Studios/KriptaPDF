/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un recorte de millones de puntos que da muchas vueltas por las mismas aristas (Kripta Studios; ISO 32000-1, 8.5.3.3 y
 * 8.5.4). Con la regla de la vuelta distinta de cero deja lo mismo que una vuelta sola; con la de par o impar, lo mismo si
 * son impares y nada si son pares. De un tirón, en trayectos sueltos, y la ida y la vuelta, que se quitan. Con 1 y con 8
 * hilos, y sin que cueste lo que cuestan todas sus aristas. Sale con 0 si va bien. */
#include "coste.h"

enum { LADO = 500, PUNTAS = 101 };

static void vuelta(texto *t, bool sigue, bool al_reves) {
    for (int k = 0; k < PUNTAS; k++) {
        const int i = al_reves ? PUNTAS - k : k; /* la misma estrella; al revés, desde el mismo punto */
        poner(t, "%d %d %c ", (i % PUNTAS) * 37 % 191 - 20, (i % PUNTAS) * 83 % 173 - 30, k || sigue ? 'l' : 'm');
    }
}

int main(void) {
    static const struct {
        const char *nombre, *regla;
        int vueltas;
        bool sueltas, ida_y_vuelta;
        int como; /* 1: como una vuelta; 0: no deja nada */
    } casos[] = {
        {"muchas vueltas", "W", 20001, false, false, 1},
        {"sueltas", "W", 6000, true, false, 1},
        {"impares", "W*", 6001, false, false, 1},
        {"pares", "W*", 6000, false, false, 0},
        {"ida y vuelta", "W", 6000, true, true, 0},
        {"ida y vuelta, y una más", "W", 6001, true, true, 1},
    };
    enum { N = sizeof(casos) / sizeof(casos[0]) };
    pdf o = {0};
    pdf_arbol(&o, N + 2, 3, 2);
    for (int i = 0; i < N + 2; i++) {
        texto t = {0};
        poner(&t, ".9 1 .6 rg 0 0 150 150 re f ");
        if (i < N) {
            for (int v = 0; v < casos[i].vueltas; v++) {
                vuelta(&t, v > 0 && !casos[i].sueltas, casos[i].ida_y_vuelta && (v & 1));
                if (casos[i].sueltas) poner(&t, "h ");
            }
            poner(&t, "h %s n ", casos[i].regla);
        } else {
            vuelta(&t, false, false);
            poner(&t, "h %s n ", i == N ? "W" : "W*");
        }
        poner(&t, "0 0 .8 rg 0 0 150 150 re f");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 150 150] /Contents %d 0 R >>", 4 + 2 * i);
        const texto z = zlib_sin_comprimir(t.b, t.n);
        pdf_flujo(&o, z.b, z.n, "/Filter /FlateDecode");
        free(z.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static const uint8_t fuera[4] = {230, 255, 153, 255}, dentro[4] = {0, 0, 204, 255};
    static uint8_t una[2][LADO * LADO * 4], a[LADO * LADO * 4];
    for (int r = 0; r < 2; r++) dibujar(d, N + r, LADO, LADO, 1, una[r]);
    for (int i = 0; i < N; i++) {
        const double t0 = cpu_s();
        dibujar_hilos(d, i, LADO, a);
        const double t1 = cpu_s() - t0;
        const uint8_t *e = una[casos[i].regla[1] ? 1 : 0];
        int distintos = 0, azules = 0;
        for (size_t k = 0; k < sizeof(a); k += 4) {
            azules += a[k] < 100;
            /* de la vuelta sola, los píxeles enteros: con pocos puntos, el borde sale suave */
            const bool entero = memcmp(e + k, fuera, 4) == 0 || memcmp(e + k, dentro, 4) == 0;
            distintos += casos[i].como ? entero && memcmp(a + k, e + k, 4) != 0 : memcmp(a + k, fuera, 4) != 0;
        }
        COMPROBAR(distintos <= (casos[i].como ? 12 : 0), "%s: %d píxeles distintos", casos[i].nombre, distintos);
        COMPROBAR(!casos[i].como || azules > LADO, "%s: solo %d píxeles pintados", casos[i].nombre, azules);
        COMPROBAR(ANALIZADOR || t1 < 2.5, "%s: %.1f s de CPU", casos[i].nombre, t1);
        printf("%s: %d píxeles, %d distintos, %.2f s de CPU\n", casos[i].nombre, azules, distintos, t1);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("recorte_repeticiones");
}
