/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes reducidas y giradas un cuarto de vuelta en el lienzo diferido (Kripta Studios). Se guardan, y sus filas, pintadas a
 * trozos y en cualquier orden, dejan los mismos float que pintarla entera, también cortadas y las JPEG; las que llevan máscara no se guardan. En la
 * página, con recortes, translúcidas y con un modo de fusión, sale lo mismo con 1, 2, 4 y 8 hilos, entera y por ventanas, y cada una queda
 * debajo de lo que se pinta después y encima de lo de antes. */
#include "bp_internal.h"
#include "prueba.h"

enum { ANCHO = 300, ALTO = 260, LADO = 420, IMAGENES = 8, JPEG = 5, MASCARA = 7 };

static const struct { int w, h, comps; const char *resto; } imagenes[IMAGENES] = {
    {360, 250, 3, "/ColorSpace /DeviceRGB"},
    {401, 203, 1, "/ColorSpace /DeviceGray"},
    {500, 160, 1, "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>]"},
    {333, 257, 4, "/ColorSpace /DeviceCMYK"},
    {400, 301, 3, "/ColorSpace /DeviceRGB /Decode [1 0 0.2 0.9 0 1]"},
    {520, 390, 3, "/ColorSpace /DeviceRGB /Filter /DCTDecode"},
    {397, 610, 1, "/ColorSpace /DeviceGray /Filter /DCTDecode"},
    {360, 250, 3, "/ColorSpace /DeviceRGB /SMask"},
};

typedef struct bits { uint8_t *b; size_t n; uint32_t v; int k; } bits;
static void bit(bits *o, uint32_t v, int k) {
    while (k-- > 0) {
        o->v = o->v << 1 | (v >> k & 1u);
        if (++o->k < 8) continue;
        o->b[o->n++] = (uint8_t)o->v;
        if ((o->v & 255u) == 255u) o->b[o->n++] = 0;
        o->k = 0;
    }
}

/* Un JPEG de w x h y c componentes sin submuestrear, de cuadros lisos de 8 x 8 de dos tonos por componente. */
static bits jpeg(int w, int h, int c) {
    static const uint8_t tablas[] = {0xFF, 0xC4, 0, 21, 0x00, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, /* de DC: 0 es "0" y 7, "10" */
                                     0xFF, 0xC4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; /* de AC: el final es "0" */
    const size_t cuadros = (size_t)((w + 7) / 8) * (size_t)((h + 7) / 8);
    bits o = {(uint8_t *)malloc(3u * cuadros * (size_t)c + 400u), 0, 0, 0};
    if (!o.b) exit(2);
#define BYTES(...) do { const uint8_t v_[] = {__VA_ARGS__}; memcpy(o.b + o.n, v_, sizeof(v_)); o.n += sizeof(v_); } while (0)
    BYTES(0xFF, 0xD8, 0xFF, 0xDB, 0, 67, 0);
    memset(o.b + o.n, 8, 64);
    o.n += 64;
    BYTES(0xFF, 0xC0, 0, (uint8_t)(8 + 3 * c), 8, (uint8_t)(h >> 8), (uint8_t)h, (uint8_t)(w >> 8), (uint8_t)w, (uint8_t)c);
    for (int i = 1; i <= c; i++) BYTES((uint8_t)i, 0x11, 0);
    memcpy(o.b + o.n, tablas, sizeof(tablas));
    o.n += sizeof(tablas);
    BYTES(0xFF, 0xDA, 0, (uint8_t)(6 + 2 * c), (uint8_t)c);
    for (int i = 1; i <= c; i++) BYTES((uint8_t)i, 0x00);
    BYTES(0, 63, 0);
    bool claro[4] = {false};
    for (size_t i = 0; i < cuadros * (size_t)c; i++) {
        bool *const l = &claro[i % (size_t)c];
        if (((uint32_t)i * 2654435761u >> 7) % 5u == 0) {
            bit(&o, 2, 2);
            bit(&o, *l ? 127 - 100 : 100, 7);
            *l = !*l;
        } else {
            bit(&o, 0, 1);
        }
        bit(&o, 0, 1);
    }
    bit(&o, 127, 7);
    BYTES(0xFF, 0xD9);
#undef BYTES
    return o;
}

/* Las imágenes son los objetos primera, primera + 1...; la máscara de la última va detrás. */
static void poner_imagenes(pdf *p, int primera) {
    for (int k = 0; k <= IMAGENES; k++) {
        const int w = k < IMAGENES ? imagenes[k].w : 90, h = k < IMAGENES ? imagenes[k].h : 70, c = k < IMAGENES ? imagenes[k].comps : 1;
        size_t n = (size_t)w * (size_t)h * (size_t)c;
        uint8_t *m = (uint8_t *)malloc(n);
        if (!m) exit(2);
        uint32_t r = 777u + (uint32_t)k;
        for (size_t i = 0; i < n; i++) {
            r = r * 1664525u + 1013904223u;
            m[i] = k == 2 ? (uint8_t)((i / 7u) & 3u) : (uint8_t)((r >> 24) / 2u + (i / 13u) % 128u);
        }
        if (k == JPEG || k == JPEG + 1) {
            free(m);
            const bits o = jpeg(w, h, c);
            m = o.b, n = o.n;
        }
        char de[24] = "";
        if (k == MASCARA) snprintf(de, sizeof(de), " %d 0 R", primera + IMAGENES);
        pdf_flujo(p, m, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 %s%s", w, h,
                  k < IMAGENES ? imagenes[k].resto : "/ColorSpace /DeviceGray", de);
        free(m);
    }
}

/* La imagen k, con unas por muestras por píxel, girada un cuarto de vuelta a un lado o a otro y al derecho o en espejo. */
static bp_mat girada(int k, double por, int lado, double x, double y) {
    const double w = imagenes[k].w / por, h = imagenes[k].h / por;
    return (bp_mat){0.0, lado & 1 ? -w : w, lado & 2 ? -h : h, 0.0, lado & 2 ? x + h : x, lado & 1 ? y + w : y};
}

static void fondo(float *px) {
    for (int i = 0; i < ANCHO * ALTO; i++) {
        const float a = i / ANCHO % 5 ? 1.0f : 0.5f;
        px[4 * i] = (float)(i % 17) / 16.0f, px[4 * i + 1] = (float)(i % 29) / 28.0f, px[4 * i + 2] = 0.75f, px[4 * i + 3] = a;
    }
}

static void plan(bp_doc *d, bp_arena *arena, int primera) {
    static float entera[ANCHO * ALTO * 4], trozos[ANCHO * ALTO * 4], base[ANCHO * ALTO * 4];
    static const float negro[3] = {0.0f, 0.0f, 0.0f};
    static const double pasos[] = {1.76, 2.0, 3.37, 6.1};
    static const bp_blend_mode modos[] = {BP_BM_NORMAL, BP_BM_MULTIPLY, BP_BM_LUMINOSITY};
    static const int cortes[] = {ALTO, 201, 137, 136, 90, 31, 0}; /* de abajo arriba */
    fondo(base);
    int guardadas = 0;
    for (int v = 0; v < IMAGENES * 4 * 4; v++) {
        const int k = v % IMAGENES, lado = v / IMAGENES % 4, paso = v / (IMAGENES * 4);
        const double por = pasos[paso];
        const bp_mat m = girada(k, por, lado, 21.3 - 9.0 * lado, 12.7 - 11.0 * (paso % 3));
        const float alfa = (k + 2 * lado + paso) % 5 == 2 ? 0.4f : 1.0f;
        const bp_blend_mode modo = modos[(k + lado) % 3];
        const bp_val *im = bp_load_obj(d, arena, primera + k);
        bp_surface s = {ANCHO, ALTO, trozos, false, NULL, 0.0f};
        bp_mascara_imagen mascara;
        bool cabe = true;
        memcpy(trozos, base, sizeof(base));
        bp_imagen_plan *p = bp_imagen_diferir(d, arena, im, m, alfa, modo, &s, 4, negro, &mascara, NULL, (size_t)1 << 30, false, &cabe);
        if (k == MASCARA) {
            COMPROBAR(!p && !cabe, "imagen %d, giro %d: con máscara, y se guarda", k, lado);
            bp_imagen_plan_liberar(p);
            continue;
        }
        COMPROBAR(p && cabe, "imagen %d, giro %d, %.2f muestras por píxel: no se guarda", k, lado, por);
        COMPROBAR(memcmp(trozos, base, sizeof(base)) == 0, "imagen %d, giro %d: pinta al guardarse", k, lado);
        if (!p) continue;
        guardadas++;
        int corte[4] = {0, 0, ANCHO, ALTO};
        const bool cortada = (k + lado + paso) % 4 == 3;
        if (cortada) {
            memcpy(corte, (const int[4]){25, 30, 70, 101}, sizeof(corte));
            COMPROBAR(bp_imagen_plan_cortar(p, corte), "imagen %d, giro %d: cortada no queda nada", k, lado);
        }
        const size_t pide = bp_imagen_plan_memoria(p);
        float *mem = pide ? (float *)malloc(pide * sizeof(float)) : NULL; /* como el lienzo: si no pide nada, NULL */
        if (pide && !mem) exit(2);
        for (size_t i = 0; i + 1 < sizeof(cortes) / sizeof(cortes[0]); i++) bp_imagen_plan_filas(p, &s, mem, cortes[i + 1], cortes[i]);
        free(mem);
        bp_imagen_plan_liberar(p);
        memcpy(entera, base, sizeof(base));
        s.rgba = entera;
        COMPROBAR(bp_render_image_xobject_fill(d, arena, im, m, alfa, modo, &s, 1, negro, &mascara, cortada ? corte : NULL, NULL) == 0,
                  "imagen %d: no se pinta", k);
        COMPROBAR(memcmp(entera, base, sizeof(base)) != 0, "imagen %d, giro %d: no se ve", k, lado);
        COMPROBAR(memcmp(entera, trozos, sizeof(base)) == 0, "imagen %d, giro %d, %.2f muestras por píxel, modo %d%s: a trozos sale otra cosa", k, lado,
                  por, (int)modo, cortada ? ", cortada" : "");
    }
    COMPROBAR(guardadas == (IMAGENES - 1) * 16, "se guardan %d", guardadas);
}

static void contenido(texto *t) {
    static const char *const estados[] = {"", "/A gs ", "/M gs ", ""};
    poner(t, ".9 .95 .8 rg 0 0 %d %d re f\n", LADO, LADO);
    for (int i = 0; i < 48; i++) {
        const int k = i * 5 % IMAGENES, lado = i / 3 % 4;
        const double x = i * 47 % 330 - 15.3, y = i * 83 % 320 - 20.6;
        const bp_mat m = girada(k, 2.4 + i % 4 * 0.7, lado, x, y);
        poner(t, "q %s", estados[(i + i / 8) % 4]);
        if (i % 3 != 1) poner(t, "%.2f %.2f %.2f %.2f re W n ", x + 4.4, y + 7.7, 60.3 + i, 90.2);
        if (i % 7 == 3) poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l h W n ", x, y, x + 120.0, y + 11.0, x + 40.0, y + 140.0); /* un triángulo */
        poner(t, "q %.4f %.4f %.4f %.4f %.4f %.4f cm /I%d Do Q\n%.2f .3 .6 rg %.2f %.2f 31.5 12.25 re f Q\n", m.a, m.b, m.c, m.d, m.e, m.f, k,
              i / 48.0, x + 20.0, y + 30.0);
    }
    /* el orden: la que lleva máscara, entre dos rellenos; una girada encima de ella; y otro relleno al final */
    const bp_mat mm = girada(MASCARA, 2.5, 0, 100.0, 100.0), mi = girada(2, 2.5, 1, 130.0, 100.0);
    poner(t, "1 0 0 rg 95 95 120 160 re f q %.4f %.4f %.4f %.4f %.4f %.4f cm /I%d Do Q 0 0 1 rg 110 110 15 15 re f\n", mm.a, mm.b, mm.c, mm.d, mm.e,
          mm.f, MASCARA);
    poner(t, "q %.4f %.4f %.4f %.4f %.4f %.4f cm /I2 Do Q 0 1 0 rg 140 150 20 20 re f\n", mi.a, mi.b, mi.c, mi.d, mi.e, mi.f);
}

/* Las ventanas de w x h: con 8 hilos, los bytes de con 1; y como mucho a un nivel de la página, por el redondeo de su matriz. */
static void ventanas(bp_doc *d, const uint8_t *pagina, int w, int h) {
    uint8_t *una = (uint8_t *)malloc((size_t)w * (size_t)h * 4u), *otra = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!una || !otra) exit(2);
    for (int y0 = 0; y0 + h <= LADO; y0 += h) {
        for (int x0 = 0; x0 + w <= LADO; x0 += w) {
            bp_render_opts o = {0};
            o.use_viewport = 1;
            o.vx0 = (double)x0 / LADO, o.vx1 = (double)(x0 + w) / LADO;
            o.vy0 = (double)y0 / LADO, o.vy1 = (double)(y0 + h) / LADO;
            o.num_threads = 1;
            COMPROBAR(bp_render_page(d, 0, w, h, &o, una) == 0, "no dibuja una ventana");
            o.num_threads = 8;
            COMPROBAR(bp_render_page(d, 0, w, h, &o, otra) == 0, "no dibuja una ventana");
            COMPROBAR(memcmp(una, otra, (size_t)w * (size_t)h * 4u) == 0, "ventana de %d x %d en (%d, %d): distinta con 8 hilos", w, h, x0, y0);
            int peor = 0;
            for (int i = 0; i < w * h * 4; i++) {
                const int e = abs((int)una[i] - (int)pagina[((y0 + i / (4 * w)) * LADO + x0) * 4 + i % (4 * w)]);
                if (e > peor) peor = e;
            }
            COMPROBAR(peor <= 1, "ventana de %d x %d en (%d, %d): a %d niveles de la página", w, h, x0, y0, peor);
        }
    }
    free(una);
    free(otra);
}

int main(void) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I0 5 0 R /I1 6 0 R /I2 7 0 R "
                   "/I3 8 0 R /I4 9 0 R /I5 10 0 R /I6 11 0 R /I7 12 0 R >> /ExtGState << /A << /ca .4 >> /M << /BM /Multiply /ca .8 >> >> >> >>",
               LADO, LADO);
    contenido(&t);
    pdf_flujo(&p, t.b, t.n, "%s", "");
    poner_imagenes(&p, 5);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    bp_arena arena;
    bp_arena_init(&arena, 65536);
    plan(d, &arena, 5);
    bp_arena_free(&arena);

    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    dibujar(d, 0, LADO, LADO, 1, una);
    static const int hilos[] = {2, 4, 8};
    for (int h = 0; h < 3; h++) {
        dibujar(d, 0, LADO, LADO, hilos[h], otra);
        int mal = 0;
        for (int i = 0; i < LADO * LADO; i++) mal += memcmp(una + 4 * i, otra + 4 * i, 4) != 0;
        COMPROBAR(mal == 0, "con %d hilos, %d píxeles distintos", hilos[h], mal);
        comprobar_punto(otra, LADO, 0, 97, 98, (const uint8_t[3]){255, 0, 0}, 0);    /* el relleno de debajo */
        comprobar_punto(otra, LADO, 0, 117, 118, (const uint8_t[3]){0, 0, 255}, 0);  /* encima de la que lleva máscara */
        comprobar_punto(otra, LADO, 0, 150, 160, (const uint8_t[3]){0, 255, 0}, 0);  /* encima de las dos */
    }
    ventanas(d, una, 105, 140);
    ventanas(d, una, 420, 70);
    ventanas(d, una, 60, 420);
    bp_close(d);
    free(t.b);
    pdf_liberar(&p);
    return resultado("imagen_cuarto");
}
