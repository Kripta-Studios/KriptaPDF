/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de muchos perfiles ICC de tablas (Kripta Studios). Cada uno es un espacio lineal con los primarios de sRGB cambiados de
 * sitio, y se distinguen en un número de su cabecera.
 *  1. Una página por perfil, 700: la última sale igual sola que tras las demás, y con su color, no con el del dispositivo.
 *  2. Dos páginas con los mismos 150, en orden contrario: cada una sale igual vaya antes o después.
 *  3. 300 objetos con los mismos bytes en una página: todos llevan el color.
 *  4. 5.000 perfiles distintos en una página, y uno que se infla a 60 MB: ni segundos ni cientos de MB.
 *  5. Una malla de dos páginas, igual en la segunda sola que tras la primera; y 70 formularios, cada uno con su perfil: también en
 *     un trozo de la página, todos llevan su color.
 *  6. 200 perfiles de 2 KB que se inflan a 8 MB, y 5.500 de matriz elegidos un millón de veces: ni un segundo unos, ni los otros mucho más que
 *     elegir otras tantas veces 5.500 nombres del espacio del dispositivo.
 *  7. 800 perfiles sin comprimir, cada uno dentro del anterior, con la misma tabla de 800 KB: ni segundos ni 640 MB.
 *  8. Un color muy oscuro del espacio lineal, a dos niveles del exacto. */
#include <math.h>
#include <sys/resource.h>
#include <time.h>
#include "prueba.h"

/* Con un analizador no se comparan ni el tiempo ni la memoria. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif
#ifndef ANALIZADOR
#define ANALIZADOR 0
#endif

enum { LADO = 100, PAGINAS = 700, MITAD = 150, IGUALES = 300, MUCHOS = 5000, FORMULARIOS = 70, INFLADOS = 200, MATRICES = 5500, DENTRO = 800 };
static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];

static void be(texto *t, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        const char b = (char)(uint8_t)((uint64_t)v >> (8 * i)); /* n llega a 8 */
        anadir(t, &b, 1);
    }
}

/* lut16 a XYZ: curvas rectas y una tabla de dos nodos por lado. (a, b, c) es el RGB lineal (c, a, b). */
static texto perfil(int numero) {
    static const double prim[3][3] = {{0.3850649, 0.7168786, 0.0971045}, {0.1430804, 0.0606169, 0.7141733}, {0.4360747, 0.2225045, 0.0139322}};
    texto p = {0};
    be(&p, 268, 4);
    be(&p, 0, 4);
    be(&p, 0x04000000u, 4);
    anadir(&p, "scnrRGB XYZ ", 12);
    while (p.n < 36) be(&p, 0, 1);
    anadir(&p, "acsp", 4);
    while (p.n < 80) be(&p, 0, 1);
    be(&p, (uint32_t)numero, 4);
    while (p.n < 128) be(&p, 0, 1);
    be(&p, 1, 4);
    anadir(&p, "A2B0", 4);
    be(&p, 144, 4);
    be(&p, 124, 4);
    anadir(&p, "mft2", 4);
    be(&p, 0, 4);
    be(&p, 0x03030200u, 4);
    for (int i = 0; i < 9; i++) be(&p, i % 4 == 0 ? 65536u : 0u, 4);
    be(&p, 0x00020002u, 4);
    for (int i = 0; i < 3; i++) be(&p, 0xFFFFu, 4);
    for (int i = 0; i < 8; i++)
        for (int q = 0; q < 3; q++) be(&p, (uint32_t)lround(32768.0 * ((i >> 2) * prim[0][q] + (i >> 1 & 1) * prim[1][q] + (i & 1) * prim[2][q])), 2);
    for (int i = 0; i < 3; i++) be(&p, 0xFFFFu, 4);
    return p;
}

static void objeto_perfil(pdf *p, int numero) {
    texto t = perfil(numero);
    pdf_flujo(p, t.b, t.n, "%s", " /N 3");
    free(t.b);
}

/* Una página que pinta un cuadro de 6 x 6 con cada perfil de la lista: desde el objeto `de`, n, de `paso` en `paso`. */
static void pagina(pdf *p, int de, int n, int paso, const char *color) {
    texto r = {0}, c = {0};
    for (int i = 0; i < n; i++) {
        poner(&r, " /C%d [/ICCBased %d 0 R]", i, de + i * paso);
        poner(&c, "/C%d cs %s scn %d %d 6 6 re f\n", i, color, i % 16 * 6, i / 16 % 16 * 6);
    }
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /ColorSpace <<%s >> >> >>",
               p->n + 2, r.b);
    pdf_contenido(p, c.b);
    free(r.b);
    free(c.b);
}

/* Un perfil de matriz y gamma 1, con los mismos primarios. */
static texto perfil_matriz(int numero) {
    static const uint32_t prim[3][3] = {{25235, 46981, 6364}, {9377, 3973, 46804}, {28579, 14582, 913}};
    texto t = perfil(numero), p = {0};
    anadir(&p, t.b, 128);
    free(t.b);
    be(&p, 6, 4);
    for (int i = 0; i < 6; i++) {
        const char n[4] = {"rgb"[i % 3], i < 3 ? 'X' : 'T', i < 3 ? 'Y' : 'R', i < 3 ? 'Z' : 'C'};
        anadir(&p, n, 4);
        be(&p, i < 3 ? 204u + 20u * (uint32_t)i : 264u, 4);
        be(&p, i < 3 ? 20u : 12u, 4);
    }
    for (int i = 0; i < 3; i++) {
        anadir(&p, "XYZ ", 4);
        be(&p, 0, 4);
        for (int q = 0; q < 3; q++) be(&p, prim[i][q], 4);
    }
    anadir(&p, "curv", 4);
    be(&p, 0, 8);
    return p;
}

/* n ceros con RunLengthDecode, 128 por cada dos bytes; y otra vez, si dos. */
static texto ceros(size_t n, bool dos) {
    texto t = {0}, u = {0};
    for (size_t i = 0; i < n; i += 128) anadir(&t, "\x81", 2);
    if (!dos) return t;
    for (size_t i = 0; i < t.n; i += 128) anadir(&u, "\x7F", 1), anadir(&u, t.b + i, 128);
    free(t.b);
    return u;
}

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

#define COLOR "0.2 0.4 0.8"
static const uint8_t suyo[3] = {231, 124, 170};

/* Los formularios de la página 3, por filas de diez: el centro de cada uno, con su color. */
static void formularios_a_trozos(bp_doc *d) {
    for (int k = 0; k < FORMULARIOS / 10; k++) {
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = 0.1 * (9 - k);
        o.vy1 = o.vy0 + 0.1;
        COMPROBAR(bp_render_page(d, 2, LADO, 10, &o, px) == 0, "no dibuja el trozo %d", k);
        for (int i = 0; i < 10; i++) {
            const uint8_t *q = px + 4 * (5 * LADO + 10 * i + 5);
            for (int c = 0; c < 3; c++) COMPROBAR(abs(q[c] - suyo[c]) <= 2, "trozo %d, formulario %d: %d en vez de %d", k, i, q[c], suyo[c]);
        }
    }
}

/* n perfiles sin comprimir; el flujo de cada uno llega hasta el final del último, donde está la tabla, que es de todos. */
static void perfiles_dentro(pdf *p, int n) {
    enum { G = 51, CABE = 144 };
    size_t *de = (size_t *)malloc((size_t)n * sizeof(*de));
    if (!de) exit(2);
    texto t = perfil(0);
    for (int i = 0; i < n; i++) {
        pdf_abrir_objeto(p);
        poner(&p->t, "<< /N 3 /Length 0000000 >>\nstream\n");
        de[i] = p->t.n;
        anadir(&p->t, t.b, CABE);
    }
    const size_t tabla = p->t.n;
    t.b[CABE + 10] = G;
    anadir(&p->t, t.b + CABE, 52 + 12);
    for (int i = 0; i < G * G * G * 3; i++) be(&p->t, (uint32_t)(i * 7 % 65536), 2);
    anadir(&p->t, t.b + t.n - 12, 12);
    const size_t fin = p->t.n;
    poner(&p->t, "\nendstream\nendobj\n");
    for (int i = 0; i < n; i++) {
        texto c = {0};
        poner(&c, "%07zu", fin - de[i]);
        memcpy(p->t.b + de[i] - strlen("0000000 >>\nstream\n"), c.b, 7);
        c.n = 0;
        be(&c, (uint32_t)(tabla - de[i]), 4);
        be(&c, (uint32_t)(fin - tabla), 4);
        memcpy(p->t.b + de[i] + 136, c.b, 8);
        free(c.b);
    }
    free(t.b);
    free(de);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) pagina(&p, 3 + 2 * PAGINAS + i, 1, 1, COLOR);
    for (int i = 0; i < PAGINAS; i++) objeto_perfil(&p, i);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, PAGINAS - 1, LADO, LADO, 1, otra);
    bp_close(d);
    comprobar_punto(otra, LADO, 1, 3, 3, suyo, 2);
    d = pdf_abrir(&p);
    for (int i = 0; i < PAGINAS; i++) dibujar(d, i, LADO, LADO, 1, px);
    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "tras %d páginas, la última cambia", PAGINAS - 1);
    bp_close(d);
    pdf_liberar(&p);

    static uint8_t v[2][2][sizeof(px)];
    p = (pdf){0};
    pdf_arbol(&p, 2, 3, 2);
    pagina(&p, 7, MITAD, 1, COLOR);
    pagina(&p, 7 + MITAD - 1, MITAD, -1, COLOR);
    for (int i = 0; i < MITAD; i++) objeto_perfil(&p, i);
    pdf_acabar(&p);
    for (int k = 0; k < 2; k++) {
        d = pdf_abrir(&p);
        for (int i = 0; i < 2; i++) dibujar(d, i ^ k, LADO, LADO, k ? 8 : 1, v[k][i ^ k]);
        bp_close(d);
    }
    for (int i = 0; i < 2; i++) COMPROBAR(memcmp(v[0][i], v[1][i], sizeof(px)) == 0, "la página %d cambia con el orden", i + 1);
    comprobar_punto(v[0][0], LADO, 1, 3, 3, suyo, 2);
    pdf_liberar(&p);

    p = (pdf){0};
    pdf_arbol(&p, 2, 3, 2);
    pagina(&p, 7, 256, 1, COLOR);
    pagina(&p, 7, 1, 1, "0.02 0.02 0.02");
    for (int i = 0; i < IGUALES; i++) objeto_perfil(&p, 0);
    pdf_acabar(&p);
    d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    for (int i = 0; i < 256; i++) comprobar_punto(px, LADO, 1, i % 16 * 6 + 3, i / 16 * 6 + 3, suyo, 2);
    dibujar_igual(d, 1, LADO, px);
    comprobar_punto(px, LADO, 2, 3, 3, (const uint8_t[3]){39, 39, 39}, 2);
    bp_close(d);
    pdf_liberar(&p);

    /* 3 y 5: las dos páginas de la malla; 7: la de los formularios */
    p = (pdf){0};
    pdf_arbol(&p, 3, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Shading << /M 9 0 R >> >> >>", p.n + 2);
        pdf_contenido(&p, "/M sh");
    }
    texto r = {0}, c = {0};
    for (int i = 0; i < FORMULARIOS; i++) {
        poner(&r, " /F%d %d 0 R", i, 11 + i);
        poner(&c, "/F%d Do\n", i);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 8 0 R /Resources << /XObject <<%s >> >> >>", r.b);
    pdf_contenido(&p, c.b);
    free(r.b);
    free(c.b);
    texto m = {0};
    for (int i = 0; i < 4; i++) {
        be(&m, i & 1 ? 255 : 0, 1);
        be(&m, i & 2 ? 255 : 0, 1);
        be(&m, 0x3366CC, 3);
    }
    pdf_flujo(&p, m.b, m.n, "/ShadingType 5 /ColorSpace [/ICCBased 10 0 R] /BitsPerCoordinate 8 /BitsPerComponent 8 /VerticesPerRow 2"
                            " /Decode [0 100 0 100 0 1 0 1 0 1]");
    free(m.b);
    objeto_perfil(&p, 0);
    for (int i = 0; i < FORMULARIOS; i++) {
        texto f = {0};
        poner(&f, "/C cs " COLOR " scn %d %d 8 8 re f", i % 10 * 10 + 1, i / 10 * 10 + 1);
        pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ColorSpace << /C [/ICCBased %d 0 R] >> >>",
                  11 + FORMULARIOS + i);
        free(f.b);
    }
    for (int i = 0; i < FORMULARIOS; i++) objeto_perfil(&p, i + 1);
    pdf_acabar(&p);
    d = pdf_abrir(&p);
    dibujar(d, 1, LADO, LADO, 1, otra);
    bp_close(d);
    comprobar_punto(otra, LADO, 1, 50, 50, suyo, 2);
    d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    dibujar(d, 1, LADO, LADO, 1, px);
    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "la malla cambia tras dibujar la otra página");
    for (int k = 0; k < 2; k++) comprobar_ventanas(d, k, LADO, 10);
    formularios_a_trozos(d);
    bp_close(d);
    d = pdf_abrir(&p); /* y con los trozos antes que la página */
    formularios_a_trozos(d);
    dibujar(d, 2, LADO, LADO, 1, px);
    for (int i = 0; i < FORMULARIOS; i++) comprobar_punto(px, LADO, 1, i % 10 * 10 + 5, i / 10 * 10 + 5, suyo, 2);
    bp_close(d);
    pdf_liberar(&p);

    p = (pdf){0};
    enum { PERFILES = 15 }; /* el primero, tras las seis páginas */
    pdf_arbol(&p, 6, 3, 2);
    pagina(&p, PERFILES, MUCHOS, 1, COLOR);
    pagina(&p, PERFILES + MUCHOS, 1, 1, COLOR);
    pagina(&p, PERFILES + MUCHOS + 1, INFLADOS, 1, COLOR);
    c = (texto){0};
    for (int i = 0; i < 1000000; i++) poner(&c, "/C%d cs\n", i % MATRICES);
    poner(&c, "0 0 1 rg 0 0 9 9 re f");
    for (int k = 0; k < 2; k++) { /* la 4, con los perfiles; la 6, con el espacio del dispositivo */
        if (k) pagina(&p, PERFILES + MUCHOS + 1 + INFLADOS + MATRICES, DENTRO, 1, COLOR);
        r = (texto){0};
        for (int i = 0; i < MATRICES; i++) {
            if (k) poner(&r, " /C%d [/DeviceRGB]", i);
            else poner(&r, " /C%d [/ICCBased %d 0 R]", i, PERFILES + MUCHOS + 1 + INFLADOS + i);
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /ColorSpace <<%s >> >> >>", p.n + 2, r.b);
        pdf_contenido(&p, c.b);
        free(r.b);
    }
    free(c.b);
    for (int i = 0; i < MUCHOS; i++) objeto_perfil(&p, i);
    texto z = ceros((size_t)64 << 20, false);
    pdf_flujo(&p, z.b, z.n, "%s", " /N 3 /Filter /RunLengthDecode");
    free(z.b);
    z = ceros((size_t)8 << 20, true);
    for (int i = 0; i < INFLADOS; i++) pdf_flujo(&p, z.b, z.n, "%s", " /N 3 /Filter [/RunLengthDecode /RunLengthDecode]");
    free(z.b);
    for (int i = 0; i < MATRICES; i++) {
        z = perfil_matriz(i);
        pdf_flujo(&p, z.b, z.n, "%s", " /N 3");
        free(z.b);
    }
    perfiles_dentro(&p, DENTRO);
    pdf_acabar(&p);
    enum { CAROS = 5, ELEGIR = 3 };
    static const struct { int pagina; const char *que; size_t mb; } caro[CAROS + 1] = {
        {1, "la bomba", 40}, {2, "los inflados", 40}, {0, "5.000 perfiles", 100}, {3, "un millón de cs", 200}, {4, "unos dentro de otros", 250},
        {5, "un millón de cs del dispositivo", 0}};
    double seg[CAROS + 1];
    size_t mas[CAROS + 1];
    for (int v = 0; v < (ANALIZADOR ? 1 : 3); v++) { /* la mejor de tres, cada una con el documento recién abierto; la memoria, de la primera */
        d = pdf_abrir(&p);
        for (int i = 0; i <= CAROS; i++) {
            const size_t antes = pico_mb();
            const clock_t t = clock();
            dibujar(d, caro[i].pagina, LADO, LADO, 1, px);
            const double s = (double)(clock() - t) / CLOCKS_PER_SEC;
            if (v == 0) mas[i] = pico_mb() - antes;
            if (v == 0 || s < seg[i]) seg[i] = s;
        }
        bp_close(d);
    }
    for (int i = 0; i <= CAROS; i++) {
        if (getenv("PRUEBA_VER")) printf("%s: %.3f s, %zu MB\n", caro[i].que, seg[i], mas[i]);
        if (i == CAROS || ANALIZADOR) continue;
        const double tope = i == ELEGIR ? 8.0 * seg[CAROS] : 1.0;
        COMPROBAR(seg[i] < tope && mas[i] < caro[i].mb, "%s: %.2f s (tope %.2f) y %zu MB más", caro[i].que, seg[i], tope, mas[i]);
    }
    pdf_liberar(&p);
    return resultado("perfil_icc_muchos");
}
