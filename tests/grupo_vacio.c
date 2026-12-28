/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los grupos no aislados sobre un fondo sin pintar (Kripta Studios; ISO 32000-1, 11.4.8): ahí no hay contribución del
 * fondo que quitar, y su contenido se dibuja una vez y no dos. Sale lo mismo que con el fondo pintado en otra parte. */
#include <time.h>

#include "pares.h"

#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
#define AISLADO FORMULARIO "/Group << /S /Transparency /I true /CS /DeviceRGB >> "
#define GRUPO "/Type /XObject /Subtype /Form /Group << /S /Transparency /CS /DeviceRGB >> "
#define MEZCLA "/ExtGState << /M << /BM /Multiply >> /T << /ca 0.5 /BM /Screen >> /L << /SMask << /Type /Mask /S /Luminosity /G 4 0 R >> >> >> "
#define DOS(n) {AISLADO "/Resources << /XObject << /G " n " 0 R >> >>", "/G Do 0 0 1 rg 1 1 3 3 re f"}, \
               {AISLADO "/Resources << /XObject << /G " n " 0 R >> >>", "0 0 1 rg 1 1 3 3 re f /G Do"}

enum { VECES = 30 };

static double cpu(const char *recursos, const par_objeto *objetos, int nobj, const char *c) {
    const par p[] = {{"muchos", c, c, 600, 0}};
    const clock_t t0 = clock();
    pares_correr("grupo_vacio, muchos", recursos, objetos, nobj, p, 1);
    return (double)(clock() - t0) / CLOCKS_PER_SEC;
}

int main(void) {
    texto caro = {0}, vacio = {0}, pintado = {0};
    poner(&caro, "/M gs\n");
    for (int i = 0; i < 40; i++) poner(&caro, "0.%d 0.9 0.8 rg 10 %d 90 80 re f\n", 5 + i % 5, 10 + i % 10);
    const par_objeto objetos[] = {
        {GRUPO "/BBox [0 0 100 100] /Resources << " MEZCLA ">>", "/M gs 0.8 0.5 0.2 rg 10 10 60 60 re f 0.2 0.6 0.9 rg 30 30 60.5 60.5 re f /T gs 0.5 g 20 50 m 90 90 l 60 10 l f"}, /* 3 */
        {GRUPO "/BBox [0 0 100 100]", "0.8 g 0 0 100 60 re f"}, /* 4 */
        {GRUPO "/BBox [10.3 10.7 80.2 70.9] /Resources << " MEZCLA ">>", "/M gs 0.8 0.5 0.2 rg 0 0 70 100 re f 0.2 0.6 0.9 rg 30 0 100 100 re f"}, /* 5: la caja corta los bordes */
        {GRUPO "/BBox [0 0 100 100] /Resources << " MEZCLA "/XObject << /D 3 0 R >> >>", "/M gs /D Do 0.7 g 40 5 30 90 re f /D Do"}, /* 6: con otro dentro */
        {GRUPO "/BBox [0 0 100 100] /Resources << " MEZCLA ">>", "/L gs /M gs 0.8 0.5 0.2 rg 10 10 60 60 re f 0.3 0.6 0.9 rg 30 30 60 60 re f"}, /* 7: con máscara */
        {GRUPO "/BBox [0 0 100 100] /Resources << " MEZCLA ">>", "50 10 m 90 50 l 50 90 l 10 50 l h W n /M gs 0.8 0.5 0.2 rg 0 0 100 100 re f 0.3 0.6 0.9 rg 30 30 60 60 re f"}, /* 8: con recorte */
        {GRUPO "/BBox [0 0 100 100] /Resources << " MEZCLA ">>", caro.b}, /* 9 */
        DOS("3"), DOS("5"), DOS("6"), DOS("7"), DOS("8"), DOS("9"), /* 10 a 21 */
    };
    const int nobj = (int)(sizeof(objetos) / sizeof(objetos[0]));
    static const char recursos[] = "/ExtGState << /T << /ca 0.7 >> >> /XObject << /A 10 0 R /B 11 0 R /C 12 0 R /D 13 0 R /E 14 0 R /F 15 0 R /G 16 0 R /H 17 0 R "
                                   "/I 18 0 R /J 19 0 R /V 20 0 R /P 21 0 R >>";
    static const par pares[] = {
        {"mezclas", "/A Do", "/B Do", 300, 1},
        {"mezclas, con opacidad y fondo", "0.9 1 0.6 rg 0 0 100 50 re f /T gs /A Do", "0.9 1 0.6 rg 0 0 100 50 re f /T gs /B Do", 300, 1},
        {"caja que corta", "/C Do", "/D Do", 317, 1},
        {"otro dentro", "/E Do", "/F Do", 300, 1},
        {"con máscara", "/G Do", "/H Do", 300, 1},
        {"con recorte", "/I Do", "/J Do", 317, 1},
        {"recorte de fuera", "20 20 m 90 30 l 40 95 l h W n /C Do", "20 20 m 90 30 l 40 95 l h W n /D Do", 317, 1},
    };
    pares_correr("grupo_vacio", recursos, objetos, nobj, pares, (int)(sizeof(pares) / sizeof(pares[0])));

    /* Los mismos grupos, sobre nada y con una esquina ya pintada, que obliga a las dos pasadas. */
    for (int i = 0; i < VECES; i++) {
        poner(&vacio, "q 1 0 0 1 0.%02d 0 cm /V Do Q\n", i);
        poner(&pintado, "q 1 0 0 1 0.%02d 0 cm /P Do Q\n", i);
    }
    const double p = cpu(recursos, objetos, nobj, pintado.b), v = cpu(recursos, objetos, nobj, vacio.b);
    fprintf(stderr, "sobre un fondo pintado, %.2f s de CPU; sobre nada, %.2f\n", p, v);
    COMPROBAR(v < 0.8 * p + 0.05, "%.2f s de CPU sobre nada y %.2f sobre un fondo pintado", v, p);
    free(caro.b);
    free(vacio.b);
    free(pintado.b);
    return fallos != 0;
}
