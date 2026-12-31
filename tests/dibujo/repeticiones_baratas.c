/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que se repite miles de veces sin pintar casi nada no puede costar cada vez la página entera (Kripta Studios): formularios del
 * tamaño de la página vacíos o con un punto, y funciones con miles de salidas de las que se usa una. */
#include <time.h>

#include "bp_internal.h"
#include "prueba.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANEADA 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANEADA 1
#endif
#endif
#ifndef SANEADA
#define SANEADA 0
#endif

enum { LADO = 1000, TOPE = 15 }; /* segundos de CPU: ahora, un par, y hasta 11 con la máquina muy cargada; antes, de 28 a 210 */

static double cpu(void) { return (double)clock() / CLOCKS_PER_SEC; }

static void ver(const char *nombre, const char *uso, int veces, const char *recursos, const char *dic, const char *datos, const char *lista) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    texto con = {0};
    poner(&con, "1 0 0 rg 50 50 50 50 re f 0 g 0 0 1 1 re W n\n");
    for (int i = 0; i < (SANEADA ? veces / 50 : veces); i++) poner(&con, "%s", uso);
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << %s >> >>", recursos);
    pdf_contenido(&p, con.b);
    if (datos) pdf_flujo(&p, datos, strlen(datos), "%s", dic);
    else pdf_objeto(&p, "%s", dic);
    if (lista) pdf_objeto(&p, "<< /FunctionType 2 /Domain [0 1] /C0 [0 %s] /C1 [1 %s] /N 1 >>", lista, lista);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const double t = cpu();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double s = cpu() - t;
    COMPROBAR(SANEADA || s <= TOPE, "%s: %.1f s de CPU (tope %d)", nombre, s, TOPE);
    static const uint8_t rojo[3] = {255, 0, 0};
    comprobar_punto(px, LADO, 0, 750, 750, rojo, 0);
    bp_close(d);
    pdf_liberar(&p);
    free(con.b);
}

/* Componer solo donde llega la caja pintada de una textura (bp_textura_caja) da lo mismo, bit a bit, que componerla toda, y de una máscara
 * no se mira ninguna fila de fuera. */
static void misma_caja(void) {
    enum { W = 90, H = 70, D = 120 };
    static uint8_t *tex;
    static float a[D * D * 4], b[D * D * 4], toda[D * D], justa[D * D];
    uint32_t s = 7;
    tex = (uint8_t *)malloc(bp_tex_bytes(W, H));
    if (!tex) exit(2);
#define AZAR() ((s = s * 1664525u + 1013904223u) >> 8)
#define EN(m, n) ((m) + ((n) - (m)) * (AZAR() % 10001) / 10000.0)
    for (int caso = 0; caso < 3200; caso++) {
        memset(tex, 0, bp_tex_bytes(W, H));
        const int x0 = (int)(AZAR() % W), x1 = x0 + 1 + (int)(AZAR() % (unsigned)(W - x0));
        const int y0 = (int)(AZAR() % H), y1 = y0 + 1 + (int)(AZAR() % (unsigned)(H - y0)), pintada[4] = {x0, y0, x1, y1};
        for (int i = y0 * W; i < y1 * W; i++) {
            if (i % W < x0 || i % W >= x1) continue;
            tex[4 * i + 3] = (uint8_t)(AZAR() % 3 ? 255 : AZAR() % 256);
            for (int k = 0; k < 3; k++) tex[4 * i + k] = (uint8_t)(AZAR() % (tex[4 * i + 3] + 1u));
        }
        if (bp_tex_con_piramide(W, H)) bp_tex_piramide(tex, W, H);
        for (int i = 0; i < D * D * 4; i++) a[i] = b[i] = i % 4 == 3 ? 1.0f : (float)EN(0.0, 1.0);
        const double giro = caso % 4 ? EN(-3.2, 3.2) : caso % 8 ? 0.0 : 1.5707963267948966;
        double ex = caso % 3 ? EN(0.05, 3.0) : 1.0, ey = caso % 3 ? EN(0.05, 3.0) : -1.0;
        const double px = EN(-20.0, 100.0), py = EN(-20.0, 100.0);
        /* desde el 400, dentro de otra textura, que reduce, y muy aplastada en un eje */
        float muestras = caso < 400 ? 0.0f : caso % 3 ? 4.0f : 1.5f;
        if (caso >= 400) *(caso % 2 ? &ex : &ey) *= pow(2.0, -EN(0.0, 7.0));
        bp_mat m = {ex * cos(giro), ex * sin(giro), -ey * sin(giro), ey * cos(giro), px, py};
        if (caso >= 1600) { /* y sin reducir, muy aplastada y sesgada: los píxeles del borde miran lejos (bp_tex_borde) */
            const double otro = EN(-3.2, 3.2), poco = pow(2.0, -EN(0.0, 11.0));
            muestras = caso % 2 ? 0.0f : 1.0f;
            m = (bp_mat){poco * cos(giro), poco * sin(giro), ey * cos(otro), ey * sin(otro), px, py};
        }
        const bp_surface t = {W, H, NULL, true, tex, 0.0f};
        bp_surface da = {D, D, a, false, NULL, muestras}, db = {D, D, b, false, NULL, muestras};
        const bp_blend_mode bm = caso % 5 == 0 ? BP_BM_MULTIPLY : caso % 5 == 1 ? BP_BM_LUMINOSITY : BP_BM_NORMAL;
        const bool con = caso % 7 < 3;
        int c[4];
        bp_textura_caja(m, pintada, D, D, c);
        for (int i = 0; con && i < D * D; i++) {
            toda[i] = (float)EN(0.0, 1.0);
            justa[i] = i / D >= c[1] && i / D < c[3] ? toda[i] : NAN;
        }
        bp_composite_surface_affine(&da, &t, m, con ? toda : NULL, 0.7f, bm, NULL, 1);
        bp_composite_surface_affine(&db, &t, m, con ? justa : NULL, 0.7f, bm, c, 1);
        COMPROBAR(memcmp(a, b, sizeof a) == 0, "caso %d: con la caja %d %d %d %d sale otra cosa", caso, x0, y0, x1, y1);
    }
    free(tex);
}

int main(void) {
#define FORMULARIO "/Type /XObject /Subtype /Form /Resources << >> "
#define X "/XObject << /X 5 0 R >>"
    ver("vacío", "/X Do\n", 20000, X, FORMULARIO "/BBox [0 0 200 200]", "", NULL);
    ver("sin /BBox", "/X Do\n", 20000, X, FORMULARIO, "", NULL);
    ver("con un punto", "/X Do\n", 20000, X, FORMULARIO "/BBox [0 0 200 200]", "0 0 1 1 re f", NULL);
    ver("del tamaño de la página", "/X Do\n", 20000, X, FORMULARIO "/BBox [0 0 100 100]", "0 0 1 1 re f", NULL);
    texto lista = {0};
    for (int i = 0; i < 8000; i++) poner(&lista, "0 ");
    ver("función con 8.000 salidas", "/S sh\n", 10000, "/Shading << /S 5 0 R >>",
        "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 1 1] /Function 6 0 R >>", NULL, lista.b);
    free(lista.b);
    misma_caja();
    return resultado("repeticiones_baratas");
}
