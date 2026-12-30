/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de que el dibujo no depende del número de hilos (Kripta Studios). Con dos o más, la página espera en el lienzo diferido
 * (kripta_lienzo.inc); con uno, se pinta según llega. Las rayas que se tocan dentro de un formulario se juntan igual aunque la
 * primera vacíe su lienzo, y el fondo que no llega al borde derecho mezcla su última columna con las mismas cuentas. Un formulario
 * puesto varias veces en su sitio lleva los bordes de sus recortes aunque se apunte en el lienzo. Una página que agota el presupuesto
 * de sus grupos sale igual otra vez, con lo que ya se guardó. Unas rectas que se tocan sobre el papel se componen con las mismas
 * cuentas, y el grupo de una máscara suave no toma de la caché la textura de otra página. Sale con 0 si todo sale igual. */
#include "prueba.h"
#include <math.h>

enum { W = 696, H = 564, BYTES = W * H * 4 };

static void comprobar_caja(const char *que, const char *pagina, const char *forma, const char *caja) {
    static uint8_t uno[BYTES], varios[BYTES];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>", W, H);
    pdf_contenido(&p, pagina);
    pdf_flujo(&p, forma, strlen(forma), "/Type /XObject /Subtype /Form /BBox [%s]", caja);
    pdf_acabar(&p);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, 1, uno);
        dibujar(d, 0, W, H, hilos, varios);
        bp_close(d);
        int n = 0, peor = 0;
        for (int i = 0; i < BYTES; i++) {
            const int e = abs((int)uno[i] - (int)varios[i]);
            n += e > 0;
            if (e > peor) peor = e;
        }
        COMPROBAR(n == 0, "%s, con 1 hilo y con %d: %d bytes distintos, el peor por %d", que, hilos, n, peor);
    }
    pdf_liberar(&p);
}

static void comprobar(const char *que, const char *pagina, const char *forma) {
    comprobar_caja(que, pagina, forma, "-5 -5 701 569");
}

/* Grupos knockout dentro de otros formularios, con más copias de las que caben en el presupuesto de la página: las últimas se
 * componen con su textura, que no puede servir la vez siguiente para las que sí caben. */
static void comprobar_presupuesto(void) {
    enum { ANCHO = 588, ALTO = 528, N = ANCHO * ALTO * 4 };
    static uint8_t una[N], otra[N];
    static const char grupo[] = "/Type /XObject /Subtype /Form /BBox [%s] /Group << /S /Transparency /I true /K true >> /Resources << /XObject << /X 5 0 R >> >>";
    static const char dentro[] =
        "q 1 0 0 1 1 8 cm /X Do Q q -.91924 -.91924 -.91924 .91924 0 16.18 cm /X Do Q q 1 0 0 1 8 3 cm /X Do Q q 1 0 0 1 7 3 cm /X Do Q "
        "q .5 0 0 .5 55 49.609 cm /X Do Q q 0 1 -1 0 0 16.5 cm /X Do Q q -1 0 0 -1 8 22.08 cm /X Do Q q 1.3 0 0 1.3 0 0 cm /X Do Q "
        "q 1 0 0 1 6 0 cm /X Do Q q 0 -1 -1 0 7.584 0 cm /X Do Q";
    static const char fuera[] = "q 1 0 0 1 5 3 cm /X Do Q q 0 1 -1 0 0 0 cm /X Do Q q 1.14086 .62325 -.62325 1.14086 0 0 cm /X Do Q "
                                "q 0 1 -1 0 0 41.338 cm /X Do Q q 1 0 0 1 3 2 cm /X Do Q";
    static const char caja[] = ".8 1 .25 rg -5 -5 69.7 69.4 re f";
    static const char raya[] = "45.22 291.68 m S 69.22 291.68 m S 99.22 291.68 m S 102.22 291.68 m S 105.22 291.68 m S 108.22 291.68 m S "
                               "111.22 291.68 m S 45.22 291.68 m S 48.22 291.68 m S";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 528 588] /Contents 4 0 R /Resources << /XObject << /G 8 0 R /F 7 0 R >> >> >>");
    pdf_contenido(&p, "q 1 0 0 1 0 8 cm /G Do Q q 1.14086 .62325 -.62325 1.14086 16 55 cm /F Do Q q 0 -.9 -.9 0 0 47.051 cm /F Do Q "
                      "q 0 1.3 -1.3 0 0 6.878 cm /F Do Q q .70711 .70711 -.70711 .70711 0 7.25 cm /F Do Q q 1 0 0 1 22.458 0 cm /F Do Q "
                      "q 1.3 0 0 1.3 .107 4 cm /F Do Q q 0 1 -1 0 10.5 0 cm /F Do Q");
    pdf_flujo(&p, caja, strlen(caja), "/Type /XObject /Subtype /Form /BBox [-5 -5 65 65]");
    pdf_flujo(&p, dentro, strlen(dentro), grupo, "0 0 60 60");
    pdf_flujo(&p, fuera, strlen(fuera), "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << /XObject << /X 6 0 R >> >>");
    pdf_flujo(&p, raya, strlen(raya), grupo, "-15 -15 279 309");
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, ANCHO, ALTO, 1, una);
        dibujar(d, 0, ANCHO, ALTO, hilos, otra);
        bp_close(d);
        int n = 0;
        for (int i = 0; i < N; i++) n += una[i] != otra[i];
        COMPROBAR(n == 0, "página que agota el presupuesto de grupos, otra vez con %d hilos: %d bytes distintos", hilos, n);
    }
    pdf_liberar(&p);
}

/* Rectas que se tocan, de lado a lado de la página y con guiones más finos que un píxel: su tono, sobre el papel opaco. */
static void comprobar_tramas(void) {
    static const struct { const char *tinta; int guion, sube; } caso[] = { /* de 400 al azar, los que redondeaban de otra forma */
        {"0.489 0.289 0.067", 39, 922}, {"0.927 0.792 0.454", 31, 862}, {"0.620 0.028 0.750", 29, 628}};
    for (int k = 0; k < 3; k++) {
        char t[4096], que[64];
        const double sube = caso[k].sube, paso = 8.4 * sqrt(1.0 + sube * sube / (2500.0 * 2500.0));
        int n = snprintf(t, sizeof(t), "%s RG 8.4 w [.0000%d .0000%d] 0 d ", caso[k].tinta, caso[k].guion, 100 - caso[k].guion);
        for (int i = 0; i < 70; i++)
            n += snprintf(t + n, sizeof(t) - (size_t)n, "-900 %.2f m 1600 %.2f l S ", -0.5 * sube + paso * i, 0.5 * sube + paso * i);
        snprintf(que, sizeof(que), "rectas que se tocan, de tinta %s", caso[k].tinta);
        comprobar(que, t, "");
    }
}

/* La segunda página pone como formulario el grupo G que la primera usa de máscara, en el mismo sitio. La primera sale igual recién
 * abierto el documento que después de la segunda. */
static void comprobar_mascara(void) {
#define GRUPO "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Group << /S /Transparency /I true /CS /DeviceRGB >> "
    static uint8_t antes[BYTES], despues[BYTES];
    static const char pagina[] = "q .5 .2 -.2 .5 150 20 cm /X Do Q q .45 .2 -.2 .45 150 20 cm /X Do Q";
    static const char con_mascara[] = "q .766 .643 -.643 .766 420 -120 cm /S gs 0 0 1000 1000 re f 0 0 1000 1000 re f Q";
    static const char como_formulario[] = "q .766 .643 -.643 .766 420 -120 cm /G Do Q";
    char franjas[8192];
    int n = 0;
    for (int i = 0; i < 100; i++) n += snprintf(franjas + n, sizeof(franjas) - (size_t)n, "%.5f g 0 %d 1000 10 re f ", 0.1 + 0.00713 * i, 10 * i);
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 5 0 R /Resources << /XObject << /X %d 0 R >> >> >>", W, H, 6 + i);
    pdf_contenido(&p, pagina);
    pdf_flujo(&p, con_mascara, strlen(con_mascara), GRUPO "/Resources << /ExtGState << /S << /SMask << /S /Luminosity /G 8 0 R >> >> >> >>");
    pdf_flujo(&p, como_formulario, strlen(como_formulario), GRUPO "/Resources << /XObject << /G 8 0 R >> >>");
    pdf_flujo(&p, franjas, (size_t)n, GRUPO);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, hilos, antes);
        bp_close(d);
        d = pdf_abrir(&p);
        dibujar(d, 1, W, H, hilos, despues);
        dibujar(d, 0, W, H, hilos, despues);
        bp_close(d);
        int distintos = 0;
        for (int i = 0; i < BYTES; i++) distintos += antes[i] != despues[i];
        COMPROBAR(distintos == 0, "máscara cuyo grupo ya se ha dibujado como formulario, con %d hilos: %d bytes distintos", hilos, distintos);
    }
    pdf_liberar(&p);
#undef GRUPO
}

int main(void) {
    static const char rayas[] = "3.3 w 82.321 535 m 282.321 535 l S 82.321 538 m 282.321 538 l S";
    static const char tres[] = "1 0 0 rg 0 0 50 50 re f 0 0 1 RG 3.3 w 100 435.3 m 100 535 l S 103 435.3 m 103 535 l S 106 435.3 m 106 535 l S";
    comprobar("dos rayas que se tocan en un formulario", "q 1 0 0 1 8 7 cm /F Do Q", rayas);
    comprobar("tres rayas tras un relleno en un formulario", "q 1 0 0 1 8 7 cm /F Do Q", tres);
    comprobar("dos rayas que se tocan en la página", rayas, "");
    static const char *const columna[] = { /* de 400 al azar, los que redondeaban de otra forma */
        "0.03 0.65 0.04 rg 0 0 695.300 564 re f", "0.32 0.20 0.09 rg 0 0 695.350 564 re f", "0.20 0.63 0.94 rg 0 0 695.390 564 re f",
        "0.96 0.60 0.27 rg 0 0 695.250 564 re f", "0.51 0.95 0.68 rg 0 0 695.310 564 re f"};
    for (int i = 0; i < 5; i++) comprobar(columna[i], columna[i], "");
    comprobar("un fondo CMYK que no llega al borde derecho", "0.5 1 0.5 0.5 k 0 0 695.7 564 re f", "");
    comprobar("un relleno con curvas sobre ese fondo", "0 0 695.7 564 re f 0.5 0.25 0.66 rg 0 0 m 0 564 696 564 696 0 c f", "");
    /* Un formulario del tamaño de la página, varias veces en su sitio y una movida: se compone con los bordes de sus recortes. */
    static const char copias[] = "q /F Do Q q 1 0 0 1 0 0 cm /F Do Q q 1 0 0 1 1 1 cm /F Do Q";
    comprobar_caja("copias de un formulario con un recorte curvo", copias, "2.2 103.6 m 2.2 112.3 222.2 312.3 422.2 103.6 c W n 0 0 696 563.4 re f*", "0 0 696 564");
    comprobar_caja("copias de un formulario con un recorte oblicuo", copias, "97.8 396.5 m 327.5 374 l 80.8 186.9 l W n .8 .1 .5 rg 0 0 696 563.4 re f*", "0 0 696 564");
    comprobar_caja("copias de un formulario sin recortes", copias, ".8 .1 .5 rg 97.8 396.5 m 327.5 374 l 80.8 186.9 l f", "0 0 696 564");
    comprobar_presupuesto();
    comprobar_tramas();
    comprobar_mascara();
    return resultado("hilos_iguales");
}
