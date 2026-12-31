/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las filas de una región genérica de JBIG2 (Kripta Studios; ITU-T T.88, 6.2 y anexo E): con las cuatro plantillas y
 * anchos de todas clases, salen los mismos píxeles, los mismos contextos y el mismo punto del flujo que descodificando
 * cada píxel por su cuenta, como lo cuenta la norma. Los datos alternan bytes al azar, que dan manchas, y rachas de
 * bytes altos, que dan fondos lisos largos; también hay datos que se acaban antes de tiempo. Y un mapa de bits puesto
 * encima de otro, con cada operador y también saliéndose por los lados, queda como poniéndolo píxel a píxel. Sale con 0 si
 * todo va bien. */
#include "prueba.h"

#define kripta_jbig2 jbig2_de_prueba
#define kripta_jbig2_g jbig2_g_de_prueba
#define kripta_jbig2_glob_vale glob_vale_de_prueba
#define kripta_jbig2_glob_bytes glob_bytes_de_prueba
#define kripta_jbig2_glob_soltar glob_soltar_de_prueba
#include "imagen/kripta_jbig2.c"

static uint32_t azar = 1;

static uint32_t al_azar(void) {
    azar ^= azar << 13;
    azar ^= azar >> 17;
    azar ^= azar << 5;
    return azar;
}

/* El contexto, píxel a píxel: n2 de la fila y - 2, n1 de la y - 1 y n0 de la actual. */
static uint32_t contexto(const j2_plantilla *pl, const j2_bm *m, int x, int y) {
    uint32_t k = 0;
    for (int i = pl->n2 - 1; i >= 0; i--) k = k << 1 | j2_px(m, x + pl->a2 - i, y - 2);
    for (int i = pl->n1 - 1; i >= 0; i--) k = k << 1 | j2_px(m, x + pl->a1 - i, y - 1);
    for (int i = pl->n0; i > 0; i--) k = k << 1 | j2_px(m, x - i, y);
    return k;
}

static void despacio(mq_dec *mq, uint8_t *cx, const j2_plantilla *pl, bool tpgd, j2_bm *m) {
    uint32_t ltp = 0;
    for (int y = 0; y < m->h; y++) {
        if (tpgd) ltp ^= mq_bit(mq, &cx[pl->sltp]);
        for (int x = 0; x < m->w; x++) {
            const uint32_t d = ltp ? j2_px(m, x, y - 1) : mq_bit(mq, &cx[contexto(pl, m, x, y)]);
            m->b[(size_t)y * m->paso + (size_t)(x >> 3)] |= (uint8_t)(d << (7 - (x & 7)));
        }
    }
}

static void llenar_al_azar(j2_bm *m) {
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++)
            m->b[(size_t)y * m->paso + (size_t)(x >> 3)] |= (uint8_t)((al_azar() >> 9 & 1u) << (7 - (x & 7)));
}

/* Cuántas composiciones salen mal. */
static int componer(j2_ctx *c) {
    int malas = 0;
    for (int vez = 0; vez < 6000; vez++) {
        const uint32_t dw = 1 + al_azar() % 300u, dh = 1 + al_azar() % 12u;
        const uint32_t sw = 1 + al_azar() % (vez % 2 ? 300u : 30u), sh = 1 + al_azar() % 12u;
        j2_bm *d = j2_bm_nuevo(c, dw, dh), *s = j2_bm_nuevo(c, sw, sh);
        if (!d || !s) return 1;
        j2_bm *b = j2_bm_nuevo(c, d->w, d->h);
        if (!b) return 1;
        llenar_al_azar(d);
        llenar_al_azar(s);
        memcpy(b->b, d->b, d->paso * (size_t)d->h);
        const int x = (int)(al_azar() % (uint32_t)(d->w + s->w + 20)) - s->w - 10, y = (int)(al_azar() % 30u) - 14;
        const int op = (int)(al_azar() % 5u);
        const bool bien = j2_componer(c, d, s, x, y, op);
        for (int j = 0; j < s->h; j++) {
            for (int i = 0; i < s->w; i++) {
                if (x + i < 0 || x + i >= b->w || y + j < 0 || y + j >= b->h) continue;
                uint8_t *o = &b->b[(size_t)(y + j) * b->paso + (size_t)((x + i) >> 3)];
                const int bit = 7 - ((x + i) & 7);
                const uint32_t v = j2_op(op, *o >> bit & 1, (uint8_t)j2_px(s, i, j)) & 1u;
                *o = (uint8_t)((*o & ~(1u << bit)) | v << bit);
            }
        }
        if (!bien || memcmp(b->b, d->b, d->paso * (size_t)d->h)) {
            printf("MAL componer %d x %d en (%d, %d) de %d x %d, operador %d\n", s->w, s->h, x, y, d->w, d->h, op);
            malas++;
        }
        j2_soltar(c, d);
        j2_soltar(c, s);
        j2_soltar(c, b);
    }
    return malas;
}

/* La tercera fila de un mapa blanco, o negro, con hasta tres píxeles del otro color en cada una de las dos de arriba, o solo en
 * una, y los contextos ya hechos al fondo: el salto tiene que mirar las dos. Cuántas salen mal. */
static int sueltos(j2_ctx *c) {
    static uint8_t datos[400], cx1[65536], cx2[65536];
    int malas = 0;
    for (int vez = 0; vez < 20000; vez++) {
        const j2_plantilla *pl = &j2_gen[al_azar() % 4u];
        const uint32_t w = 1 + al_azar() % (vez % 8 ? 300u : 3000u), cuales = al_azar() % 4u;
        j2_bm *a = j2_bm_nuevo(c, w, 3), *b = j2_bm_nuevo(c, w, 3);
        if (!a || !b) return 1;
        const bool negro = vez & 1;
        for (uint32_t y = 0; y < 2; y++) {
            for (uint32_t x = 0; negro && x < w; x++) a->b[y * a->paso + (x >> 3)] |= (uint8_t)(0x80u >> (x & 7u));
            for (uint32_t k = cuales >> y & 1u ? 1 + al_azar() % 3u : 0; k > 0; k--) {
                const uint32_t x = al_azar() % w;
                a->b[y * a->paso + (x >> 3)] ^= (uint8_t)(0x80u >> (x & 7u));
            }
        }
        memcpy(b->b, a->b, a->paso * 3u);
        for (size_t i = 0; i < sizeof(datos); i++) datos[i] = (uint8_t)(al_azar() % 4u ? 0xF0u + al_azar() % 15u : al_azar() >> 9);
        memset(cx1, 0, sizeof(cx1));
        if (negro) memset(cx1, (int)(2u * (al_azar() % 46u) + 1u), sizeof(cx1));
        cx1[negro ? (1u << (pl->n0 + pl->n1 + pl->n2)) - 1u : 0] = (uint8_t)(2u * (al_azar() % 46u) + (negro != (al_azar() % 8u == 0)));
        memcpy(cx2, cx1, sizeof(cx1));
        mq_dec q1, q2;
        mq_iniciar(&q1, datos, al_azar() % 400u);
        q2 = q1;
        j2_gen_norma(&q1, cx1, pl, a, a->b + 2 * a->paso, a->b + a->paso, a->b);
        for (int x = 0; x < b->w; x++)
            b->b[2 * b->paso + (size_t)(x >> 3)] |= (uint8_t)(mq_bit(&q2, &cx2[contexto(pl, b, x, 2)]) << (7 - (x & 7)));
        malas += memcmp(a->b, b->b, a->paso * 3u) || memcmp(cx1, cx2, sizeof(cx1)) || q1.p != q2.p || q1.a != q2.a || q1.c != q2.c ||
                 q1.ct != q2.ct;
        j2_soltar(c, a);
        j2_soltar(c, b);
    }
    if (malas) printf("MAL %d filas con tinta suelta arriba\n", malas);
    return malas;
}

enum { DATOS = 6000 };

int main(void) {
    static uint8_t datos[DATOS], cx1[65536], cx2[65536];
    static const int anchos[] = {1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 33, 64, 65, 127, 200, 1000, 2551};
    j2_ctx c = {(size_t)1 << 30, (int64_t)1 << 40, false};
    int malas = componer(&c), blancas = 0, negros = 0;
    malas += sueltos(&c);
    for (int vez = 0; vez < 40; vez++) {
        for (size_t i = 0; i < DATOS;) { /* tramos: al azar o altos */
            const bool alto = al_azar() % 3u != 0;
            for (uint32_t n = 1 + al_azar() % (alto ? 60u : 12u); n > 0 && i < DATOS; n--, i++)
                datos[i] = (uint8_t)(alto ? 0xF0u + al_azar() % 15u : al_azar() >> 11);
        }
        for (size_t a = 0; a < sizeof(anchos) / sizeof(anchos[0]); a++) {
            const int t = (int)(al_azar() % 4u), alto = anchos[a] > 500 ? 60 : 90;
            const bool tpgd = al_azar() % 4u == 0;
            const size_t n = al_azar() % 3u ? DATOS : al_azar() % 200u;
            j2_bm *m1 = j2_bm_nuevo(&c, anchos[a], alto), *m2 = j2_bm_nuevo(&c, anchos[a], alto);
            if (!m1 || !m2) return 2;
            mq_dec q1, q2;
            mq_iniciar(&q1, datos, n);
            mq_iniciar(&q2, datos, n);
            memset(cx1, 0, sizeof(cx1));
            memset(cx2, 0, sizeof(cx2));
            const bool bien = j2_generica(&c, &q1, cx1, t, tpgd, j2_gen[t].at, NULL, m1);
            despacio(&q2, cx2, &j2_gen[t], tpgd, m2);
            const size_t largo = m1->paso * (size_t)alto;
            if (!bien || memcmp(m1->b, m2->b, largo) || memcmp(cx1, cx2, sizeof(cx1)) || q1.p != q2.p || q1.a != q2.a ||
                q1.c != q2.c || q1.ct != q2.ct) {
                printf("MAL plantilla %d, %d x %d, tpgd %d, %zu bytes\n", t, anchos[a], alto, tpgd, n);
                malas++;
            }
            for (int y = 0; y < alto; y++) {
                bool vacia = true;
                for (size_t i = 0; i < m2->paso; i++) vacia = vacia && !m2->b[(size_t)y * m2->paso + i];
                if (vacia) blancas++;
                else negros++;
            }
            j2_soltar(&c, m1);
            j2_soltar(&c, m2);
        }
    }
    printf("filas en blanco %d, con tinta %d, fallos %d\n", blancas, negros, malas);
    if (blancas < 1000 || negros < 1000) return 3; /* la prueba tiene que ver de las dos */
    return malas ? 1 : 0;
}
