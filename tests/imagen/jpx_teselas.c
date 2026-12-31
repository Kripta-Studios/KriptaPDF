/* SPDX-License-Identifier: AGPL-3.0-only */
/* JPEG 2000 con muchas teselas (Kripta Studios): repartidas entre hilos salen las mismas muestras, el mismo resultado y
 * el mismo trabajo gastado que en serie. La imagen repite una tesela de 16 x 16 codificada para tests/imagen/jpx.c; se prueba
 * entera, cortada, con bytes cambiados, con una parte, reducida y con topes de trabajo y de memoria que se agotan en
 * cualquier sitio. Y con teselas que faltan, cuyo sitio queda a media escala, entera y reducida. Sale con 0 si todo va bien. */
#include "../../src/bp_internal.h"

static const char hex[] =
    "ff93df8070116235b639f2b9a056e02cb83ea2df80701281646221c34d352eb68cba1b1fcfb44c1178aca32081119efcff05c58973a4c359a8"
    "f7c3ea0500221a105cbfa1f50280037fe6501fc7da151f68543ed07017302ea2255122de3e770f1411a2bcf68f3f888a16adb91800ce3fc0f9"
    "020036a18547a07c81003da62edbc7da151f685c3ed04021471e7e1075613016bf09c66e77167b1af1c8f74b23a36437";
static const uint8_t cabecera[] = { /* SOC, SIZ (tres componentes de 8 bits, teselas de 16 x 16), COD y QCD */
    0xFF, 0x4F, 0xFF, 0x51, 0, 0x2F, 0, 0, 0, 0, 0, 16, 0, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 0, 0, 16,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 7, 1, 1, 7, 1, 1, 7, 1, 1, 0xFF, 0x52, 0, 0x0C, 0, 0, 0, 1, 0, 2, 2, 2, 0, 1,
    0xFF, 0x5C, 0, 0x0A, 0x40, 0x40, 0x48, 0x48, 0x50, 0x48, 0x48, 0x50};

static uint8_t tesela[256];
static size_t n_tesela;
static uint64_t semilla = 25122026;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 6364136223846793005u + 1442695040888963407u;
    return (uint32_t)(semilla >> 33) % n;
}

static void be4(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i));
}

/* nx x ny teselas. */
static uint8_t *hacer(uint32_t nx, uint32_t ny, size_t *n) {
    uint8_t *f = (uint8_t *)malloc(sizeof(cabecera) + (size_t)nx * ny * (12 + n_tesela) + 2), *p = f;
    if (!f) exit(2);
    memcpy(p, cabecera, sizeof(cabecera));
    be4(p + 8, nx * 16);
    be4(p + 12, ny * 16);
    p += sizeof(cabecera);
    for (uint32_t t = 0; t < nx * ny; t++) {
        const uint8_t sot[6] = {0xFF, 0x90, 0, 0x0A, (uint8_t)(t >> 8), (uint8_t)t};
        memcpy(p, sot, 6);
        be4(p + 6, (uint32_t)(12 + n_tesela));
        p[10] = 0;
        p[11] = 1;
        memcpy(p + 12, tesela, n_tesela);
        p += 12 + n_tesela;
    }
    *p++ = 0xFF;
    *p++ = 0xD9;
    *n = (size_t)(p - f);
    return f;
}

static int malas, hechas;

/* Con 1, 4 y 8 hilos, lo mismo. Devuelve si la imagen sale, y con guarda la deja en *guarda. */
/* nx x ny teselas de lado x lado con el contenido al azar: ruido, pero que hay que descodificar igual siempre. */
static uint8_t *hacer_ruido(uint32_t nx, uint32_t ny, uint32_t lado, uint32_t octetos, size_t *n) {
    uint8_t *f = (uint8_t *)malloc(sizeof(cabecera) + (size_t)nx * ny * (14 + octetos) + 2), *p = f;
    if (!f) exit(2);
    memcpy(p, cabecera, sizeof(cabecera));
    be4(p + 8, nx * lado);
    be4(p + 12, ny * lado);
    be4(p + 24, lado);
    be4(p + 28, lado);
    p[59] = 1; /* con transformada de componentes */
    p += sizeof(cabecera);
    for (uint32_t t = 0; t < nx * ny; t++) {
        const uint8_t sot[14] = {0xFF, 0x90, 0, 0x0A, (uint8_t)(t >> 8), (uint8_t)t, 0, 0, 0, 0, 0, 1, 0xFF, 0x93};
        memcpy(p, sot, 14);
        be4(p + 6, 14 + octetos);
        p += 14;
        *p++ = 0xE0;
        for (uint32_t k = 1; k < octetos; k++) *p++ = (uint8_t)azar(255);
    }
    *p++ = 0xFF;
    *p++ = 0xD9;
    *n = (size_t)(p - f);
    return f;
}

static bool iguales(const char *que, const uint8_t *f, size_t n, kripta_jpx_op op, int64_t trabajo, kripta_jpx_img *guarda) {
    static const int hilos[] = {1, 4, 8};
    kripta_jpx_img a = {0};
    int64_t ta = 0;
    bool oka = false;
    for (int k = 0; k < 3; k++) {
        kripta_jpx_img b = {0};
        int64_t tb = trabajo;
        op.hilos = hilos[k];
        const bool ok = kripta_jpx(f, n, &op, &tb, &b);
        if (k == 0) {
            a = b;
            ta = tb;
            oka = ok;
            continue;
        }
        hechas++;
        if (ok != oka || tb != ta || a.w != b.w || a.h != b.h || a.comps != b.comps ||
            (ok && memcmp(a.px, b.px, (size_t)a.w * a.h * a.comps))) {
            if (malas++ < 10)
                printf("FALLA %s con %d hilos: %d/%d, trabajo %lld/%lld, %dx%d/%dx%d\n", que, hilos[k], oka, ok, (long long)ta,
                       (long long)tb, a.w, a.h, b.w, b.h);
        }
        free(b.px);
        free(b.alfa);
    }
    if (guarda) *guarda = a;
    else free(a.px), free(a.alfa);
    return oka;
}

/* 9 x 7 teselas a las que les faltan unas cuantas, a escala 1 y 1/2: las que están, como en la imagen de una; las que no, a 128. */
static void huecos(const uint8_t *una, size_t n1, kripta_jpx_op op) {
    size_t n;
    uint8_t *f = hacer(9, 7, &n);
    const size_t paso = 12 + n_tesela;
    for (int caso = 0; caso < 12; caso++) {
        bool falta[63] = {false};
        uint8_t *q = (uint8_t *)malloc(n), *p = q;
        if (!q) exit(2);
        memcpy(p, f, sizeof(cabecera));
        p += sizeof(cabecera);
        for (int t = 0; t < 63; t++) {
            falta[t] = caso == 1 ? t > 0 : caso > 1 && azar(4) == 0;
            if (falta[t]) continue;
            memcpy(p, f + sizeof(cabecera) + (size_t)t * paso, paso);
            p += paso;
        }
        const int lado = caso & 1 ? 8 : 16;
        kripta_jpx_img u, g;
        op.min_w = op.min_h = (uint32_t)lado;
        const bool ok = iguales("una, para los huecos", una, n1, op, (int64_t)1 << 40, &u);
        op.min_w = 9u * (uint32_t)lado;
        op.min_h = 7u * (uint32_t)lado;
        if (!iguales("con huecos", q, (size_t)(p - q), op, (int64_t)1 << 40, &g) || !ok || g.w != 9 * lado || g.h != 7 * lado || u.w != lado) {
            printf("FALLA: con huecos no se descodifica\n");
            exit(1);
        }
        int mal = 0;
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w * 3; x++) {
                const bool no = falta[y / lado * 9 + x / 3 / lado];
                mal += g.px[y * g.w * 3 + x] != (no ? 128 : u.px[(y % lado) * lado * 3 + x % (lado * 3)]);
            }
        hechas++;
        if (mal) {
            printf("FALLA: caso %d de los huecos, %d octetos\n", caso, mal);
            malas++;
        }
        free(u.px);
        free(g.px);
        free(q);
    }
    free(f);
}

int main(void) {
    for (n_tesela = 0; hex[2 * n_tesela]; n_tesela++) {
        unsigned v;
        if (sscanf(hex + 2 * n_tesela, "%2x", &v) != 1) return 2;
        tesela[n_tesela] = (uint8_t)v;
    }
    const kripta_jpx_op base = {.min_w = 1u << 20, .min_h = 1u << 20, .comps = 3, .parte = false,
                                .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1, .mem = (size_t)1 << 30};
    const int64_t mucho = (int64_t)1 << 40;
    size_t n1, n;
    uint8_t *una = hacer(1, 1, &n1), *f = hacer(40, 24, &n);
    kripta_jpx_img u, g;
    if (!iguales("una", una, n1, base, mucho, &u) || !iguales("entera", f, n, base, mucho, &g) || g.w != 640 || g.h != 384) {
        printf("FALLA: no se descodifica\n");
        return 1;
    }
    int distintas = 0, tinta = 0;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w * 3; x++) {
            const uint8_t v = u.px[(y % 16) * 48 + x % 48];
            distintas += g.px[(size_t)y * g.w * 3 + x] != v;
            tinta += v != 128;
        }
    if (distintas || !tinta) {
        printf("FALLA: %d octetos no son los de la tesela\n", distintas);
        malas++;
    }
    free(u.px);
    free(g.px);
    huecos(una, n1, base);

    /* Lo que gasta entera, para poner los topes alrededor. */
    int64_t queda = mucho;
    kripta_jpx_op op = base;
    op.hilos = 1;
    if (!kripta_jpx(f, n, &op, &queda, &g)) return 1;
    free(g.px);
    const int64_t gasta = mucho - queda;
    for (int i = -2; i <= 2; i++) iguales("tope justo", f, n, base, gasta + i, NULL);
    for (int i = 0; i < 24; i++) iguales("tope", f, n, base, 1 + (int64_t)azar(1000) * gasta / 900, NULL);
    for (int i = 0; i < 24; i++) {
        op = base;
        op.mem = (size_t)1 << (12 + i % 12);
        op.mem += azar((uint32_t)op.mem);
        iguales("memoria", f, n, op, mucho, NULL);
    }
    for (int i = 0; i < 16; i++) {
        op = base;
        op.parte = true;
        op.u0 = azar(50) / 100.0;
        op.v0 = azar(50) / 100.0;
        op.u1 = op.u0 + 0.01 + azar(50) / 100.0;
        op.v1 = op.v0 + 0.01 + azar(50) / 100.0;
        if (i & 1) op.min_w = op.min_h = 1u << (5 + i % 4);
        iguales("parte", f, n, op, mucho, NULL);
    }
    uint8_t *r = (uint8_t *)malloc(n);
    if (!r) return 2;
    for (int i = 0; i < 48; i++) {
        memcpy(r, f, n);
        for (uint32_t k = 1 + azar(40); k > 0; k--) r[(i & 1 ? 0 : sizeof(cabecera)) + azar((uint32_t)(n - sizeof(cabecera)))] = (uint8_t)azar(256);
        const size_t corte = i % 3 == 0 ? 1 + azar((uint32_t)n - 1) : n;
        iguales("rota", r, corte, base, i % 5 ? (int64_t)1 << 28 : gasta / 2, NULL);
    }
    free(r);
    free(f);

    /* Pocas teselas y grandes, que van por fases: también con los topes a punto de saltar. */
    static const uint32_t pocas[][3] = {{2, 1, 256}, {3, 2, 128}, {4, 3, 96}, {5, 3, 160}, {4, 4, 128}, {17, 1, 128}};
    for (size_t k = 0; k < sizeof(pocas) / sizeof(pocas[0]); k++) {
        f = hacer_ruido(pocas[k][0], pocas[k][1], pocas[k][2], 6000, &n);
        if (!iguales("pocas", f, n, base, mucho, &g)) {
            printf("FALLA: no se descodifican las pocas teselas\n");
            malas++;
        }
        int tonos[256] = {0}, hay = 0;
        for (size_t i = 0; g.px && i < (size_t)g.w * g.h * 3; i++) hay += !tonos[g.px[i]]++;
        if (hay < 32) {
            printf("FALLA: solo %d tonos en las pocas teselas\n", hay);
            malas++;
        }
        free(g.px);
        queda = mucho;
        op = base;
        op.hilos = 1;
        if (kripta_jpx(f, n, &op, &queda, &g)) free(g.px);
        for (int i = -2; i <= 2; i++) iguales("pocas, tope justo", f, n, base, mucho - queda + i, NULL);
        for (int i = 0; i < 8; i++) iguales("pocas, tope", f, n, base, 1 + (int64_t)azar(1000) * (mucho - queda) / 900, NULL);
        for (int i = 0; i < 8; i++) {
            op = base;
            op.mem = ((size_t)1 << (16 + i)) + azar(1u << (16 + i));
            iguales("pocas, memoria", f, n, op, mucho, NULL);
        }
        for (int i = 0; i < 8; i++) {
            f[sizeof(cabecera) + azar((uint32_t)(n - sizeof(cabecera)))] = (uint8_t)azar(256);
            iguales("pocas, rota", f, n - azar(i * 500 + 1), base, (int64_t)1 << 32, NULL);
        }
        free(f);
    }

    /* La imagen empieza en el último punto de su primera tesela: de ella solo hay una fila y una columna, y algún nivel, vacío. */
    int columna = 0, fila = 0;
    for (int i = 0; i < 64; i++) {
        f = hacer_ruido(2, 2, 16, 600, &n);
        be4(f + 16, 15);
        be4(f + 20, 15);
        if (iguales("de un punto", f, n, base, mucho, &g)) {
            for (int k = 3; k < g.h * 3; k++) columna += g.px[(size_t)(k / 3) * g.w * 3 + k % 3] != 128;
            for (int k = 3; k < g.w * 3; k++) fila += g.px[k] != 128;
            free(g.px);
        }
        free(f);
    }
    if (!columna || !fila) {
        printf("FALLA: teselas de un punto de ancho (%d) o de alto (%d) sin hacer\n", columna, fila);
        malas++;
    }
    free(una);
    printf("%s: %d comparaciones, %d distintas\n", malas ? "FALLA" : "bien", hechas, malas);
    return malas != 0;
}
