/* SPDX-License-Identifier: AGPL-3.0-only */
/* /TK, letras translúcidas que se pisan dentro de un objeto de texto (Kripta Studios, 2026-12-30). Incluido por bp_render.c delante de
 * kripta_texto.inc.
 *
 * ISO 32000-1, 9.3.8: con /TK true, que es lo que vale si nadie dice nada, lo que hay entre BT y ET se compone como un grupo knockout no
 * aislado y cada letra es uno de sus elementos: donde se pisan solo queda la última, sobre lo que había antes del BT. Con B ese fondo, fs la
 * forma de la letra y K la letra, con su opacidad, su fusión y su máscara, sobre B:
 *     R = (1 - fs) * R_antes + fs * K     (en premultiplicado).
 *
 * No hace falta un grupo. Antes de pintar una cadena se guarda B, solo en las teselas de su caja y la primera vez que el objeto las toca, y
 * se pinta como siempre. Si en la caja hay píxeles que el objeto ya había cambiado, antes se les devuelve B, y lo que da la cadena sobre
 * él, P = (1 - fs) * B + fs * K, se corrige: R = P + (1 - fs) * (R_antes - B). fs sale de pintarla otra vez aparte con alfa 1. Un píxel
 * que solo toca una cadena queda con los bytes de siempre, y lo que se decide, píxel a píxel, no depende de la ventana.
 *
 * Con todo opaco no se hace nada: lo último tapa lo de antes. Dentro de un grupo knockout tampoco: cada letra ya quita lo que tapa.
 * Lo que pinta sin ser texto (9.4.1 no lo deja) acaba el objeto, y lo que sigue es otro. Una letra opaca que se pinta antes del primer gs
 * del objeto no se quita: su fondo no se ha guardado. */

enum { BP_TK_TESELA = 32, BP_TK_ENTERAS = 256 /* letras Type3 sin /FontBBox, por página: su caja es toda la superficie */ };

typedef struct bp_tk {
    bool abierto;     /* entre BT y ET, con /TK true y sin otro knockout */
    bool vivo;        /* ya se ha guardado algo del fondo */
    bool sola;        /* la cadena que se va a pintar es la única del objeto */
    bool gs_visto;    /* el objeto lleva un gs, y hay alguno translúcido en sus recursos */
    int mirados;      /* si los hay en `de`: 0, sin mirar; 1, no; 2, sí */
    const bp_val *de;
    uint32_t objeto;  /* el número del que está abierto */
    int w, h, tw;     /* de la superficie; teselas por fila */
    float *fondo;     /* B, del tamaño de la superficie: solo vale en las teselas de este objeto */
    uint32_t *tesela; /* el objeto que las guardó */
} bp_tk;
static _Thread_local bp_tk bp_tk_tls;
static _Thread_local int bp_tk_enteras; /* las que lleva la página */

static void bp_tk_soltar(bp_tk *t) {
    free(t->fondo);
    free(t->tesela);
    t->fondo = NULL;
    t->tesela = NULL;
}

/* Otro contenido empieza dentro de este: tiene los suyos. */
static bp_tk bp_tk_apartar(void) {
    if (!bp_tk_tls.vivo) bp_tk_soltar(&bp_tk_tls);
    const bp_tk fuera = bp_tk_tls;
    memset(&bp_tk_tls, 0, sizeof(bp_tk_tls));
    return fuera;
}
static void bp_tk_volver(bp_tk fuera) {
    bp_tk_soltar(&bp_tk_tls);
    bp_tk_tls = fuera;
}

/* BT, y ET con abre en false. */
static inline void bp_tk_objeto(bp_tk *t, bool abre) {
    t->abierto = abre;
    t->vivo = t->sola = t->gs_visto = false;
}

/* op pinta algo que no es texto. */
static inline bool bp_tk_ajeno(uint32_t op) {
    switch (op) {
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
    case BP_OP2('s', 'h'): case BP_OP2('D', 'o'): case BP_OP2('B', 'I'):
        return true;
    default:
        return false;
    }
}

/* ¿Se ve lo que hay debajo de lo que pinta gs? Con /AIS y Normal, la opacidad es forma: componer una letra tras otra ya da la cuenta de arriba. */
static inline bool bp_tk_translucido(const bp_gstate *gs, bool rellena, bool traza) {
    if (gs->alfa_forma && gs->bm == BP_BM_NORMAL) return false;
    return gs->bm != BP_BM_NORMAL || gs->smask_dict || (rellena && gs->fill_alpha < 0.9999f) || (traza && gs->stroke_alpha < 0.9999f);
}

/* Un gs dentro del objeto: las letras opacas que vengan pueden tener luego una translúcida encima. */
static void bp_tk_gs(bp_doc *doc, bp_arena *arena, const bp_val *resources) {
    bp_tk *const t = &bp_tk_tls;
    if (!t->abierto || t->gs_visto) return;
    if (t->mirados == 0 || t->de != resources) {
        t->de = resources;
        t->mirados = 1;
        const bp_val *d = bp_dict_get_resolved(doc, arena, resources, "ExtGState");
        for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len && t->mirados == 1; i++) {
            const bp_val *g = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
            if (!g || g->type != BP_VAL_DICT) continue;
            const bp_val *m = bp_dict_get_resolved(doc, arena, g, "SMask"), *b = bp_dict_get_resolved(doc, arena, g, "BM");
            if (bp_val_num(bp_dict_get_resolved(doc, arena, g, "ca"), 1.0) < 0.9999 || bp_val_num(bp_dict_get_resolved(doc, arena, g, "CA"), 1.0) < 0.9999 ||
                (m && m->type == BP_VAL_DICT) || (b && !bp_val_is_name(b, "Normal") && !bp_val_is_name(b, "Compatible"))) t->mirados = 2;
        }
    }
    t->gs_visto = t->mirados == 2;
}

/* ¿Puede hacer falta el fondo de lo que va a pintar gs? */
static inline bool bp_tk_mira(const bp_tk *t, const bp_gstate *gs, bool rellena, bool traza) {
    return t->abierto && (rellena || traza) && (t->vivo || t->gs_visto || bp_tk_translucido(gs, rellena, traza));
}

/* Una cadena a medio pintar: dónde, y lo que había en los píxeles de caja si alguno ya lo había cambiado el objeto. */
typedef struct bp_tk_obra {
    int caja[4];
    float *forma; /* RGBA de la caja, a ceros; NULL: no hay nada que corregir */
    float *antes;
    uint8_t *clip;
    void *bandas; /* bp_bandas_apartar */
} bp_tk_obra;

/* Antes de pintar en la caja c de surf con gs. false: se pinta sin más. Si no, después va bp_tk_forma, si o->forma no es NULL, y siempre
 * bp_tk_acabar. */
static bool bp_tk_empezar(bp_tk_obra *o, const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], bool translucida) {
    bp_tk *const t = &bp_tk_tls;
    memset(o, 0, sizeof(*o));
    if (!surf->rgba || surf->premul) return false;
    memcpy(o->caja, c, sizeof(o->caja));
    int *const k = o->caja;
    if (k[0] >= k[2] || k[1] >= k[3]) return false;
    o->bandas = bp_bandas_apartar();
    bp_ld_sin_aplazar(gs, surf, depth);
    bp_ld_leer(surf, depth);
    if (t->fondo && (t->w != surf->w || t->h != surf->h)) bp_tk_soltar(t);
    if (!t->fondo) {
        t->w = surf->w;
        t->h = surf->h;
        t->tw = (surf->w + BP_TK_TESELA - 1) / BP_TK_TESELA;
        t->objeto = 0;
        t->vivo = false;
        t->fondo = (float *)malloc((size_t)surf->w * (size_t)surf->h * 4u * sizeof(float));
        t->tesela = (uint32_t *)calloc((size_t)t->tw * (size_t)((surf->h + BP_TK_TESELA - 1) / BP_TK_TESELA), sizeof(uint32_t));
        if (!t->fondo || !t->tesela) {
            bp_tk_soltar(t);
            bp_pintura_dudosa();
            bp_bandas_volver(o->bandas);
            return false;
        }
    }
    if (!t->vivo) t->objeto++;
    t->vivo = true;
    bp_tk_pinta = true;
    /* El fondo de las teselas nuevas; en las otras, los píxeles que ya no lo tienen. */
    const size_t w = (size_t)surf->w;
    int x0 = k[2], y0 = k[3], x1 = k[0], y1 = k[1];
    for (int ty = k[1] / BP_TK_TESELA; ty * BP_TK_TESELA < k[3]; ty++) {
        for (int tx = k[0] / BP_TK_TESELA; tx * BP_TK_TESELA < k[2]; tx++) {
            uint32_t *const de = &t->tesela[(size_t)ty * (size_t)t->tw + (size_t)tx];
            const bool nueva = *de != t->objeto;
            if (!nueva && !translucida) continue;
            int a0 = tx * BP_TK_TESELA, b0 = ty * BP_TK_TESELA, a1 = a0 + BP_TK_TESELA, b1 = b0 + BP_TK_TESELA;
            if (a1 > surf->w) a1 = surf->w;
            if (b1 > surf->h) b1 = surf->h;
            if (nueva) {
                for (int y = b0; y < b1; y++) {
                    const size_t i = ((size_t)y * w + (size_t)a0) * 4u;
                    memcpy(t->fondo + i, surf->rgba + i, (size_t)(a1 - a0) * 4u * sizeof(float));
                }
                *de = t->objeto;
                continue;
            }
            if (a0 < k[0]) a0 = k[0];
            if (b0 < k[1]) b0 = k[1];
            if (a1 > k[2]) a1 = k[2];
            if (b1 > k[3]) b1 = k[3];
            for (int y = b0; y < b1; y++) {
                const float *const f = t->fondo + (size_t)y * w * 4u, *const s = surf->rgba + (size_t)y * w * 4u;
                if (memcmp(f + 4 * a0, s + 4 * a0, (size_t)(a1 - a0) * 4u * sizeof(float)) == 0) continue;
                int i = a0, j = a1;
                while (memcmp(f + 4 * i, s + 4 * i, 4u * sizeof(float)) == 0) i++;
                while (memcmp(f + 4 * (j - 1), s + 4 * (j - 1), 4u * sizeof(float)) == 0) j--;
                if (i < x0) x0 = i;
                if (j > x1) x1 = j;
                if (y < y0) y0 = y;
                if (y >= y1) y1 = y + 1;
            }
        }
    }
    if (x0 >= x1 || y0 >= y1) return true;
    const size_t cw = (size_t)(x1 - x0), n = cw * (size_t)(y1 - y0);
    o->forma = (float *)calloc(n * 8u + (gs->clip_mask ? (n + 3u) / 4u : 0u), sizeof(float));
    if (!o->forma) {
        bp_pintura_dudosa();
        return true;
    }
    o->antes = o->forma + n * 4u;
    k[0] = x0, k[1] = y0, k[2] = x1, k[3] = y1;
    if (gs->clip_mask) o->clip = (uint8_t *)(o->antes + n * 4u);
    for (int y = y0; y < y1; y++) {
        const size_t i = (size_t)y * w + (size_t)x0, j = (size_t)(y - y0) * cw;
        memcpy(o->antes + j * 4u, surf->rgba + i * 4u, cw * 4u * sizeof(float));
        memcpy(surf->rgba + i * 4u, t->fondo + i * 4u, cw * 4u * sizeof(float));
        if (o->clip) memcpy(o->clip + j, gs->clip_mask + i, cw);
    }
    return true;
}

/* El estado y la superficie con los que se pinta la forma de lo de gs: alfa 1, Normal y sin máscara, salvo con /AIS, donde son forma (11.6.4.3). */
static bp_surface bp_tk_forma(const bp_tk_obra *o, const bp_surface *surf, bp_gstate *g) {
    const double x = o->caja[0], y = o->caja[1];
    if (!g->alfa_forma) {
        g->fill_alpha = g->stroke_alpha = 1.0f;
        g->smask_dict = NULL;
    }
    g->bm = BP_BM_NORMAL;
    g->ctm.e -= x, g->ctm.f -= y;
    g->pat_ctm.e -= x, g->pat_ctm.f -= y;
    g->trz_ctm.e -= x, g->trz_ctm.f -= y;
    g->smask_ctm.e -= x, g->smask_ctm.f -= y;
    g->clip_mask = o->clip;
    g->clip_owned = false;
    g->clip_grupo = NULL;
    g->clip_caja_de = NULL;
    g->aplazado = NULL;
    g->clip_ruta[0] = g->clip_ruta[1] = -1e30;
    g->clip_ruta[2] = g->clip_ruta[3] = 1e30;
    g->clip_antes[0] = g->clip_antes[1] = 0;
    g->clip_px[0] = g->clip_px[1] = -BP_PX_LEJOS;
    g->clip_px[2] = g->clip_px[3] = BP_PX_LEJOS;
    g->clip_solo = false;
    g->clip_otro = g->clip_ajeno = g->clip_otro || o->clip;
    return (bp_surface){o->caja[2] - o->caja[0], o->caja[3] - o->caja[1], o->forma, false, NULL, surf->muestras};
}

static void bp_tk_acabar(bp_tk_obra *o, bp_surface *surf) {
    const float *const fondo = bp_tk_tls.fondo;
    const size_t cw = (size_t)(o->caja[2] - o->caja[0]);
    for (int y = o->caja[1]; o->forma && y < o->caja[3]; y++) {
        const size_t i = (size_t)y * (size_t)surf->w + (size_t)o->caja[0], j = (size_t)(y - o->caja[1]) * cw;
        float *p = surf->rgba + i * 4u;
        const float *b = fondo + i * 4u, *r = o->antes + j * 4u, *f = o->forma + j * 4u;
        for (size_t x = 0; x < cw; x++, p += 4, b += 4, r += 4, f += 4) {
            if (f[3] >= 0.9999f || memcmp(r, b, 4u * sizeof(float)) == 0) continue;
            if (f[3] <= 0.0f) {
                memcpy(p, r, 4u * sizeof(float));
                continue;
            }
            const float q = 1.0f - f[3];
            if (p[3] >= 0.9999f && r[3] >= 0.9999f && b[3] >= 0.9999f) {
                for (int c = 0; c < 3; c++) p[c] = bp_clampf(p[c] + q * (r[c] - b[c]), 0.0f, 1.0f);
                continue;
            }
            const float a = bp_clampf(p[3] + q * (r[3] - b[3]), 0.0f, 1.0f);
            if (a <= 1e-7f) {
                p[0] = p[1] = p[2] = p[3] = 0.0f;
                continue;
            }
            for (int c = 0; c < 3; c++) p[c] = bp_clampf((p[c] * p[3] + q * (r[c] * r[3] - b[c] * b[3])) / a, 0.0f, 1.0f);
            p[3] = a;
        }
    }
    free(o->forma);
    bp_tk_pinta = false;
    bp_bandas_volver(o->bandas);
}
