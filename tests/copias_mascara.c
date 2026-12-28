/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un formulario con recortes y máscaras suaves, unas dentro de otras, que sale varias veces igual dentro de la textura
 * de otro (Kripta Studios): se dibuja una vez, gasta en máscaras lo mismo que dibujado cada vez, y sale igual que si cada copia fuera
 * otro formulario. */
#include <time.h>

#include "pares.h"

#define COPIAS 8
#define GRUPO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true /CS /DeviceRGB >> "
#define PONE(n, g) "/ExtGState << /" n " << /SMask << /Type /Mask /S /Luminosity /G " g " 0 R >> >> >> "
#define LOSA "10.3 10.6 80 60 re W n /M gs /S sh"
#define SOMBRA "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 40] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /C0 [0.9 0.3 0.1] /C1 [0.1 0.4 0.8] /N 1 >> >> >> "
#define TAPADA "8 9 m 88 14 l 82 88 l 9 80 l h W n q /M gs 0.9 0.2 0.1 rg 0 0 100 100 re f Q "
#define LLENA "q /Pattern cs /P scn 0 0 100 100 re f Q "
#define LETRAS(c, r) "/F << /Type /Font /Subtype /Type3 /FontBBox [0 0 100 100] /FontMatrix [0.01 0 0 0.01 0 0] /FirstChar 97 /LastChar 97 /Widths [0] " \
    "/Encoding << /Type /Encoding /Differences [97 /a] >> /CharProcs << /a " c " 0 R >> /Resources << " r " >> >> "

static double cpu(const char *que, const par *p, const char *recursos, const par_objeto *objetos, int nobj) {
    const clock_t t0 = clock();
    pares_correr(que, recursos, objetos, nobj, p, 1);
    return (double)(clock() - t0) / CLOCKS_PER_SEC;
}

int main(void) {
    texto cara = {0}, una = {0}, otras = {0}, nombres = {0}, recursos = {0}, muchas_a = {0}, muchas_b = {0};
    texto con_letras = {0}, repetida = {0}, distintas = {0}, r_distintas = {0};
    for (int i = 0; i < 6; i++) poner(&cara, "q 1 0 0 1 %d %d cm /D gs 0.%d g 5 5 60 60 re f Q\n", i * 5, i * 4, 3 + i);
    for (int i = 0; i < COPIAS; i++) {
        poner(&una, "/L Do\n");
        poner(&otras, "/L%d Do\n", i);
        poner(&nombres, "/L%d %d 0 R ", i, 8 + i);
    }
    poner(&una, "0.2 0.7 0.3 rg 70 10 20 20 re f");
    poner(&otras, "0.2 0.7 0.3 rg 70 10 20 20 re f");
    char r_una[256], r_otras[512];
    snprintf(r_una, sizeof(r_una), GRUPO "/Resources << /XObject << /L 5 0 R >> >>");
    snprintf(r_otras, sizeof(r_otras), GRUPO "/Resources << /XObject << %s>> >>", nombres.b);
    par_objeto objetos[36 + COPIAS] = {
        {GRUPO, "0.8 g 0 0 100 50 re f 0.4 g 0 50 100 50 re f"}, /* 3: la de más adentro */
        {GRUPO "/Resources << " PONE("D", "3") ">>", cara.b}, /* 4: con seis dentro */
        {GRUPO "/Resources << " SOMBRA PONE("M", "4") ">>", LOSA}, /* 5 */
        {r_una, una.b}, /* 6: la misma, ocho veces */
        {r_otras, otras.b}, /* 7: ocho iguales */
    };
    int nobj = 5;
    for (int i = 0; i < COPIAS; i++) objetos[nobj++] = (par_objeto){GRUPO "/Resources << " SOMBRA PONE("M", "4") ">>", LOSA}; /* 8 a 15 */
    /* Muchas, de una en una: sobre la página cada máscara deja sitio a las de dentro; dentro de otra máscara no, y no caben todas. */
    for (int i = 0; i < 60; i++) {
        poner(&muchas_a, "q 0.4%02d 0 0 0.4%02d %d %d cm /A Do Q\n", i, i, i % 10 * 5, i / 10 * 9);
        poner(&muchas_b, "q 0.4%02d 0 0 0.4%02d %d %d cm /B Do Q\n", i, i, i % 10 * 5, i / 10 * 9);
    }
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /A 6 0 R >> >>", muchas_a.b}; /* 16 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /B 7 0 R >> >>", muchas_b.b}; /* 17 */
    /* La misma dentro y fuera de otra máscara, que dibujada en una de las dos no puede costar lo mismo en la otra; y a otro tamaño. */
#define MIXTA(a, b, c, d) "/" a " Do q /Z gs 0.5 g 0 0 100 100 re f Q /" b " Do q 0.5 0 0 0.5 30 30 cm /" c " Do Q q 0.5 0 0 0.5 10 40 cm /" d " Do Q"
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /L 5 0 R >> >>", "0.2 g 0 0 100 100 re f /L Do"}; /* 18 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /L 9 0 R >> >>", "0.2 g 0 0 100 100 re f /L Do"}; /* 19 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /L 5 0 R >> " PONE("Z", "18") ">>", MIXTA("L", "L", "L", "L")}; /* 20 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << /XObject << /P 8 0 R /Q 10 0 R /R 11 0 R /T 12 0 R >> " PONE("Z", "19") ">>", MIXTA("P", "Q", "R", "T")}; /* 21 */
    /* La misma dentro de un mosaico, que a sí mismo no se pinta, y luego fuera. */
#define LISA(l) "/XObject << /L " l " 0 R >> "
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " PONE("M", "4") "/Pattern << /P 24 0 R >> >>", TAPADA LLENA}; /* 22 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " PONE("M", "4") "/Pattern << /P 24 0 R >> >>", TAPADA LLENA}; /* 23 */
    objetos[nobj++] = (par_objeto){"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 /Resources << " LISA("22") ">>",
                                   "0 0.6 0.9 rg 0 0 50 100 re f /L Do"}; /* 24 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " LISA("22") ">>", "/L Do 0.2 g 0 92 6 6 re f"}; /* 25 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " LISA("23") ">>", "/L Do 0.2 g 0 92 6 6 re f"}; /* 26 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " LISA("25") "/Pattern << /P 24 0 R >> >>", "0.95 g 0 0 100 100 re f " LLENA "/L Do"}; /* 27 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " LISA("26") "/Pattern << /P 24 0 R >> >>", "0.95 g 0 0 100 100 re f " LLENA "/L Do"}; /* 28 */
    /* Con letras y dentro de una letra: las de dentro tienen un cupo, y no llega para todas las copias. */
    poner(&con_letras, TAPADA "0 0.5 0.9 rg BT /F 100 Tf ");
    for (int i = 0; i < 700; i++) poner(&con_letras, "1 0 0 1 %d %d Tm (a) Tj ", i % 30 * 3, i / 30 * 3);
    poner(&con_letras, "ET");
    for (int i = 0; i <= COPIAS; i++) {
        objetos[nobj++] = (par_objeto){GRUPO "/Resources << " PONE("M", "4") "/Font << " LETRAS("38", "") ">> >>", con_letras.b}; /* 29 a 37 */
        poner(&repetida, "0.9 1 0.9 rg 0 0 90 90 re f /L Do ");
        poner(&distintas, "0.9 1 0.9 rg 0 0 90 90 re f /L%d Do ", i);
        poner(&r_distintas, "%s/L%d %d 0 R ", i ? "" : GRUPO "/Resources << /XObject << ", i, 29 + i);
    }
    poner(&r_distintas, ">> >>");
    objetos[nobj++] = (par_objeto){"", "100 0 d0 0 0 2 2 re f"}; /* 38 */
    objetos[nobj++] = (par_objeto){GRUPO "/Resources << " LISA("29") ">>", repetida.b}; /* 39 */
    objetos[nobj++] = (par_objeto){r_distintas.b, distintas.b}; /* 40 */
    objetos[nobj++] = (par_objeto){"", "100 0 d0 /L Do"}; /* 41 */
    objetos[nobj++] = (par_objeto){"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Font << " LETRAS("41", LISA("39")) ">> >>", "BT /F 100 Tf (a) Tj ET"}; /* 42 */
    objetos[nobj++] = (par_objeto){"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Font << " LETRAS("41", LISA("40")) ">> >>", "BT /F 100 Tf (a) Tj ET"}; /* 43 */
    poner(&recursos, "/ExtGState << /H << /ca 0.8 >> /MA << /SMask << /Type /Mask /S /Luminosity /G 16 0 R >> >> /MB << /SMask << /Type /Mask /S /Luminosity /G 17 0 R >> >> >> /XObject << /A 6 0 R /B 7 0 R /C 20 0 R /E 21 0 R /PA 27 0 R /PB 28 0 R /TA 42 0 R /TB 43 0 R >>");
    const par pares[] = {
        {"ocho veces", "q 0.31 0 0 0.31 8 9 cm /A Do Q", "q 0.31 0 0 0.31 8 9 cm /B Do Q", 600, 0},
        {"girado", "q 0.3 0.1 -0.1 0.3 30 9 cm /H gs /A Do Q", "q 0.3 0.1 -0.1 0.3 30 9 cm /H gs /B Do Q", 600, 0},
        {"dos tamaños", "q 0.31 0 0 0.31 8 9 cm /A Do Q q 0.2 0 0 0.22 50 9 cm /A Do Q", "q 0.31 0 0 0.31 8 9 cm /B Do Q q 0.2 0 0 0.22 50 9 cm /B Do Q", 600, 0},
        {"dentro y fuera de otra", "q 0.6 0 0 0.6 8 9 cm /C Do Q", "q 0.6 0 0 0.6 8 9 cm /E Do Q", 600, 0},
        {"muchas", muchas_a.b, muchas_b.b, 600, 0},
        {"muchas dentro de una máscara", "/MA gs 0 g 0 0 100 100 re f", "/MB gs 0 g 0 0 100 100 re f", 600, 0},
        {"y otra después", "/MA gs 0 g 0 0 100 50 re f /MA gs 0.5 g 0 50 100 50 re f /A Do", "/MB gs 0 g 0 0 100 50 re f /MB gs 0.5 g 0 50 100 50 re f /B Do", 600, 0},
        {"dentro y fuera de un mosaico", "q 0.8 0 0 0.8 9 7 cm /PA Do Q", "q 0.8 0 0 0.8 9 7 cm /PB Do Q", 400, 0},
        {"letras dentro de una letra", "q 0.8 0 0 0.8 9 7 cm /TA Do Q", "q 0.8 0 0 0.8 9 7 cm /TB Do Q", 400, 0},
    };
    pares_correr("copias_mascara", recursos.b, objetos, nobj, pares, (int)(sizeof(pares) / sizeof(pares[0])));

    const par a = {"la misma", muchas_a.b, muchas_a.b, 600, 0}, b = {"otras", muchas_b.b, muchas_b.b, 600, 0};
    const double ta = cpu("copias_mascara, la misma", &a, recursos.b, objetos, nobj), tb = cpu("copias_mascara, otras", &b, recursos.b, objetos, nobj);
    fprintf(stderr, "la misma ocho veces, %.2f s de CPU; ocho iguales, %.2f\n", ta, tb);
    COMPROBAR(ta < 0.5 * tb + 0.05, "%.2f s de CPU con la misma y %.2f con ocho iguales", ta, tb);
    free(cara.b);
    free(una.b);
    free(otras.b);
    free(nombres.b);
    free(recursos.b);
    free(muchas_a.b);
    free(muchas_b.b);
    free(con_letras.b);
    free(repetida.b);
    free(distintas.b);
    free(r_distintas.b);
    return fallos != 0;
}
