/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los formularios grandes que van a la lista de dibujo (Kripta Studios; bp_ld_suelto_abrir, bp_ld_reabrir_formulario y
 * bp_ld_capturar_grupo): los que se dibujan en el acto, con recorte o con máscara suave, los que llegan con la lista cerrada, los que se
 * pintan a medias y los que casan bordes con los de fuera. La página pasa del millón de píxeles y sus ventanas no: cada ventana, que
 * va por la ruta de siempre, igual que ese trozo de la página. Y la página, igual con 1 y con varios hilos y al repetirla.
 * Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 1200, N = 3, VENTANA = LADO / N, TOPE = 1 };

#define CURVO "150 20 m 320 40 260 290 150 280 c 10 270 10 40 150 20 c W n "
/* Cada recorte curvo pinta sus filas con la lista a medias; pasados 64 (BP_LD_PARTES_MAX), el lienzo se vacía y la lista queda cerrada. */
#define PIEZA "q 9 9 m 9 99 99 99 99 9 c W n 9 9 90 90 re f Q "
#define ONCE PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA PIEZA
#define CIERRA ".8 .2 .1 rg " ONCE ONCE ONCE ONCE ONCE ONCE
#define ANTES "0 0 1 rg 5 5 290 30 re f 1 0 0 rg 10 268 250 25 re f "
#define DESPUES "0 .7 0 rg 25 25 250 15 re f 0 0 0 RG 2 w 5 150 m 295 160 l S .2 .2 1 rg 20 115 45 45 re f 0 0 300 12 re f"

/* Los formularios, casi todos de 300 x 300 puntos, 4 píxeles por punto: /P, texto, rellenos y trazos; /G, lo mismo en un grupo; /K, en uno
 * knockout; /B, con la /BBox girada; /H, que a la mitad pinta algo que no va a la lista; /E, que acaba con un recorte curvo sin quitar;
 * /I, una imagen girada; /D, que pinta /P recortado y /I; /V, vacío; /C, con un recorte curvo dentro; y /N1 a /N6, cada uno con el anterior
 * dentro de un recorte, curvo o recto. */
static const struct {
    const char *que, *pagina;
} casos[] = {
    {"en un recorte curvo", "q " CURVO "/P Do Q"},
    {"en un recorte oblicuo", "q 10 20 m 290 60 l 150 290 l W n /P Do Q"},
    {"en un recorte curvo, sobre un fondo", ".9 .8 .2 rg 0 0 300 180 re f q " CURVO "/P Do Q .1 .1 .1 rg 100 100 60 60 re f"},
    {"con mascara suave", "q /S gs /P Do Q"},
    {"con mascara suave y recorte curvo", ".9 .8 .2 rg 0 0 300 180 re f q " CURVO "/S gs /P Do Q"},
    {"con mascara suave, recorte, opacidad y mezcla", ".9 .8 .2 rg 0 0 300 180 re f q " CURVO "/S gs /A gs /M gs /G Do Q"},
    {"un grupo con opacidad en un recorte curvo", ".2 .8 .9 rg 0 90 300 180 re f q " CURVO "/A gs /G Do Q"},
    {"un grupo que funde en un recorte curvo", ".9 .8 .2 rg 0 0 300 180 re f q " CURVO "/M gs /G Do Q"},
    {"un grupo knockout en un recorte curvo", "q " CURVO "/A gs /K Do Q"},
    {"girado, en un recorte curvo", "q " CURVO ".94 .342 -.342 .94 60 -30 cm /P Do Q"},
    {"con la caja girada", "q " CURVO "/B Do Q /B Do"},
    {"con la lista cerrada", CIERRA "/P Do .2 .3 .8 rg 200 10 80 80 re f"},
    {"con la lista cerrada, con opacidad", CIERRA "q /A gs /G Do Q"},
    {"dos, con la lista cerrada", CIERRA "/P Do q 1 0 0 1 .3 .2 cm /G Do Q"},
    {"tres seguidos", "/G Do q /A gs 1 0 0 1 7.3 9.2 cm /G Do Q q /M gs .9 0 0 .9 3 4 cm /G Do Q"},
    {"pintado a medias", ".9 .8 .2 rg 0 0 300 180 re f /H Do"},
    {"pintado a medias, con opacidad", ".9 .8 .2 rg 0 0 300 180 re f q /A gs /H Do Q"},
    {"pintado a medias, en un recorte curvo", "q " CURVO "/A gs /H Do Q /H Do"},
    {"acaba con un recorte sin quitar", "/E Do .2 .3 .8 rg 200 10 80 80 re f"},
    {"acaba con un recorte sin quitar, en otro", "q " CURVO "/E Do .2 .3 .8 rg 200 10 80 80 re f Q /P Do"},
    {"una imagen girada, en un recorte", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n /I Do .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"una imagen girada, en un recorte y con la lista cerrada", CIERRA "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n /I Do .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"uno dentro de otro", "/D Do"},
    {"uno dentro de otro, en un recorte curvo", "q " CURVO "/D Do Q"},
    {"uno dentro de otro, con mascara y con la lista cerrada", CIERRA "q /S gs /A gs /D Do Q /D Do"},
    {"vacio", CIERRA "/V Do q " CURVO "/V Do Q q /S gs /V Do Q .2 .3 .8 rg 200 10 80 80 re f"},
    {"con otro recorte curvo dentro, y luego la pagina", ANTES "q " CURVO "/A gs /C Do Q " DESPUES},
    {"con otro recorte recto dentro, y luego la pagina", ANTES "q 20.4 20.3 260 255 re W n /A gs /C Do Q " DESPUES},
    {"mascara y otro recorte curvo dentro, y luego la pagina", ANTES "q /S gs /C Do Q " DESPUES},
    {"recortes curvos y rectos en siete niveles", ANTES "q " CURVO "/A gs /N6 Do Q " DESPUES},
    {"lo mismo, desde un recorte recto y con la lista cerrada", ANTES CIERRA "q 20.4 20.3 260 255 re W n /A gs /N5 Do Q " DESPUES},
    {"lo mismo, con mascara suave", ANTES "q " CURVO "/S gs /N4 Do Q " DESPUES},
    {"muchos", "q " CURVO "/P Do /G Do /H Do /E Do /P Do /G Do /H Do /E Do Q /D Do"},
};

static bp_doc *documento(pdf *p, const char *pagina) {
#define DIBUJO ".9 .2 .1 rg 6.3 5.2 m 256.7 9.2 l 253.1 245.8 l 9.3 240.8 l f 0 0 .4 rg BT /F 70 Tf 19 140 Td (Kripta) Tj ET 3 w 10 10 m 290 130 l S " \
    ".1 .6 .3 rg 122.512 176.053 150.11 93.12 re f "
    static const char dibujo[] = DIBUJO;
    static const char medias[] = DIBUJO "q /S gs .3 .2 .8 rg 30 110 200 20.3 re f Q .8 .8 .1 rg 100.2 90.7 150.3 60.1 re f";
    static const char abierto[] = DIBUJO "q 200 200 m 290 200 290 290 200 290 c 110 290 110 200 200 200 c W n .8 .8 .1 rg 100.2 90.7 190.3 190.1 re f 0 0 .5 rg 150 230 100 9.3 re f";
    static const char imagen[] = "q 160 40 -35 130 60 20 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI Q";
    static const char otro[] = "q 10 20 m 290 60 l 150 290 l W n /P Do Q q /A gs /I Do Q .1 .1 .1 rg 40.3 40.3 30 30 re f";
    static const char curvo[] = "1 .8 0 rg 0 0 300 300 re f q 150 60 m 260 60 260 250 150 250 c 40 250 40 60 150 60 c W n 0 .4 .8 rg 0 80 300 120 re f Q 1 0 1 rg 100 25 50 250 re f";
    static const char mascara[] = "1 g 30.3 30.2 m 231 33.2 l 228 240.6 l 33.3 236.6 l f .5 g 80.2 90.3 m 140.3 93.3 l 137 291.1 l 83.2 288.1 l f";
#define RECURSOS "/Resources << /Font << /F 5 0 R >> /XObject << /P 6 0 R /G 7 0 R /K 8 0 R /B 9 0 R /H 10 0 R /E 11 0 R /I 12 0 R /D 13 0 R /V 14 0 R /C 16 0 R" \
    " /N1 17 0 R /N2 18 0 R /N3 19 0 R /N4 20 0 R /N5 21 0 R /N6 22 0 R >>" \
    " /ExtGState << /A << /ca .6 >> /M << /BM /Multiply >> /S << /SMask << /Type /Mask /S /Luminosity /G 15 0 R >> >> >> >>"
#define FORMA(mas) "/Type /XObject /Subtype /Form /BBox [0 0 300 300] " mas " " RECURSOS
#define GRUPO(mas) "/Group << /S /Transparency " mas " >>"
    memset(p, 0, sizeof *p);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R " RECURSOS " >>");
    pdf_contenido(p, pagina);
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(p, dibujo, sizeof dibujo - 1, FORMA(""));
    pdf_flujo(p, dibujo, sizeof dibujo - 1, FORMA(GRUPO("")));
    pdf_flujo(p, dibujo, sizeof dibujo - 1, FORMA(GRUPO("/K true")));
    pdf_flujo(p, dibujo, sizeof dibujo - 1, "/Type /XObject /Subtype /Form /BBox [20 0 280 260] /Matrix [.97 .243 -.243 .97 30 -10] " RECURSOS);
    pdf_flujo(p, medias, sizeof medias - 1, FORMA(GRUPO("")));
    pdf_flujo(p, abierto, sizeof abierto - 1, FORMA(""));
    pdf_flujo(p, imagen, sizeof imagen - 1, FORMA(""));
    pdf_flujo(p, otro, sizeof otro - 1, FORMA(GRUPO("")));
    pdf_flujo(p, " ", 1, FORMA(GRUPO("")));
    pdf_flujo(p, mascara, sizeof mascara - 1, "/Type /XObject /Subtype /Form /BBox [0 0 280 280] " GRUPO("/CS /DeviceGray"));
    pdf_flujo(p, curvo, sizeof curvo - 1, FORMA(GRUPO("")));
    for (int k = 1; k <= 6; k++) {
        char dentro[400];
        const int n = snprintf(dentro, sizeof dentro, ".%d .5 .9 rg 0 %d 300 27 re f q %s/A gs /%s Do Q 0 0 1 rg %d 0 10 300 re f", k, 35 * k,
                               k % 2 ? CURVO : "10.5 10.5 275 280 re W n ", k == 1 ? "C" : (const char[3]){'N', (char)('0' + k - 1), 0}, 25 * k);
        pdf_flujo(p, dentro, (size_t)n, FORMA(GRUPO("")));
    }
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* Los píxeles de la ventana (x0, y0) que pasan de TOPE niveles contra ese trozo de la página, y el peor. */
static int ventana(bp_doc *d, const uint8_t *pagina, int x0, int y0, int hilos, int *peor) {
    static uint8_t px[VENTANA * VENTANA * 4];
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)x0 / LADO, o.vx1 = (double)(x0 + VENTANA) / LADO;
    o.vy0 = (double)y0 / LADO, o.vy1 = (double)(y0 + VENTANA) / LADO;
    COMPROBAR(bp_render_page(d, 0, VENTANA, VENTANA, &o, px) == 0, "bp_render_page de una ventana");
    int malos = 0;
    for (int y = 0; y < VENTANA; y++) {
        for (int x = 0; x < VENTANA; x++) {
            int m = 0;
            for (int c = 0; c < 3; c++) {
                const int e = abs((int)px[4 * (y * VENTANA + x) + c] - (int)pagina[4 * ((y + y0) * LADO + x + x0) + c]);
                if (e > m) m = e;
            }
            if (m > *peor) *peor = m;
            malos += m > TOPE;
        }
    }
    return malos;
}

int main(void) {
    static uint8_t pagina[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        pdf p;
        bp_doc *d = documento(&p, casos[i].pagina);
        dibujar(d, 0, LADO, LADO, 1, pagina);
        for (int k = 0; k < 3; k++) {
            dibujar(d, 0, LADO, LADO, k == 0 ? 4 : k == 1 ? 8 : 1, otra);
            COMPROBAR(memcmp(otra, pagina, sizeof otra) == 0, "%s: la pagina cambia con los hilos o al repetirla (%d)", casos[i].que, k);
        }
        bp_close(d);
        d = pdf_abrir(&p); /* sin nada guardado de la página entera */
        int malos = 0, peor = 0;
        for (int k = 0; k < N * N; k++) malos += ventana(d, pagina, k % N * VENTANA, k / N * VENTANA, k & 1 ? 4 : 1, &peor);
        COMPROBAR(malos == 0, "%s: %d pixeles de las ventanas no son los de la pagina, hasta %d niveles", casos[i].que, malos, peor);
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("formulario_suelto");
}
