/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los puntos (Kripta Studios): el mismo dibujo de puntos de menos de un píxel (trazos de longitud cero con
 * remate redondo, ISO 32000-1, 8.5.3.2) que se solapan, de un color y de varios, escrito con todos los subcaminos
 * degenerados equivalentes y con operadores que no pintan nada entre punto y punto. Todos deben dar los mismos píxeles,
 * con un contenido corto (intérprete general) y con uno de más de 16 MiB en dos flujos Flate (la ruta por trozos, con los
 * puntos repartidos entre ellos), con 1 y con 8 hilos. Sin KRIPTA_PUNTOS no se prueban los que dependen de la unión
 * (dos puntos iguales en un trazo) ni el que mide casi cero.
 * Además, puntos seguidos en contenidos igual de grandes, en los que los hilos que leen adelantan lo que pintan suponiendo
 * cómo se verán: con vistas (CTM, grosor) que cambian donde y como sea, el dibujo con 4 y con 8 hilos es el de
 * 1 hilo, que no adelanta nada. Sale con 0 si todo va bien. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"
#include "kripta_profile.h"

enum { LADO = 200, PUNTOS = 420, RELLENO = 17 << 20 };

/* Un punto: P, sus coordenadas. */
static const char *const formas[] = {
    "P m P l S", "P m h S", "P m s", "P m P l h S", "P m P l s", "P m P l P l S", "P m P l P l P l h S",
    "P 0 0 re S", "P m P P P c S", "P m P P v S", "P m h h S", "P m P m P l S",
    "q P m P l S Q", "q 1 0 0 1 P cm 0 0 m h S Q", "q 2 0 0 2 P cm 0.2 w 0 0 m h S Q", "q q P 0 0 re S Q Q",
#if defined(KRIPTA_PUNTOS)
    "P m P0000001 l S", "P m h P l S",
#endif
};

/* Detrás de cada punto. */
static const char *const neutros[] = {
    "", "/P BMC EMC", "/Span << /Lang (es) >> BDC EMC", "/P MP", "0 0 m n", "0 0 5 5 re n", "100 Tz", "q Q", "BT ET",
    "BT 9 9 Td ET", "BX EX", "f", "0 0 m S", "0 J 9 9 m 9 9 l S 1 J", "7 w 0.4 w", "/N gs", "1 0 0 1 0 0 cm",
    "q 9 9 5 5 re W n Q", "/Z gs 0 0 90 90 re f 5 5 m 60 60 l S /N gs", "/Perceptual ri 0 i",
    "/Z gs 0 g 9 9 m 9.2 9 l 9.2 9.2 l h f /N gs", "/Z gs 0 0 m 90 0 l 90 90 l 0 90 l h f /N gs",
};
#define N_DE(t) (sizeof(t) / sizeof((t)[0]))

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

typedef struct { char *b; size_t n; } texto;

/* El contenido: tres zonas de puntos seguidos y solapados (un color; dos colores alternos; dentro de un recorte), y en
 * medio puntos con remate cuadrado, que no pintan. Con grande, órdenes sin efecto entre los puntos hasta RELLENO. */
static void contenido(texto *t, const char *forma, const char *neutro, bool grande) {
    char *b = t->b;
    size_t n = (size_t)sprintf(b, "1 J 1 j 0.4 w 0.2 0.4 0.1 RG\n");
    for (int k = 0; k < PUNTOS; k++) {
        const int zona = k * 3 / PUNTOS;
        if (k == PUNTOS / 3) n += (size_t)sprintf(b + n, "2 J 50 50 m 50 50 l S 60 60 0 0 re S 1 J\n");
        if (k == PUNTOS * 2 / 3) n += (size_t)sprintf(b + n, "q 10 60 40 30 re W n 0.7 0 0 RG\n");
        if (zona == 1) n += (size_t)sprintf(b + n, "%s RG\n", k & 1 ? "0 0 1" : "0.9 0.6 0");
        char punto[32];
        sprintf(punto, "%.2f %.2f", 9.0 + 0.13 * (k % 20) + 20.0 * zona, 10.0 + 25.0 * zona + 0.17 * (k / 20 % 7));
        for (const char *p = forma; *p; p++) {
            if (*p == 'P') n += (size_t)sprintf(b + n, "%s", punto);
            else b[n++] = *p;
        }
        n += (size_t)sprintf(b + n, " %s\n", neutro);
        while (grande && n < (size_t)RELLENO / PUNTOS * (size_t)(k + 1)) {
            memcpy(b + n, "0 0 m n\n", 8);
            n += 8;
        }
    }
    t->n = n + (size_t)sprintf(b + n, "Q\n");
}

static void dibujar_pdf(const char *b, size_t n, int hilos, uint8_t *px) {
    char err[256] = "";
    memset(px, 0, LADO * LADO * 4);
    bp_doc *d = bp_open_memory((const uint8_t *)b, n, err, sizeof(err));
    COMPROBAR(d, "bp_open_memory: %s", err);
    if (!d) return;
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px) == 0, "bp_render_page");
    bp_close(d);
}

/* ---- Puntos adelantados ---- */

enum { SALTO = 700001 }; /* los hilos leen el contenido por trozos de 1 MiB: los cambios de vista caen dentro */

static void poner(texto *t, const char *s) {
    const size_t k = strlen(s);
    memcpy(t->b + t->n, s, k);
    t->n += k;
}

/* Un trazo `x y m x y l S`: k elige cómo se escriben sus números y sus blancos, casi siempre como en el anterior. Alguno
 * no es un punto: su segundo vértice o su operador son otros. */
static size_t trazo_escrito(char *b, unsigned k, double x, double y) {
    static const char *const escrituras[] = {
        "%.2f %.2f m\n%.2f %.2f l\nS\n", "%.3f %.2f m %.2f %.4f l S\n", "+%.2f %.2f m +%.3f %.2f l S ",
        "%.2f\r\n%.2f  m\t%.2f %.2f\r\nl  S\r\n", "%09.2f %.2f m %.2f %.2f l S\n", "%.9f %.2f m %.2f %.2f l S\n",
        "%.2f %.7f m %.2f %012.2f l S\n", "%.2f %.2f m%% x\n%.2f %.2f l S%% y\n", "%.2f %.2f m %.2f %.2f l/P MP S\n",
    };
    static const char *const otros[] = {
        "%.2f %.2f m %.2f 1%.2f l S\n", "%.2f %.2f m 1%.2f %.2f l S\n", "%.2f %.2f m -%.2f %.2f l S\n",
        "%.2f %.2f m %.2f %.2f l s\n",  "%.2f %.2f m %.2f %.2f l n\n", "%.2f %.2f m %.2f %.2f m S\n",
        "%.2f %.2f m %.2f %.2f l\n",    "9 %.2f %.2f m %.2f %.2f l S\n", "9 9 m 9 9 l %.2f %.2f m %.2f %.2f l S\n",
    };
    const char *f = k % 2111 == 2110 ? otros[k / 2111 % N_DE(otros)] : escrituras[k / 400 % N_DE(escrituras)];
    if (k % 17 == 16) f = escrituras[k / 17 % N_DE(escrituras)];
    return (size_t)sprintf(b, f, x, y, x, y);
}

/* Puntos en líneas horizontales por toda la página hasta que el texto mide hasta; k numera los puntos. Cada uno es un
 * trazo, y sigue al anterior o (DISPERSOS) cae lejos de él; o son un solo trayecto; o cada uno va en su q ... Q; o los
 * escribe trazo_escrito. */
typedef enum { SEGUIDOS, DISPERSOS, UN_TRAYECTO, CON_Q, ESCRITOS } modo;
static void puntos_hasta(texto *t, size_t hasta, unsigned *k, modo m) {
    while (t->n < hasta) {
        const unsigned i = m == DISPERSOS ? *k * 7919u : *k;
        if (m == ESCRITOS) {
            t->n += trazo_escrito(t->b + t->n, i, 0.7 * (i % 129), 5.0 + 0.21 * (i / 129 % 430));
            (*k)++;
            continue;
        }
        t->n += (size_t)sprintf(t->b + t->n, "%s%.2f %.2f %s\n", m == CON_Q ? "q 1 0 0 1 " : "",
                                5.0 + 0.03 * (i % 3000), 5.0 + 0.21 * (i / 3000 % 430),
                                m == CON_Q ? "cm 0 0 m h S Q" : m == UN_TRAYECTO ? "m h" : "m h S");
        (*k)++;
    }
    if (m == UN_TRAYECTO) poner(t, "S\n");
}

/* La CTM multiplicada por números enormes hasta desbordar, y deshecha a cero: no finita. */
static void ctm_no_finita(texto *t) {
    for (int v = 0; v < 2; v++) {
        poner(t, "1");
        for (int i = 0; i < 250; i++) poner(t, "0");
        poner(t, " 0 0 1 0 0 cm\n");
    }
    poner(t, "0 0 0 1 0 0 cm\n");
}

static const char *const vistas[] = {
    "fija", "CTM distinta en cada trozo", "q y Q anidados", "dos grosores", "CTM degenerada y no finita",
    "puntos dispersos", "un solo trayecto", "fuera de la página", "cada punto en su q ... Q",
    "escritos de muchas maneras",
};

static void contenido_vistas(texto *t, size_t v) {
    unsigned k = 0;
    t->n = 0;
    poner(t, "1 J 1 j 0.3 w 0.2 0.4 0.1 RG\n");
    for (size_t s = 1; t->n < (size_t)RELLENO; s++) {
        const bool par = s % 2 == 0;
        switch (v) {
        case 1: poner(t, "1 0 0 1 0.013 0.007 cm\n"); break;
        case 2:
            if (par) poner(t, "q 0.5 0 0 0.5 20 20 cm q 0.9 0.1 -0.1 0.9 3 1 cm\n");
            else if (s > 1) poner(t, s % 4 == 1 ? "Q Q\n" : "Q 0.7 w Q\n");
            break;
        case 3: poner(t, s % 5 < 3 ? "0.3 w\n" : "0.45 w\n"); break;
        case 4:
            if (s > 1) poner(t, "Q\n");
            poner(t, "q\n");
            if (s % 4 == 1) ctm_no_finita(t);
            if (s % 4 == 2) poner(t, "1 0 0 0 0 0 cm\n");
            if (s % 4 == 3) poner(t, "0 0 0 0 50 50 cm\n");
            break;
        case 5: poner(t, "0.44 w\n"); break;
        case 7: poner(t, par ? "1 0 0 1 9000 0 cm\n" : s > 1 ? "1 0 0 1 -9000 0 cm\n" : "\n"); break;
        default: break;
        }
        /* Con dos vistas, cada una dura varios trozos: se aciertan, se fallan y se vuelven a acertar. */
        const size_t largo = v == 0 || v == 5 || v == 9 ? (size_t)RELLENO : v == 1 ? (size_t)SALTO : v == 6 ? 50000u : 3u * SALTO;
        puntos_hasta(t, t->n + largo < (size_t)RELLENO ? t->n + largo : (size_t)RELLENO, &k,
                     v == 5 ? DISPERSOS : v == 6 ? UN_TRAYECTO : v == 8 ? CON_Q : v == 9 ? ESCRITOS : SEGUIDOS);
    }
}

/* c en un flujo zlib de bloques sin comprimir. */
static size_t zlib_literal(char *b, const char *c, size_t n) {
    size_t w = 0;
    uint32_t s1 = 1, s2 = 0;
    b[w++] = 0x78;
    b[w++] = 0x01;
    for (size_t i = 0; i < n;) {
        const size_t k = n - i < 65535u ? n - i : 65535u;
        b[w++] = i + k == n;
        b[w++] = (char)(k & 255u);
        b[w++] = (char)(k >> 8);
        b[w++] = (char)(~k & 255u);
        b[w++] = (char)(~k >> 8 & 255u);
        memcpy(b + w, c + i, k);
        w += k;
        for (const size_t fin = i + k; i < fin; i++) {
            s1 = (s1 + (uint8_t)c[i]) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
    }
    b[w++] = (char)(s2 >> 8);
    b[w++] = (char)s2;
    b[w++] = (char)(s1 >> 8);
    b[w++] = (char)s1;
    return w;
}

/* Una página con el contenido t en dos flujos Flate, partido entre dos palabras. */
static size_t pdf_de_prueba(char *b, const texto *t) {
    size_t corte = t->n / 4 * 3;
    while (t->b[corte] != ' ') corte++;
    size_t off[6], n = (size_t)sprintf(b, "%%PDF-1.4\n");
    off[1] = n;
    n += (size_t)sprintf(b + n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[2] = n;
    n += (size_t)sprintf(b + n, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    off[3] = n;
    n += (size_t)sprintf(b + n, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [4 0 R 5 0 R]"
                                " /Resources << /ExtGState << /N << /CA 1 /ca 1 >> /Z << /CA 0 /ca 0 >> >> >> >>\nendobj\n");
    for (int i = 4; i < 6; i++) {
        off[i] = n;
        n += (size_t)sprintf(b + n, "%d 0 obj\n<< /Filter /FlateDecode /Length ", i);
        char *largo = b + n;
        n += (size_t)sprintf(b + n, "%010d >>\nstream\n", 0);
        const size_t c = i == 4 ? zlib_literal(b + n, t->b, corte) : zlib_literal(b + n, t->b + corte, t->n - corte);
        char cifras[16];
        sprintf(cifras, "%010zu", c);
        memcpy(largo, cifras, 10);
        n += c;
        n += (size_t)sprintf(b + n, "\nendstream\nendobj\n");
    }
    const size_t xref = n;
    n += (size_t)sprintf(b + n, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 1; i < 6; i++) n += (size_t)sprintf(b + n, "%010zu 00000 n \n", off[i]);
    return n + (size_t)sprintf(b + n, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
}

int main(void) {
    static uint8_t ref[LADO * LADO * 4], px[LADO * LADO * 4];
    char *b = (char *)malloc(RELLENO + (1u << 20));
    texto t = {(char *)malloc(RELLENO + (1u << 20)), 0};
    if (!b || !t.b) return 1;
    contenido(&t, formas[0], "", false);
    dibujar_pdf(b, pdf_de_prueba(b, &t), 1, ref);
    size_t tinta = 0;
    for (size_t i = 0; i < sizeof(ref); i += 4) tinta += ref[i] < 200 || ref[i + 1] < 200 || ref[i + 2] < 200;
    COMPROBAR(tinta > 40, "el dibujo de referencia solo tiene %zu píxeles con tinta", tinta);
    for (size_t f = 0; f < N_DE(formas); f++) {
        for (size_t k = 0; k < N_DE(neutros); k++) {
            if (f != 0 && k != 0 && k != 1 + f % (N_DE(neutros) - 1)) continue;
            size_t n = 0;
            for (int r = 0; r < 3; r++) { /* corto; grande con 1 y con 8 hilos */
                if (r < 2) {
                    contenido(&t, formas[f], neutros[k], r > 0);
                    n = pdf_de_prueba(b, &t);
                }
                dibujar_pdf(b, n, r == 1 ? 1 : 8, px);
                size_t dif = 0;
                for (size_t i = 0; i < sizeof(ref); i++) dif += ref[i] != px[i];
                COMPROBAR(dif == 0, "«%s» con «%s», %s: %zu bytes distintos", formas[f], neutros[k],
                          r == 0 ? "corto" : r == 1 ? "grande, 1 hilo" : "grande, 8 hilos", dif);
            }
        }
    }
    for (size_t v = 0; v < N_DE(vistas); v++) {
        contenido_vistas(&t, v);
        const size_t n = pdf_de_prueba(b, &t);
        dibujar_pdf(b, n, 1, ref);
        tinta = 0;
        for (size_t i = 0; i < sizeof(ref); i += 4) tinta += ref[i] < 200;
        COMPROBAR(tinta > 1000, "%s: solo %zu píxeles con tinta", vistas[v], tinta);
        for (int hilos = 4; hilos <= 8; hilos += 4) {
            dibujar_pdf(b, n, hilos, px);
            size_t dif = 0;
            for (size_t i = 0; i < sizeof(ref); i++) dif += ref[i] != px[i];
            COMPROBAR(dif == 0, "%s, %d hilos: %zu bytes distintos", vistas[v], hilos, dif);
        }
    }
    free(t.b);
    free(b);
    printf("puntos: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
