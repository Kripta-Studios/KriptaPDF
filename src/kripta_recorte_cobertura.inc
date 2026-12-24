/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recorte con su cobertura para los sombreados (Kripta Studios). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Incluido por
 * bp_render.c antes de bp_gstate_clip_soltar.
 *
 * Lo que pinta un objeto es su forma cortada con el trayecto de recorte (ISO 32000-1, 8.5.4), y en el borde esa forma se puede
 * dar como la fracción cubierta de cada píxel (11.3.7.2, nota 1), que es lo que se hace al rellenar. La máscara de recorte es
 * binaria: un píxel entra entero o no entra. En la textura de un formulario, que se reduce y se compone muchas veces, ese
 * borde a escalones ya no se arregla después.
 *
 * Aquí se guarda la cobertura del último recorte de una textura y, si lo que pinta es un sombreado, se le da en lugar de la
 * máscara. Los demás objetos siguen con la máscara. Solo vale si no había otro recorte. La máscara sale de la cobertura, así
 * que el trayecto se barre una vez; a los recortes que tienen un camino más corto (los rectángulos) se les apunta el trayecto
 * y se barre si llega un sombreado.
 *
 * Un degradado partido en piezas contiguas comparte bordes. Si dos de ellas, S y T, cubren s y c de un píxel cuyo fondo es B,
 * componerlas como independientes da c T + (1 - c) (s S + (1 - s) B): con c = 1 - s se ve el fondo por una junta que con la
 * máscara no estaba. Como no se solapan, lo que toca es s S + c T + (1 - s - c) B. Por eso, en los píxeles que un sombreado
 * cubre a medias, se guarda B y lo que quedó, D. La pieza siguiente se pinta con su cobertura, como cualquiera, y luego se le
 * suma lo que falta, c (D - B). Si se solapan (s + c > 1), de B no se quita más que lo que queda.
 *
 * Si el trayecto es el mismo que el de la última pieza (un degradado y encima un brillo), la tapa a ella y a nada más: fuera
 * de esa forma sigue lo que había, R, que también se guarda.
 *
 * Eso es por capas: cuando un píxel se llena, o lo ha tocado otro objeto y ya no vale D, la pieza que venga empieza otra.
 *
 * El registro es del contenido que se está interpretando: los que se interpretan dentro (formularios, máscaras suaves) lo
 * apartan al entrar y lo devuelven al salir. Su memoria se guarda de un recorte a otro, y de ella solo se toca la caja del
 * trayecto: el coste es el de lo que se recorta, no el de la textura. */

#define BP_RC_PUNTOS 65536 /* con más, la máscara */
#define BP_RC_BORDES 4096  /* y con más filas de borde que éstas y un borde cada 16 píxeles de la caja: costaría más que pintar */
#define BP_RC_LEJOS 1e9     /* y con puntos más lejos que esto, en píxeles: el barrido redondea y se saldría de la caja */
#define BP_RC_MEDIOS 131072 /* y con más píxeles a medias en el contenido: unos 8 MB */
#define BP_RC_LLENO 0.985f /* las coberturas van en 255 partes y cada pieza redondea la suya */

/* Un píxel cubierto a medias, con colores premultiplicados: el fondo b, lo que quedó, d, y lo que hay fuera de la última pieza,
 * r; cuánto de él llevan cubierto las piezas de la capa (0: ninguna), cuánto pesan en d, que con opacidad es menos, y qué
 * trayecto fue la última. */
typedef struct {
    float b[4], d[4], r[4];
    float cubierto, peso;
    uint32_t pieza;
} bp_rc_px;

typedef struct {
    const uint8_t *mask; /* la máscara que dejó ese recorte; NULL: nada apuntado */
    bp_path ruta;        /* su trayecto, si está sin barrer */
    bp_mat ctm;
    bool even_odd;
    bool barrida, vale;  /* cob es su cobertura; y ya está la lista de medios */
    bool negada;         /* es de los que se quedan con la máscara */
    int w, h;
    int caja[4];         /* [x0, y0, x1, y1): fuera, la cobertura es 0 */
    uint8_t *cob;        /* la cobertura, w x h; a 0 si no hay ninguna barrida */
    uint64_t firma;      /* del trayecto apuntado */
    uint64_t ultima;     /* del último que llevó cobertura a un sombreado, y su número: el mismo si se repite */
    uint32_t pieza;
    uint32_t *lugar;     /* por píxel, 1 + su sitio en px (0: no tiene) */
    bp_rc_px *px;
    size_t n, cap;
    uint32_t *medios;    /* los píxeles que el recorte apuntado cubre a medias */
    size_t n_medios, cap_medios;
} bp_rc_registro;

static _Thread_local bp_rc_registro bp_rc;
static _Thread_local bool bp_rc_primero; /* el recorte que se está aplicando es de los que se guardan */

/* Deja cob a 0 y la lista vacía. */
static void bp_rc_limpiar(void) {
    const int *c = bp_rc.caja;
    for (int y = c[1]; y < c[3]; y++) {
        memset(bp_rc.cob + (size_t)y * (size_t)bp_rc.w + (size_t)c[0], 0, (size_t)(c[2] - c[0]));
    }
    bp_rc.n_medios = 0;
}

/* Olvida el recorte apuntado. */
static void bp_rc_olvidar(void) {
    if (!bp_rc.mask) return;
    if (bp_rc.barrida) bp_rc_limpiar();
    if (bp_rc.ruta.pts) {
        bp_path_free(&bp_rc.ruta);
        memset(&bp_rc.ruta, 0, sizeof(bp_rc.ruta));
    }
    bp_rc.mask = NULL;
    bp_rc.barrida = bp_rc.vale = bp_rc.negada = false;
}

/* Al empezar a interpretar un contenido: aparta el registro del que lo contiene. */
static inline bp_rc_registro bp_rc_apartar(void) {
    const bp_rc_registro r = bp_rc;
    if (r.w) memset(&bp_rc, 0, sizeof(bp_rc));
    return r;
}

/* Deja el registro vacío, sin su memoria. */
static void bp_rc_vaciar(void) {
    bp_path_free(&bp_rc.ruta);
    free(bp_rc.cob);
    free(bp_rc.lugar);
    free(bp_rc.px);
    free(bp_rc.medios);
    memset(&bp_rc, 0, sizeof(bp_rc));
}

/* Al acabar: suelta el suyo y devuelve el apartado. */
static inline void bp_rc_devolver(const bp_rc_registro *r) {
    if (bp_rc.w) bp_rc_vaciar();
    if (r->w) bp_rc = *r;
}

/* La máscara mask se suelta, o se va a escribir por otro camino. */
static inline void bp_rc_soltar(const uint8_t *mask) {
    if (bp_rc.mask && bp_rc.mask == mask) bp_rc_olvidar();
}

/* Un número para el trayecto y su matriz: el mismo si se repite. */
static uint64_t bp_rc_firmar(const bp_path *path, bp_mat m, bool even_odd) {
    uint64_t f = even_odd ? 3u : 5u, v;
    const struct { const void *p; size_t n; } t[3] = {{&m, sizeof(m)}, {path->pts, (size_t)path->pt_len * sizeof(bp_pt)},
                                                      {path->subs, (size_t)path->sub_len * sizeof(bp_subpath)}};
    for (int k = 0; k < 3; k++) {
        for (size_t i = 0; i + 8 <= t[k].n; i += 8) {
            memcpy(&v, (const uint8_t *)t[k].p + i, 8);
            f = (f ^ v) * 0x9E3779B97F4A7C15u;
            f ^= f >> 32;
        }
    }
    return f;
}

/* La caja de path en bp_rc.caja; false si no lleva cobertura: demasiados puntos o bordes, o puntos demasiado lejos. */
static bool bp_rc_encajar(const bp_path *path, bp_mat m) {
    if (path->pt_len <= 0 || path->pt_len > BP_RC_PUNTOS || path->sub_len <= 0) return false;
    const double w = bp_rc.w, h = bp_rc.h;
    double x0 = w, x1 = 0.0, y0 = h, y1 = 0.0, bordes = 0.0; /* la caja, y las filas que cruza cada borde, sumadas */
    for (int i = 0; i < path->sub_len; i++) {
        const bp_subpath *u = &path->subs[i];
        const bp_pt *q = &path->pts[u->start];
        double antes = 0.0;
        for (int j = 0; j < BP_SUB_COUNT(u); j++) {
            double x = m.a * q[j].x + m.c * q[j].y + m.e, y = m.b * q[j].x + m.d * q[j].y + m.f;
            if (!(fabs(x) <= BP_RC_LEJOS && fabs(y) <= BP_RC_LEJOS)) return false; /* tampoco si no es un número */
            x = fmin(fmax(x, 0.0), w);
            y = fmin(fmax(y, 0.0), h);
            x0 = fmin(x0, x);
            x1 = fmax(x1, x);
            y0 = fmin(y0, y);
            y1 = fmax(y1, y);
            if (j > 0) bordes += fabs(y - antes);
            antes = y;
        }
    }
    int *c = bp_rc.caja; /* con un píxel de margen para el redondeo */
    c[0] = x0 > 1.0 ? (int)x0 - 1 : 0;
    c[1] = y0 > 1.0 ? (int)y0 - 1 : 0;
    c[2] = x1 < w - 2.0 ? (int)x1 + 2 : bp_rc.w;
    c[3] = y1 < h - 2.0 ? (int)y1 + 2 : bp_rc.h;
    if (c[0] > c[2]) c[0] = c[2];
    if (c[1] > c[3]) c[1] = c[3];
    return bordes <= BP_RC_BORDES + 0.0625 * (double)(c[2] - c[0]) * (double)(c[3] - c[1]);
}

/* Deja en cob la cobertura de path, que ya tiene su caja. */
static bool bp_rc_barrer(const bp_path *path, bp_mat m, bool even_odd, int num_threads) {
    if (!bp_rc.cob) bp_rc.cob = (uint8_t *)calloc((size_t)bp_rc.w * (size_t)bp_rc.h, 1);
    if (!bp_rc.cob) return false;
    bp_rast_cobertura(path, m, even_odd, bp_rc.cob, bp_rc.w, bp_rc.h, num_threads);
    bp_rc.barrida = true;
    return true;
}

static void bp_rc_talla(int w, int h) {
    if (bp_rc.w == w && bp_rc.h == h) return;
    bp_rc_vaciar();
    bp_rc.w = w;
    bp_rc.h = h;
}

/* 255 donde la cobertura llega a la mitad (128: ver bp_rast_cobertura), 0 donde no. */
static void bp_rc_mitad(uint8_t *restrict mask, const uint8_t *restrict cob, size_t n) {
    for (size_t i = 0; i < n; i++) mask[i] = (uint8_t)-(cob[i] >> 7);
}

/* Recorta la máscara propia y nueva de gs (255 en su caja) con path, por su cobertura. Si devuelve false no la ha tocado. */
static bool bp_rc_recortar(bp_gstate *gs, const bp_path *path, bool even_odd, int w, int h, int num_threads) {
    bp_rc_talla(w, h);
    if (gs->clip_caja_de != gs->clip_mask || !bp_rc_encajar(path, gs->ctm) || !bp_rc_barrer(path, gs->ctm, even_odd, num_threads)) {
        bp_rc.negada = true;
        return false;
    }
    const int *c = gs->clip_caja, *d = bp_rc.caja; /* fuera de d no hay cobertura */
    const int x0 = d[0] > c[0] ? d[0] : c[0], x1 = d[2] < c[2] ? d[2] : c[2];
    for (int y = c[1]; y < c[3]; y++) {
        uint8_t *mask = gs->clip_mask + (size_t)y * (size_t)w;
        if (y < d[1] || y >= d[3] || x0 >= x1) {
            memset(mask + c[0], 0, (size_t)(c[2] - c[0]));
            continue;
        }
        memset(mask + c[0], 0, (size_t)(x0 - c[0]));
        bp_rc_mitad(mask + x0, bp_rc.cob + (size_t)y * (size_t)w + x0, (size_t)(x1 - x0));
        memset(mask + x1, 0, (size_t)(c[2] - x1));
    }
    return true;
}

/* gs acaba de recortar con path una superficie de w × h que no tenía recorte. */
static void bp_rc_apuntar(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h) {
    bp_path_asentar(path);
    bp_rc_talla(w, h);
    if (bp_rc.negada || !gs->clip_mask) {
        bp_rc.negada = false;
        return;
    }
    if (!bp_rc.barrida) {
        if (!bp_rc_encajar(path, gs->ctm)) return;
        bp_path r;
        bp_path_init(&r);
        r.pts = (bp_pt *)malloc((size_t)path->pt_len * sizeof(bp_pt));
        r.subs = (bp_subpath *)malloc((size_t)path->sub_len * sizeof(bp_subpath));
        if (!r.pts || !r.subs) {
            free(r.pts);
            free(r.subs);
            return;
        }
        memcpy(r.pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
        memcpy(r.subs, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
        r.pt_len = r.pt_cap = path->pt_len;
        r.sub_len = r.sub_cap = path->sub_len;
        bp_rc.ruta = r;
        bp_rc.ctm = gs->ctm;
        bp_rc.even_odd = even_odd;
    }
    bp_rc.mask = gs->clip_mask;
    bp_rc.firma = bp_rc_firmar(path, gs->ctm, even_odd);
}

/* Apunta el píxel i; false si ya no cabe. */
static bool bp_rc_medio(uint32_t i) {
    if (bp_rc.n + bp_rc.n_medios >= BP_RC_MEDIOS) return false;
    if (bp_rc.n_medios == bp_rc.cap_medios) {
        const size_t cap = bp_rc.cap_medios ? 2u * bp_rc.cap_medios : 1024u;
        uint32_t *m = (uint32_t *)realloc(bp_rc.medios, cap * sizeof(*m));
        if (!m) return false;
        bp_rc.medios = m;
        bp_rc.cap_medios = cap;
    }
    bp_rc.medios[bp_rc.n_medios++] = i;
    return true;
}

/* Los píxeles que el recorte apuntado cubre a medias, a la lista; false si no caben. */
static bool bp_rc_listar(void) {
    const int *c = bp_rc.caja;
    for (int y = c[1]; y < c[3]; y++) {
        const size_t fin = (size_t)y * (size_t)bp_rc.w + (size_t)c[2];
        for (size_t i = fin - (size_t)(c[2] - c[0]); i < fin;) {
            uint64_t v;
            if (i + 8 <= fin) {
                memcpy(&v, bp_rc.cob + i, 8);
                if (v == 0u || v == UINT64_MAX) {
                    i += 8;
                    continue;
                }
            }
            for (const size_t t = i + 8 < fin ? i + 8 : fin; i < t; i++) {
                if (bp_rc.cob[i] != 0 && bp_rc.cob[i] != 255 && !bp_rc_medio((uint32_t)i)) return false;
            }
        }
    }
    return true;
}

static inline void bp_rc_leer(const bp_surface *surf, size_t i, float p[4]) {
    memcpy(p, &surf->rgba[4 * i], 4 * sizeof(float));
    if (!surf->premul) for (int k = 0; k < 3; k++) p[k] *= p[3];
}

/* Antes del primer sombreado del recorte apuntado: en cada píxel a medias, sigue con la capa o empieza otra. */
static void bp_rc_antes(const bp_surface *surf) {
    if (!bp_rc.lugar) bp_rc.lugar = (uint32_t *)calloc((size_t)bp_rc.w * (size_t)bp_rc.h, sizeof(uint32_t));
    if (bp_rc.n + bp_rc.n_medios > bp_rc.cap) {
        const size_t dos = 2u * bp_rc.cap + bp_rc.n_medios, tope = BP_RC_MEDIOS + bp_rc.n_medios, cap = dos < tope ? dos : tope;
        bp_rc_px *q = (bp_rc_px *)realloc(bp_rc.px, cap * sizeof(*q));
        if (q) {
            bp_rc.px = q;
            bp_rc.cap = cap;
        }
    }
    if (!bp_rc.lugar || bp_rc.n + bp_rc.n_medios > bp_rc.cap) {
        bp_rc.n_medios = 0;
        return;
    }
    for (size_t j = 0; j < bp_rc.n_medios; j++) {
        const size_t i = bp_rc.medios[j];
        const bool nuevo = bp_rc.lugar[i] == 0;
        if (nuevo) bp_rc.lugar[i] = (uint32_t)++bp_rc.n;
        bp_rc_px *q = &bp_rc.px[bp_rc.lugar[i] - 1u];
        float p[4];
        bp_rc_leer(surf, i, p);
        const bool valen = !nuevo && memcmp(p, q->d, sizeof(p)) == 0;
        if (valen && q->pieza == bp_rc.pieza) continue;
        if (!valen || q->cubierto >= BP_RC_LLENO) {
            q->cubierto = q->peso = 0.0f;
            q->pieza = 0;
            memcpy(q->b, p, sizeof(p));
            memcpy(q->d, p, sizeof(p));
        }
    }
}

/* Después de cada sombreado del recorte apuntado, pintado con opacidad alfa. */
static void bp_rc_despues(bp_surface *surf, float alfa) {
    for (size_t j = 0; j < bp_rc.n_medios; j++) {
        const size_t i = bp_rc.medios[j];
        bp_rc_px *q = &bp_rc.px[bp_rc.lugar[i] - 1u];
        float p[4];
        bp_rc_leer(surf, i, p);
        if (memcmp(p, q->d, sizeof(p)) == 0) continue; /* aquí no ha pintado */
        const float c = (float)bp_rc.cob[i] / 255.0f, a = alfa * c;
        if (q->pieza == bp_rc.pieza) {
            for (int k = 0; k < 4; k++) p[k] += alfa * (1.0f - c) * (q->r[k] - q->d[k]);
        } else {
            /* Debajo de T tenía que estar lo de antes sin la parte de B que ocupa T: u si solo se mira lo que pinta, v si es la
             * forma entera, que es lo que queda fuera de ella. */
            const float libre = 1.0f - q->peso, u = a < libre ? a : libre, v = c < libre ? c : libre;
            for (int k = 0; k < 4; k++) {
                const float dif = q->d[k] - q->b[k];
                q->r[k] = v < 1.0f ? q->d[k] + v / (1.0f - v) * dif : q->b[k];
                if (u < 1.0f) p[k] += (1.0f - a) * u / (1.0f - u) * dif;
            }
            q->pieza = bp_rc.pieza;
            q->cubierto += c;
            q->peso = q->peso + a < 1.0f ? q->peso + a : 1.0f;
        }
        p[3] = bp_clampf(p[3], 0.0f, 1.0f);
        float *r = &surf->rgba[4 * i];
        for (int k = 0; k < 3; k++) {
            p[k] = bp_clampf(p[k], 0.0f, p[3]);
            r[k] = surf->premul ? p[k] : p[3] > 0.0f ? p[k] / p[3] : 0.0f;
        }
        r[3] = p[3];
        bp_rc_leer(surf, i, q->d); /* como se leerá la próxima vez */
    }
}

/* El recorte de gs para un sombreado: la cobertura del trayecto si es el apuntado; si no, su máscara. Con un modo de fusión o
 * una máscara suave no se sabe qué pone cada pieza en el píxel, y se queda la máscara. */
static const uint8_t *bp_rc_cobertura(const bp_gstate *gs, const bp_surface *surf, int num_threads) {
    if (!bp_rc.mask || bp_rc.mask != gs->clip_mask || bp_rc.w != surf->w || bp_rc.h != surf->h || !surf->rgba ||
        gs->bm != BP_BM_NORMAL || gs->smask_dict) {
        return gs->clip_mask;
    }
    if (!bp_rc.vale) {
        if ((!bp_rc.barrida && !bp_rc_barrer(&bp_rc.ruta, bp_rc.ctm, bp_rc.even_odd, num_threads)) || !bp_rc_listar()) {
            bp_rc_olvidar();
            return gs->clip_mask;
        }
        bp_rc.vale = true;
        if (bp_rc.firma != bp_rc.ultima || bp_rc.pieza == 0) bp_rc.pieza++;
        bp_rc.ultima = bp_rc.firma;
    }
    bp_rc_antes(surf);
    return bp_rc.cob;
}
