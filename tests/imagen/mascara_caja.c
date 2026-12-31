/* SPDX-License-Identifier: AGPL-3.0-only */
/* Máscaras suaves de las que solo se miran unas filas (Kripta Studios; bp_utiles, en bp_internal.h).
 *  1. La luminancia calculada para una caja estrecha es, en ella, la de la superficie entera, bit a bit: degradados, mallas, figuras, imágenes,
 *     recortes derechos y girados, formularios dentro, /TR y /Alpha; con /BC, a un redondeo.
 *  2. Al pintar su formulario no se toca ninguna fila que no cuente, salvo las de su misma franja: ni el degradado, ni el recorte a la /BBox,
 *     ni al componerlo. En las que cuentan sale lo mismo.
 *  3. En páginas enteras, con 2, 4 y 8 hilos, los bytes de 1. */
#include "prueba.h"
#include "contenido/bp_render.c"

enum { PW = 700, PH = 1100, ANCHO = 1000, ALTO = 1400, Y0 = 501, Y1 = 543, PRIMERA = 13 }; /* más de 1 << 20 píxeles: los formularios, por franjas */

static const char *const contenidos[] = {
    "/S0 sh", "q .9 .2 -.2 .9 40 0 cm /S0 sh Q", "/S1 sh", "/S2 sh", "/S3 sh /T gs /S1 sh", ".7 g 20 30 500 700 re f .2 g 60 90 m 600 300 l 80 900 l h f",
    "q 50 60 500 900 re W n /S0 sh Q", "q 300 20 m 620 500 l 300 1000 l 30 480 l h W n /S0 sh Q .5 g 10 380 90 200 re f", "q 640 0 0 1000 20 40 cm /I Do Q",
    "/F Do", "q .8 .1 -.1 .8 60 60 cm /F Do Q", "/T gs /F Do /S1 sh", "q 300 20 m 620 500 l 300 1000 l 30 480 l h W n 640 0 0 1000 20 40 cm /I Do Q",
};
enum { N = sizeof(contenidos) / sizeof(contenidos[0]) };

static pdf hacer(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    texto k = {0};
    for (int i = 0; i < N; i++) poner(&k, "%d 0 R ", PRIMERA + 4 * i);
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s] >>", (int)N, k.b);
    free(k.b);
    const char *fun = "/Function << /FunctionType 2 /Domain [0 1] /C0 [.1] /C1 [.95] /N 1.4 >> /ColorSpace /DeviceGray";
    pdf_objeto(&p, "<< /ShadingType 2 /Coords [0 100 0 900] /Extend [true true] %s >>", fun);
    pdf_objeto(&p, "<< /ShadingType 3 /Coords [350 550 20 380 600 600] /Extend [false true] %s >>", fun);
    const char malla[] = "00 1010 20 00 F020 C0 00 80F0 F0 00 0505 FF 00 FAFA 10 00 05FA 90>";
    pdf_flujo(&p, malla, strlen(malla), "/ShadingType 4 /ColorSpace /DeviceGray /BitsPerFlag 8 /BitsPerCoordinate 8 /BitsPerComponent 8 "
              "/Decode [0 700 0 1100 0 1] /Filter /ASCIIHexDecode");
    pdf_objeto(&p, "<< /ShadingType 2 /Coords [50 0 650 0] /BBox [80 90 640 1000] %s >>", fun); /* 6 */
    const char pixeles[] = "10 40 80 C0 FF 20 60 A0 E0 05 90 30>";
    pdf_flujo(&p, pixeles, strlen(pixeles), "/Type /XObject /Subtype /Image /Width 3 /Height 4 /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /ASCIIHexDecode");
    const char *recursos = "/Resources << /Shading << /S0 3 0 R /S1 4 0 R /S2 5 0 R /S3 6 0 R >> /XObject << /I 7 0 R >> /ExtGState << /T << /ca .6 >> >> >>";
    const char dentro[] = "/S0 sh .4 g 100 200 300 600 re f";
    pdf_flujo(&p, dentro, strlen(dentro), "/Type /XObject /Subtype /Form /BBox [15 -200 690 1300] /Group << /S /Transparency >> %s", recursos); /* 8 */
    for (int i = 9; i < PRIMERA; i++) pdf_objeto(&p, "null");
    for (int i = 0; i < N; i++) {
        const int pag = PRIMERA + 4 * i;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /ExtGState << /M << /SMask %d 0 R >> >> >> >>",
                   (int)PW, (int)PH, pag + 1, pag + 2);
        texto c = {0};
        poner(&c, ".9 .8 .4 rg 0 0 700 1100 re f /M gs .1 .2 .6 rg 40 %d 600 %d re f .7 0 0 rg 300 %d m 660 %d l 90 %d l h f", 80 * i, 40 + 5 * i, 60 * i,
              60 * i + 50, 60 * i + 90);
        pdf_contenido(&p, c.b);
        free(c.b);
        pdf_objeto(&p, "<< /Type /Mask /S /%s /G %d 0 R%s%s >>", i == 4 || i == 7 ? "Alpha" : "Luminosity", pag + 3, i % 6 == 5 ? " /BC [.3]" : "",
                   i % 7 == 2 ? " /TR << /FunctionType 2 /Domain [0 1] /C0 [.9] /C1 [.2] /N 1 >>" : "");
        pdf_flujo(&p, contenidos[i], strlen(contenidos[i]), "/Type /XObject /Subtype /Form /BBox [%s] /Group << /S /Transparency /CS /DeviceGray >> "
                  "/Resources << /Shading << /S0 3 0 R /S1 4 0 R /S2 5 0 R /S3 6 0 R >> /XObject << /I 7 0 R /F 8 0 R >> /ExtGState << /T << /ca .6 >> >> >>",
                  i % 3 == 0 ? "0 0 700 1100" : i % 3 == 1 ? "-30.3 -400 720 1500" : "12.5 40 690 980.7");
    }
    pdf_acabar(&p);
    return p;
}

/* Cuántas filas de s fuera de [y0, y1) tienen algo. */
static int fuera_de(const bp_surface *s, int y0, int y1) {
    int n = 0;
    for (int y = 0; y < s->h; y++) {
        bool algo = false;
        for (int i = 0; i < s->w * 4; i++) algo |= s->rgba[(size_t)y * (size_t)s->w * 4u + (size_t)i] != 0.0f;
        n += algo && (y < y0 || y >= y1);
    }
    return n;
}

int main(void) {
    pdf p = hacer();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int i = 0; i < N; i++) {
        dibujar(d, i, ANCHO, ALTO, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, ANCHO, ALTO, h, otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "página %d: con %d hilos no sale como con 1", i, h);
        }
    }

    const size_t npx = (size_t)ANCHO * (size_t)ALTO;
    const bp_mat ctm = {(double)ANCHO / PW, 0, 0, -(double)ALTO / PH, 0, ALTO};
    const int toda[4] = {0, 0, ANCHO, ALTO}, caja[4] = {33, Y0, 911, Y1};
    for (int i = 0; i < 2 * N; i++) {
        const int k = i / 2, hilos = i % 2 ? 4 : 1;
        bp_arena arena;
        bp_arena_init(&arena, 1u << 16);
        bp_func_cache fc;
        memset(&fc, 0, sizeof(fc));
        bp_surface s = {ANCHO, ALTO, (float *)calloc(npx, 4u * sizeof(float)), false, NULL, 0.0f}, t = s;
        t.rgba = (float *)calloc(npx, 4u * sizeof(float));
        if (!s.rgba || !t.rgba) return 2;
        bp_bg1_lienzo pagina; /* con él, los formularios de dentro van por franjas, como en una página */
        memset(&pagina, 0, sizeof(pagina));
        pagina.pagina = &pagina;
        pagina.surf = &s;
        pagina.num_threads = hilos;
        bp_bg1_pagina = &pagina;
        const bp_val *mascara = bp_load_obj(d, &arena, PRIMERA + 4 * k + 2), *g = bp_load_obj(d, &arena, PRIMERA + 4 * k + 3);

        float *a = bp_render_smask_lum_g(d, &arena, &fc, mascara, g, NULL, ctm, NULL, &s, toda, hilos, 1);
        float *b = bp_render_smask_lum_g(d, &arena, &fc, mascara, g, NULL, ctm, NULL, &s, caja, hilos, 1);
        COMPROBAR(a && b, "máscara %d: no se calcula", k);
        COMPROBAR(!bp_utiles.rgba, "máscara %d: queda puesto lo que cuenta", k);
        const bool con_fondo = k % 6 == 5; /* con /BC no se acota nada, y clang puede redondear distinto la caja y la entera */
        int mal = 0, distintos = 0;
        for (int y = Y0; a && b && y < Y1; y++) {
            const size_t f = (size_t)y * ANCHO;
            int lejos = !con_fondo && memcmp(a + f + caja[0], b + f + caja[0], (size_t)(caja[2] - caja[0]) * sizeof(float)) != 0;
            for (int x = caja[0]; x < caja[2]; x++) lejos |= !(fabsf(a[f + (size_t)x] - b[f + (size_t)x]) <= 1.2e-7f);
            mal += lejos;
            for (int x = caja[0]; x < caja[2]; x++) distintos += a[f + (size_t)x] != a[(size_t)Y0 * ANCHO + (size_t)caja[0]];
        }
        COMPROBAR(mal == 0, "máscara %d, %d hilos: %d filas no salen como en la entera", k, hilos, mal);
        COMPROBAR(distintos > 0, "máscara %d: es lisa y no prueba nada", k);
        free(a);
        free(b);

        bp_render_form_xobject_ex(d, &arena, g, NULL, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &s, hilos, 1, false);
        bp_utiles = (bp_filas_utiles){t.rgba, ANCHO, ALTO, Y0, Y1};
        bp_render_form_xobject_ex(d, &arena, g, NULL, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &t, hilos, 1, false);
        COMPROBAR(bp_utiles.rgba == t.rgba && bp_utiles.y0 == Y0 && bp_utiles.y1 == Y1, "formulario %d: no deja lo que cuenta como estaba", k);
        bp_utiles = (bp_filas_utiles){NULL, 0, 0, 0, 0};
        COMPROBAR(memcmp(s.rgba + (size_t)Y0 * ANCHO * 4u, t.rgba + (size_t)Y0 * ANCHO * 4u, (size_t)(Y1 - Y0) * ANCHO * 4u * sizeof(float)) == 0,
                  "formulario %d, %d hilos: las filas que cuentan no salen igual", k, hilos);
        const int sobran = fuera_de(&t, Y0 / KRIPTA_BG1_FILAS * KRIPTA_BG1_FILAS, (Y1 + KRIPTA_BG1_FILAS - 1) / KRIPTA_BG1_FILAS * KRIPTA_BG1_FILAS);
        COMPROBAR(sobran == 0, "formulario %d, %d hilos: pinta %d filas que no cuentan", k, hilos, sobran);
        COMPROBAR(fuera_de(&s, Y0, Y1) > 100, "formulario %d: entero, tampoco pinta fuera", k);
        memset(s.rgba, 0, npx * 4u * sizeof(float));
        memset(t.rgba, 0, npx * 4u * sizeof(float));
        const bp_val *degradado = bp_load_obj(d, &arena, 3 + k % 2);
        bp_render_shading_type2_3(d, &arena, degradado, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &s, hilos);
        bp_utiles = (bp_filas_utiles){t.rgba, ANCHO, ALTO, Y0, Y1};
        bp_render_shading_type2_3(d, &arena, degradado, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &t, hilos);
        bp_utiles = (bp_filas_utiles){NULL, 0, 0, 0, 0};
        COMPROBAR(fuera_de(&t, Y0, Y1) == 0 && fuera_de(&s, Y0, Y1) > 100, "degradado %d: pinta filas que no cuentan", 3 + k % 2);
        COMPROBAR(memcmp(s.rgba + (size_t)Y0 * ANCHO * 4u, t.rgba + (size_t)Y0 * ANCHO * 4u, (size_t)(Y1 - Y0) * ANCHO * 4u * sizeof(float)) == 0,
                  "degradado %d, %d hilos: las filas que cuentan no salen igual", 3 + k % 2, hilos);
        bp_bg1_pagina = NULL;
        bp_func_cache_destroy(&fc);
        bp_arena_free(&arena);
        free(s.rgba);
        free(t.rgba);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mascara_caja");
}
