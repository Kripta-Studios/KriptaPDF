/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes por ventanas (Kripta Studios): cada ventana, como ese trozo de la página entera, también cuando el borde de una
 * muestra, el de lo que abarca un píxel o el de la imagen cae justo en el centro de un píxel, y el último bit de la cuenta decide a qué lado
 * va. En rejillas de 3 x 4 y 2 x 4 y en ventanas sueltas, con 1 y con 4 hilos. Sale con 0 si va bien. */
#include <math.h>

#include "prueba.h"

enum { TOPE = 1 };

typedef struct caso {
    const char *que;
    int w, h;         /* la página, en píxeles */
    double pw, ph;    /* y en puntos */
    int iw, ih, bits; /* bits: 1, gris de 1 bit; 8, gris; 24, RGB */
    double m[6];
    const char *mas; /* lo demás de la página o de la imagen */
    const char *mas_imagen;
    int mascara;  /* el lado de su /SMask, o 0 */
    int dentro;   /* 1, en un formulario; 2, en uno con otro dentro */
} caso;

/* Los bytes de la imagen: manchas de lado 3 que no se repiten. */
static texto muestras(const caso *c) {
    texto t = {0};
    const int fila = (c->iw * c->bits + 7) / 8;
    uint8_t *b = (uint8_t *)calloc((size_t)fila, 1);
    if (!b) exit(2);
    for (int y = 0; y < c->ih; y++) {
        for (int x = 0; x < fila; x++) {
            uint32_t v = (uint32_t)(x / 3) * 2654435761u ^ (uint32_t)y * 40503u * 65537u;
            v ^= v >> 15;
            v *= 2246822519u;
            b[x] = (uint8_t)(v >> 24);
        }
        anadir(&t, b, (size_t)fila);
    }
    free(b);
    return t;
}

static bp_doc *documento(pdf *p, const caso *c) {
    memset(p, 0, sizeof *p);
    texto t = {0}, im = muestras(c);
    static const char *const quien[] = {"/I Do", "q .7 0 0 .7 11.3 7.1 cm /F Do Q", "q 1.1 0 0 1.1 3.3 2.7 cm /G Do Q"};
    texto r = {0};
    poner(&r, "/Resources << /XObject << /I 5 0 R /F 7 0 R /G 8 0 R >> >>");
    poner(&t, "q %.4f %.4f %.4f %.4f %.4f %.4f cm /I Do Q", c->m[0], c->m[1], c->m[2], c->m[3], c->m[4], c->m[5]);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %g %g] %s /Contents 4 0 R %s >>",
               c->pw, c->ph, c->mas, r.b);
    pdf_contenido(p, c->dentro ? quien[c->dentro] : t.b);
    pdf_flujo(p, im.b, im.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /%s /BitsPerComponent %d %s %s",
              c->iw, c->ih, c->bits == 24 ? "DeviceRGB" : "DeviceGray", c->bits == 1 ? 1 : 8, c->mas_imagen, c->mascara ? "/SMask 6 0 R" : "");
    const caso m = {.iw = c->mascara ? c->mascara : 1, .ih = c->mascara == c->iw ? c->ih : 1 + c->mascara, .bits = 8};
    texto mm = muestras(&m);
    pdf_flujo(p, mm.b, mm.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8", m.iw, m.ih);
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [-900 -900 2000 2000] /Matrix [.9 0 0 1.2 6.1 4.4] %s", r.b);
    pdf_flujo(p, quien[1], strlen(quien[1]), "/Type /XObject /Subtype /Form /BBox [-900 -900 2000 2000] %s", r.b);
    free(mm.b);
    free(r.b);
    free(t.b);
    free(im.b);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* La ventana de w x h que empieza en (x0, y0): el mayor cambio con ese trozo de la página. */
static int ventana(bp_doc *d, const caso *c, const uint8_t *pagina, uint8_t *px, int x0, int y0, int w, int h, int hilos) {
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)x0 / c->w, o.vx1 = (double)(x0 + w) / c->w;
    o.vy0 = (double)y0 / c->h, o.vy1 = (double)(y0 + h) / c->h;
    COMPROBAR(bp_render_page(d, 0, w, h, &o, px) == 0, "%s: bp_render_page de una ventana", c->que);
    int peor = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < 4 * w; x++) {
            const int e = abs((int)px[4 * y * w + x] - (int)pagina[4 * ((y + y0) * c->w + x0) + x]);
            if (e > peor) peor = e;
        }
    }
    return peor;
}

static void probar(const caso *c) {
    pdf p;
    bp_doc *d = documento(&p, c);
    const size_t n = (size_t)c->w * (size_t)c->h * 4u;
    uint8_t *pagina = (uint8_t *)malloc(n), *px = (uint8_t *)malloc(n);
    if (!pagina || !px) exit(2);
    dibujar(d, 0, c->w, c->h, 1, pagina);
    int pintados = 0, peor = 0;
    for (size_t i = 0; i < n; i += 4) pintados += pagina[i] < 250;
    COMPROBAR(pintados > 100, "%s: no se ve la imagen", c->que);
    static const int rejas[][2] = {{3, 4}, {2, 4}, {3, 3}, {3, 1}, {1, 4}};
    for (size_t r = 0; r < sizeof rejas / sizeof rejas[0]; r++) {
        const int w = c->w / rejas[r][0], h = c->h / rejas[r][1];
        for (int i = 0; i < rejas[r][0] * rejas[r][1]; i++) {
            const int e = ventana(d, c, pagina, px, i % rejas[r][0] * w, i / rejas[r][0] * h, w, h, i % 2 ? 4 : 1);
            if (e > peor) peor = e;
        }
    }
    uint32_t s = 2463534242u;
    for (int i = 0; i < 12; i++) {
        int v[4];
        for (int k = 0; k < 4; k++) {
            s ^= s << 13, s ^= s >> 17, s ^= s << 5;
            const int largo = k % 2 ? c->h : c->w;
            v[k] = k < 2 ? largo / 3 + (int)(s % (uint32_t)(largo / 2)) : (int)(s % (uint32_t)(largo - v[k - 2] + 1));
        }
        const int e = ventana(d, c, pagina, px, v[2], v[3], v[0], v[1], 1);
        if (e > peor) peor = e;
    }
    COMPROBAR(peor <= TOPE, "%s: una ventana se aparta %d niveles de la pagina", c->que, peor);
    free(px);
    free(pagina);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static const caso casos[] = {
        {"estrecha y alta, suavizada, en una pagina girada", 276, 648, 276, 648, 32, 500, 24, {-303.6, 0, 0, 32.4, 25.28, 154.52}, "/Rotate 180", "/Interpolate true", 0, 0},
        {"de 1 bit, reducida a lo ancho", 516, 684, 516, 684, 700, 500, 1, {25.8, 0, 0, 615.6, 494.84, -26.816}, "", "", 0, 0},
        {"girada un cuarto de vuelta, a media escala", 282, 300, 564, 600, 700, 32, 24, {0, 28.2, -30, 0, 349.152, 354.872}, "", "", 0, 0},
        {"de 4 x 4, su borde en el centro de un pixel", 720, 600, 576, 480, 4, 4, 8, {172.8, 0, 0, 96, 230, 221.5}, "", "", 0, 0},
        {"ampliada, sus muestras en centros de pixel", 300, 300, 300, 300, 40, 40, 24, {100, 0, 0, 100, 60.5, 70.5}, "", "", 0, 0},
        {"girada media vuelta, reducida", 300, 420, 300, 420, 500, 700, 24, {-250, 0, 0, -350, 270.1, 385.3}, "", "", 0, 0},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) probar(&casos[i]);
    /* y más, con medidas de una decimal, que son las que dan empates */
    static const int lados[] = {4, 32, 100, 500, 700};
    uint32_t s = 88172645u;
    for (int i = 0; i < 120; i++) {
        uint32_t r[8];
        for (int k = 0; k < 8; k++) s ^= s << 13, s ^= s >> 17, s ^= s << 5, r[k] = s >> 8;
        const double a = 20 + 0.1 * (r[0] % 2000), b = 20 + 0.1 * (r[1] % 2000), x = 0.1 * (r[2] % 600), y = 0.1 * (r[3] % 600);
        caso c = {"", 300, 300, 300, 300, lados[r[4] % 5], lados[r[5] % 5], r[6] % 3 == 0 ? 1 : r[6] % 3 == 1 ? 8 : 24,
                  {a, 0, 0, b, x, y}, "", r[7] % 8 == 0 ? "/Interpolate true" : "",
                  r[7] / 8 % 3 == 1 ? lados[r[4] % 5] : r[7] / 8 % 3 == 2 ? lados[r[5] % 5] : 0, i % 4 == 3 ? 1 + i / 4 % 2 : 0};
        if (r[7] % 4 == 1) c.m[0] = 0, c.m[1] = b, c.m[2] = -a, c.m[3] = 0, c.m[4] = x + a;
        if (r[7] % 4 == 2) c.m[0] = -a, c.m[3] = -b, c.m[4] = x + a, c.m[5] = y + b;
        char que[96];
        snprintf(que, sizeof que, "al azar, %d (%d x %d en %.1f x %.1f, mascara %d, dentro de %d)", i, c.iw, c.ih, a, b, c.mascara, c.dentro);
        c.que = que;
        probar(&c);
    }
    return resultado("ventanas_imagenes");
}
