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
#include "prueba.h"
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

/* El contenido: tres zonas de puntos seguidos y solapados (un color; dos colores alternos; dentro de un recorte), y en
 * medio puntos con remate cuadrado, que no pintan. Con grande, órdenes sin efecto entre los puntos hasta RELLENO. */
static void contenido(texto *t, const char *forma, const char *neutro, bool grande) {
    t->n = 0;
    poner(t, "1 J 1 j 0.4 w 0.2 0.4 0.1 RG\n");
    for (int k = 0; k < PUNTOS; k++) {
        const int zona = k * 3 / PUNTOS;
        if (k == PUNTOS / 3) poner(t, "2 J 50 50 m 50 50 l S 60 60 0 0 re S 1 J\n");
        if (k == PUNTOS * 2 / 3) poner(t, "q 10 60 40 30 re W n 0.7 0 0 RG\n");
        if (zona == 1) poner(t, "%s RG\n", k & 1 ? "0 0 1" : "0.9 0.6 0");
        for (const char *p = forma; *p; p++) {
            if (*p != 'P') anadir(t, p, 1);
            else poner(t, "%.2f %.2f", 9.0 + 0.13 * (k % 20) + 20.0 * zona, 10.0 + 25.0 * zona + 0.17 * (k / 20 % 7));
        }
        poner(t, " %s\n", neutro);
        while (grande && t->n < (size_t)RELLENO / PUNTOS * (size_t)(k + 1)) anadir(t, "0 0 m n\n", 8);
    }
    poner(t, "Q\n");
}

static void pintar(const pdf *p, int hilos, uint8_t *px) {
    memset(px, 0, LADO * LADO * 4);
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
}

/* ---- Puntos adelantados ---- */

enum { SALTO = 700001 }; /* los hilos leen el contenido por trozos de 1 MiB: los cambios de vista caen dentro */

/* Un trazo `x y m x y l S`: k elige cómo se escriben sus números y sus blancos, casi siempre como en el anterior. Alguno
 * no es un punto: su segundo vértice o su operador son otros. */
static size_t trazo_escrito(char b[128], unsigned k, double x, double y) {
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
    return (size_t)snprintf(b, 128, f, x, y, x, y);
}

/* Puntos en líneas horizontales por toda la página hasta que el texto mide hasta; k numera los puntos. Cada uno es un
 * trazo, y sigue al anterior o (DISPERSOS) cae lejos de él; o son un solo trayecto; o cada uno va en su q ... Q; o los
 * escribe trazo_escrito. */
typedef enum { SEGUIDOS, DISPERSOS, UN_TRAYECTO, CON_Q, ESCRITOS } modo;
static void puntos_hasta(texto *t, size_t hasta, unsigned *k, modo m) {
    while (t->n < hasta) {
        const unsigned i = m == DISPERSOS ? *k * 7919u : *k;
        if (m == ESCRITOS) {
            char trazo[128];
            anadir(t, trazo, trazo_escrito(trazo, i, 0.7 * (i % 129), 5.0 + 0.21 * (i / 129 % 430)));
            (*k)++;
            continue;
        }
        poner(t, "%s%.2f %.2f %s\n", m == CON_Q ? "q 1 0 0 1 " : "", 5.0 + 0.03 * (i % 3000), 5.0 + 0.21 * (i / 3000 % 430),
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

/* El contenido, en dos flujos Flate partidos por un blanco. */
static pdf pdf_de_prueba(const texto *t) {
    size_t corte = t->n / 4 * 3;
    while (t->b[corte] != ' ') corte++;
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [4 0 R 5 0 R]"
                   " /Resources << /ExtGState << /N << /CA 1 /ca 1 >> /Z << /CA 0 /ca 0 >> >> >> >>");
    for (int i = 0; i < 2; i++) {
        texto z = i == 0 ? zlib_sin_comprimir(t->b, corte) : zlib_sin_comprimir(t->b + corte, t->n - corte);
        pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
        free(z.b);
    }
    pdf_acabar(&p);
    return p;
}

/* El mismo dibujo con lectura en serie y por trozos: dentro de cada estado se alternan
 * puntos menores, iguales y mayores que un píxel. Hay superposición, sucesiones de puntos
 * independientes, un trayecto con varios puntos, recorte, giro, reflexión y cambio de escala. */
static void discos_sueltos(texto *t, bool largo) {
    static const char *const matrices[] = {
        "", "0 1 -1 0 100 0 cm", "-1 0 0 1 100 0 cm", "0.8 -0.6 0.6 0.8 -20 40 cm",
        "0.75 0 0 1.25 10 -12.5 cm", "0.5 0 0 0.5 35 15 cm",
    };
    static const char *const grosores[] = {"0.15", "0.5", "1.25", "2.6", "0", "0.42", "1"};
    char blanco[512];
    memset(blanco, ' ', sizeof(blanco));
    t->n = 0;
    for (size_t j = 0; j < N_DE(matrices); j++) {
        poner(t, "q 1 J %s 9 10 80 77 re W n\n", matrices[j]);
        for (int i = 0; i < 384; i++) {
            if (largo) for (int z = 0; z < 8; z++) anadir(t, blanco, sizeof(blanco));
            const double x = 5.125 + (151 * i % 811) * 0.11, y = 7.25 + (83 * i % 557) * 0.15;
            poner(t, "%s w 0.%03d 0.%03d 0.%03d RG %.4f %.4f m %.4f %.4f l S\n",
                  grosores[i % N_DE(grosores)], (43 * i) % 941, (281 * i) % 997, (89 * i) % 977, x, y, x, y);
            if (i % 5 == 0) poner(t, "%.4f %.4f m h S 55 42 m 55 42 l S\n", x + 0.5, y);
            if (i % 23 == 0) poner(t, "20 30 m h 40 50 m h S 0 J 12 22 m 12 22 l S 1 J\n");
        }
        poner(t, "Q\n");
    }
}

int main(void) {
    static uint8_t ref[LADO * LADO * 4], px[LADO * LADO * 4];
    texto t = {0};
    contenido(&t, formas[0], "", false);
    pdf doc = pdf_de_prueba(&t);
    pintar(&doc, 1, ref);
    size_t tinta = 0;
    for (size_t i = 0; i < sizeof(ref); i += 4) tinta += ref[i] < 200 || ref[i + 1] < 200 || ref[i + 2] < 200;
    COMPROBAR(tinta > 40, "el dibujo de referencia solo tiene %zu píxeles con tinta", tinta);
    for (size_t f = 0; f < N_DE(formas); f++) {
        for (size_t k = 0; k < N_DE(neutros); k++) {
            if (f != 0 && k != 0 && k != 1 + f % (N_DE(neutros) - 1)) continue;
            for (int r = 0; r < 3; r++) { /* corto; grande con 1 y con 8 hilos */
                if (r < 2) {
                    contenido(&t, formas[f], neutros[k], r > 0);
                    pdf_liberar(&doc);
                    doc = pdf_de_prueba(&t);
                }
                pintar(&doc, r == 1 ? 1 : 8, px);
                size_t dif = 0;
                for (size_t i = 0; i < sizeof(ref); i++) dif += ref[i] != px[i];
                COMPROBAR(dif == 0, "«%s» con «%s», %s: %zu bytes distintos", formas[f], neutros[k],
                          r == 0 ? "corto" : r == 1 ? "grande, 1 hilo" : "grande, 8 hilos", dif);
            }
        }
    }
    for (size_t v = 0; v < N_DE(vistas); v++) {
        contenido_vistas(&t, v);
        pdf_liberar(&doc);
        doc = pdf_de_prueba(&t);
        pintar(&doc, 1, ref);
        tinta = 0;
        for (size_t i = 0; i < sizeof(ref); i += 4) tinta += ref[i] < 200;
        COMPROBAR(tinta > 1000, "%s: solo %zu píxeles con tinta", vistas[v], tinta);
        for (int hilos = 4; hilos <= 8; hilos += 4) {
            pintar(&doc, hilos, px);
            size_t dif = 0;
            for (size_t i = 0; i < sizeof(ref); i++) dif += ref[i] != px[i];
            COMPROBAR(dif == 0, "%s, %d hilos: %zu bytes distintos", vistas[v], hilos, dif);
        }
    }
    for (int grande = 0; grande <= 1; grande++) {
        discos_sueltos(&t, grande != 0);
        pdf_liberar(&doc);
        doc = pdf_de_prueba(&t);
        if (!grande) pintar(&doc, 1, ref);
        for (int h = 1; h <= 8; h *= 8) {
            pintar(&doc, h, px);
            size_t dif = 0, tinta_disco = 0;
            for (size_t i = 0; i < sizeof(ref); i++) {
                dif += ref[i] != px[i];
                tinta_disco += px[i] < 200;
            }
            COMPROBAR(tinta_disco > 5000 && dif == 0, "discos, largo %d, %d hilos: %zu con tinta, %zu distintos",
                      grande, h, tinta_disco, dif);
        }
    }
    free(t.b);
    pdf_liberar(&doc);
    return resultado("puntos");
}
