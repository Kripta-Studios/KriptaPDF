/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la sombra de un programa de maquetación (Kripta Studios; ISO 32000-1, 11.6.5.3): blanco pintado sobre negro bajo una máscara
 * suave cuyo grupo es solo una foto gris se ve como la foto puesta en la página. Con más muestras que píxeles, cada píxel es el promedio
 * de su caja: el grupo no puede pasar por una textura que lo promedie de otra forma. */
#include "pares.h"

#define LADO 400 /* muestras de la foto; en 180 píxeles, 2,2 por píxel */
#define FOTO "/XObject << /I 3 0 R >> /ExtGState << /E << /SMask /None /ca 1 >> >>"
#define GRUPO "/Type /XObject /Subtype /Form /Group << /S /Transparency /I true /K false /CS /DeviceGray >> /Resources << " FOTO " >> /BBox "
#define LISO "/Type /XObject /Subtype /Form /Group << /S /Transparency /CS /DeviceGray >> /Resources << /XObject << /J 7 0 R >> >> /BBox "
#define MASCARA(g, resto) "/SMask << /Type /Mask /S /Luminosity /G " g " 0 R " resto " >>"
#define NEGRO "0 g 0 0 100 100 re f "
#define BLANCO "1 g 0 0 100 100 re f "

#define TODO "1 g -200 -200 400 400 re f"
#define MARCO "20.1875 20.1875 60 59.9375 re f "

/* Las ventanas que empiezan o acaban en la orilla de la foto, o al lado, son ese trozo de la página. */
static void ventanas(const char *recursos, const par_objeto *objetos, int nobj, const par *p) {
    pdf doc = pares_pdf(recursos, objetos, nobj, p, 1);
    bp_doc *const d = pdf_abrir(&doc);
    const int lado = p->lado, bordes[] = {79, 80, 81, 82, 319, 320, 321, 322};
    uint8_t *const todo = (uint8_t *)calloc((size_t)lado * (size_t)lado * 4u, 1), *const trozo = (uint8_t *)calloc((size_t)lado * (size_t)lado * 4u, 1);
    if (!todo || !trozo) exit(2);
    dibujar(d, 1, lado, lado, 1, todo);
    int peor = 0;
    for (int k = 0; k < 32; k++) {
        const int en = bordes[k & 7], alto = k & 8, x0 = !alto && !(k & 16) ? en : 0, x1 = !alto && k & 16 ? en : lado;
        const int y0 = alto && !(k & 16) ? en : 0, y1 = alto && k & 16 ? en : lado, w = x1 - x0;
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx0 = (double)x0 / lado;
        o.vx1 = (double)x1 / lado;
        o.vy0 = (double)y0 / lado;
        o.vy1 = (double)y1 / lado;
        COMPROBAR(bp_render_page(d, 1, w, y1 - y0, &o, trozo) == 0, "%s: no dibuja la ventana %d", p->nombre, k);
        for (int y = y0; y < y1; y++) {
            for (int i = 0; i < 4 * w; i++) {
                const int e = abs((int)trozo[(y - y0) * 4 * w + i] - (int)todo[(y * lado + x0) * 4 + i]);
                if (e > peor) peor = e;
            }
        }
    }
    COMPROBAR(peor == 0, "%s: una ventana, hasta %d niveles distinta de la página", p->nombre, peor);
    free(todo);
    free(trozo);
    bp_close(d);
    pdf_liberar(&doc);
}

int main(void) {
    static const char recursos[] = "/XObject << /I 3 0 R >> /ExtGState << /M << " MASCARA("4", "") " >> /N << " MASCARA("5", "") " >> /B << " MASCARA("4", "/BC [0]")
                                   " >> /D << " MASCARA("6", "") " >> /P << " MASCARA("8", "") " >> /Q << " MASCARA("9", "") " >> /R << " MASCARA("10", "") " >> /S << " MASCARA("8", "/BC [1]") " >> /T << " MASCARA("11", "/BC [0]")
                                   " >> /U << " MASCARA("11", "/BC [0] /X 1") " >> >>";
    /* grises que cambian de muestra en muestra: el resultado delata qué muestras entran en cada píxel */
    texto t = {0};
    unsigned azar = 12345u;
    for (int i = 0; i < LADO * LADO; i++) {
        azar = azar * 1103515245u + 12345u;
        poner(&t, "%02x", azar >> 16 & 0xffu);
    }
    poner(&t, ">");
    texto liso = {0};
    for (int i = 0; i < LADO * LADO; i++) poner(&liso, "cc");
    poner(&liso, ">");
    const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Image /Width 400 /Height 400 /BitsPerComponent 8 /ColorSpace /DeviceGray /Filter /ASCIIHexDecode", t.b}, /* 3 */
        {GRUPO "[20 20 80 80]", "q\n/E gs\n60 0 0 60 20 20 cm\n/I Do\nQ\n"}, /* 4 */
        {GRUPO "[0 0 1 1] /Matrix [60 0 0 -60 20 80]", "q 2 0 0 2 0 0 cm .5 0 0 .5 0 0 cm /I Do Q"}, /* 5: boca abajo */
        {GRUPO "[20 20 80 80]", "/E gs 60 0 0 60 20 20 cm /I Do"}, /* 6: sin q ni Q */
        {"/Type /XObject /Subtype /Image /Width 400 /Height 400 /BitsPerComponent 8 /ColorSpace /DeviceGray /Filter /ASCIIHexDecode", liso.b}, /* 7 */
        /* 8 y 9: a 4 píxeles por unidad, cubre un cuarto de la primera columna, tres de la última, la mitad de la fila de arriba y un cuarto
         * de la de abajo; en la 9, eso lo corta la /BBox */
        {LISO "[20.1875 20.1875 80.1875 80.125]", "q 60 0 0 59.9375 20.1875 20.1875 cm /J Do Q"},
        {LISO "[20.1875 20.1875 80.1875 80.125]", "q 62 0 0 62 19 19 cm /J Do Q"},
        {LISO "[10 10 90 90]", "q 60 0 0 59.9375 20.1875 20.1875 cm /J Do Q"}, /* 10: la /BBox, lejos */
        {LISO "[0 0 100 100]", "q 60 0 0 59.9375 20.1875 20.1875 cm /J Do Q"}, /* 11: la /BBox, la página */
    };
    static const par pares[] = {
        {"sola", NEGRO "q 60 0 0 60 20 20 cm /I Do Q", NEGRO "/M gs " BLANCO, 300, 1},
        {"boca abajo", NEGRO "q 60 0 0 -60 20 80 cm /I Do Q", NEGRO "/N gs " BLANCO, 300, 1},
        {"con fondo negro", NEGRO "q 60 0 0 60 20 20 cm /I Do Q", NEGRO "/B gs " BLANCO, 300, 1},
        {"sin q", NEGRO "q 60 0 0 60 20 20 cm /I Do Q", NEGRO "/D gs " BLANCO, 300, 1},
        {"recortada", NEGRO "q 30 0 50 100 re W n 60 0 0 60 20 20 cm /I Do Q", NEGRO "30 0 50 100 re W n /M gs " BLANCO, 300, 1},
        {"borde en fracciones", NEGRO "0.8 g " MARCO, NEGRO "/P gs " BLANCO, 400, 2},
        {"borde de la caja", NEGRO "0.8 g " MARCO, NEGRO "/Q gs " BLANCO, 400, 2},
        {"caja lejos", NEGRO "0.8 g " MARCO, NEGRO "/R gs " BLANCO, 400, 2},
        /* fuera de la página salvo una fila o una columna, que cubre en un cuarto: la muestra de al lado cae ya fuera */
        {"asoma por la derecha", NEGRO "0.8 g 99.9375 20.1875 9 59.9375 re f", NEGRO "1 0 0 1 79.75 0 cm /R gs " TODO, 400, 2},
        {"asoma por la izquierda", NEGRO "0.8 g -9 20.1875 9.0625 59.9375 re f", NEGRO "1 0 0 1 -80.125 0 cm /R gs " TODO, 400, 2},
        {"asoma por arriba", NEGRO "0.8 g 20.1875 99.9375 60 9 re f", NEGRO "1 0 0 1 0 79.75 cm /R gs " TODO, 400, 2},
        {"asoma por abajo", NEGRO "0.8 g 20.1875 -9 60 9.0625 re f", NEGRO "1 0 0 1 0 -80.0625 cm /R gs " TODO, 400, 2},
        {"asoma por una esquina", NEGRO "0.8 g 99.9375 99.9375 9 9 re f", NEGRO "1 0 0 1 79.75 79.75 cm /R gs " TODO, 400, 2},
        /* le falta un cuarto de píxel para llegar al borde de la página */
        {"casi hasta la derecha", NEGRO "0.8 g 39.9375 20.1875 60 59.9375 re f", NEGRO "1 0 0 1 19.75 0 cm /P gs " TODO, 400, 2},
        {"casi hasta abajo", NEGRO "0.8 g 20.1875 0.0625 60 59.9375 re f", NEGRO "1 0 0 1 0 -20.125 cm /P gs " TODO, 400, 2},
        {"borde con fondo blanco", BLANCO "0.8 g " MARCO "0 g 0 0 9 9 re f", NEGRO "q /S gs " BLANCO "Q 0 g 0 0 9 9 re f", 400, 2},
    };
    pares_correr("mascara_foto", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    for (int i = 5; i < 8; i++) ventanas(recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), &pares[i]);
    static const par dos = {"dos veces, del tamaño de la página", "", NEGRO "/T gs 0.5 g 0 0 100 100 re f /U gs " BLANCO, 400, 0};
    ventanas(recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), &dos);
    free(t.b);
    free(liso.b);
    return fallos != 0;
}
