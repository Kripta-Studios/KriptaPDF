/* SPDX-License-Identifier: AGPL-3.0-only */
/* Texto adelantado (Kripta Studios, 2026-12-25). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye
 * antes de bp_pbin_replay_slot. Sin bandas (KRIPTA_A70) no adelanta ningún contorno.
 *
 * Otros hilos hacen el contorno de los rótulos que se ven (BP_PBIN_TEXT_BLOCK), lo que cuestan y las filas que tocan, suponiendo
 * cómo se ve el texto (bp_texto_vista: la fuente, la CTM y el espaciado con que acabó el último trozo repetido). La repetición
 * encola cada contorno en las bandas en su sitio si el texto se ve así, bit a bit, y si lo que haría bp_draw_text_bytes es
 * rellenarlo de un color; con cualquier otra cosa no lo usa. Mismas llamadas con los mismos datos: el dibujo y la pintura de
 * texto que gasta la página son los mismos. Los glifos solo los construye y los paga la repetición, en su orden: un rótulo con alguno que la
 * página aún no haya pagado no se adelanta.
 *
 * Un trozo se reparte en piezas de BP_TEXTO_PIEZA órdenes, que se toman por orden. Quien lo ha leído hace las primeras; las demás,
 * cualquier hilo de la tubería que acabe un trozo o que espere (bp_texto_ayudar), del primer trozo que las tenga. Si la repetición
 * llega a una que nadie ha tomado, la dibuja como siempre; si alguien la está haciendo, la espera. */

enum {
    BP_TEXTO_PIEZA = 1024,          /* órdenes */
    BP_TEXTO_PROPIOS = 64,          /* rótulos que adelanta quien ha leído el trozo antes de dárselo a la repetición */
    BP_TEXTO_DE_MAS = 4096,         /* rótulos: si los que no han servido pasan en tantos a los que sí, no se adelantan más */
    BP_TEXTO_RUTA = 1 << 20,        /* bytes de un contorno; el que pasa no se adelanta */
    BP_TEXTO_DE_PIEZA = 4 << 20,    /* bytes de sus contornos; con más, no se adelanta el resto */
    BP_TEXTO_BYTES = 64 << 20       /* de contornos de trozos sin repetir; con más, no se toman piezas */
};

/* Un rótulo adelantado: su orden, lo que avanza la pluma y, si deja tinta, su contorno, lo que cuesta y sus filas. */
typedef struct bp_texto_hecho {
    uint32_t ci;
    int y0, y1;
    size_t sitio; /* de su contorno en la pieza, más uno; 0, sin tinta */
    double dx, dy, coste;
} bp_texto_hecho;

struct bp_texto_pieza {
    _Atomic int hecha;
    bp_texto_vista v;
    bp_texto_hecho *t;
    size_t n, cap;
    uint8_t *letras; /* los contornos */
    size_t uso, letras_cap;
};

/* La vista del texto con gs, si se rellena sin más y su fuente ya está cargada. */
static bool bp_texto_vista_de(const bp_gstate *gs, bp_texto_vista *v) {
    memset(v, 0, sizeof(*v));
    if (gs->t3_font || gs->render_mode != 0 || !gs->kf || gs->kf_res != gs->font_res_dict || strcmp(gs->kf_nombre, gs->font_name) != 0) {
        return false;
    }
    v->kf = gs->kf;
    v->ctm = gs->ctm;
    v->tc = gs->char_space;
    v->tw = gs->word_space;
    v->th = gs->h_scale;
    v->subida = gs->text_rise;
    v->pagina = bp_cuenta_hilo ? bp_cuenta_hilo->pagina : 0u;
    return true;
}

/* n bytes para un contorno en la pieza p; 0 si no hay memoria, y si no, su sitio más uno. */
static size_t bp_texto_sitio(struct bp_texto_pieza *p, size_t n) {
    if (p->letras_cap - p->uso < n) {
        size_t cap = p->letras_cap ? 2 * p->letras_cap : (size_t)256 * 1024;
        while (cap - p->uso < n) cap *= 2;
        uint8_t *q = (uint8_t *)realloc(p->letras, cap);
        if (!q) return 0;
        p->letras = q;
        p->letras_cap = cap;
    }
    p->uso += n;
    return p->uso - n + 1;
}

/* La pieza k de s, con p->v; ruta y memo, de quien la hace. Devuelve cuántos rótulos ha adelantado. */
static size_t bp_texto_hacer(const bp_pbin_slot *s, size_t k, const bp_surface *surf, bp_path *ruta, bp_kf_memo *memo) {
    struct bp_texto_pieza *const p = &s->piezas[k];
    const bp_texto_vista *const v = &p->v;
    const size_t fin = (k + 1) * BP_TEXTO_PIEZA < s->cmds_len ? (k + 1) * BP_TEXTO_PIEZA : s->cmds_len;
    p->n = p->uso = 0;
    for (size_t i = k * BP_TEXTO_PIEZA; i < fin && p->uso < BP_TEXTO_DE_PIEZA; i++) {
        const bp_pbin_cmd *cmd = &s->cmds[i];
        if (cmd->kind != BP_PBIN_TEXT_BLOCK) continue;
        const double *n = s->nums + cmd->arg_off;
        const bp_mat tm = bp_pbin_tm(cmd, n);
        if (bp_texto_subpixel(&tm, &v->ctm, n[0])) {
            i += cmd->n_args; /* los que siguen, tampoco se ven */
            continue;
        }
        const uint8_t *bytes = s->raw + cmd->str_off;
        const size_t len = cmd->str_len;
        if (len == 0) continue;
        bool falta = false;
        bp_kf_resumen res;
        const bp_kf_estado e = {.tm = tm, .ctm = v->ctm, .tam = n[0], .tc = v->tc, .tw = v->tw, .th = v->th / 100.0,
                                .subida = v->subida, .w = surf->w, .h = surf->h, .margen = 0.0, .memo = memo, .pagina = v->pagina, .falta = &falta, .res = &res};
        bp_texto_hecho t = {.ci = (uint32_t)i};
        bool hubo;
        bp_path_reset(ruta);
        bp_kf_trazar(v->kf, bytes, len, &e, ruta, &t.dx, &t.dy, &hubo);
        if (falta) continue;
        if (ruta->pt_len > 0) {
            const size_t pide = bp_bandas_contorno_bytes(ruta);
            if (ruta->sub_len >= 1000 || pide > BP_TEXTO_RUTA ||
                (bp_kf_primer_codigo(v->kf, bytes, len) < len && bp_kf_del_reves(ruta, &res))) {
                continue;
            }
            t.coste = bp_kf_coste(v->ctm, ruta, &res, 0.0, surf->w, surf->h);
            t.sitio = bp_texto_sitio(p, pide);
            if (t.sitio == 0) break;
            bp_bandas_contorno_guardar(p->letras + t.sitio - 1, ruta, v->ctm, surf->h, &t.y0, &t.y1);
        }
        if (p->n == p->cap) {
            const size_t cap = p->cap ? 2 * p->cap : 256;
            bp_texto_hecho *q = (bp_texto_hecho *)realloc(p->t, cap * sizeof(*q));
            if (!q) break;
            p->t = q;
            p->cap = cap;
        }
        p->t[p->n++] = t;
    }
    return p->n;
}

/* Prepara las piezas de s, ya anotado, antes de que lo vea la repetición, y hace las primeras si ya se sabe cómo se ve el texto.
 * true si queda alguna para quien ayude. */
static bool bp_texto_partir(bp_textos *tx, bp_pbin_slot *s, uint64_t j, const bp_surface *surf) {
    /* Hasta el final no tiene ninguna: bp_texto_retirar las quitó, y quien ayuda mira piezas_n con el cerrojo. */
    if (!s->ok || !s->anotado || !s->con_rotulos) return false;
    pthread_mutex_lock(&tx->m);
    const bool hay = tx->hay, no = tx->no;
    const bp_texto_vista v = tx->v;
    pthread_mutex_unlock(&tx->m);
    if (no) return false;
    const size_t n = (s->cmds_len + BP_TEXTO_PIEZA - 1) / BP_TEXTO_PIEZA;
    if (n > s->piezas_cap) {
        struct bp_texto_pieza *p = (struct bp_texto_pieza *)realloc(s->piezas, n * sizeof(*p));
        if (!p) return false;
        memset(p + s->piezas_cap, 0, (n - s->piezas_cap) * sizeof(*p));
        s->piezas = p;
        s->piezas_cap = n;
    }
    for (size_t k = 0; k < n; k++) atomic_store_explicit(&s->piezas[k].hecha, 0, memory_order_relaxed);
    size_t de = 0;
    if (hay && atomic_load_explicit(&tx->bytes, memory_order_relaxed) < BP_TEXTO_BYTES) {
        bp_path ruta;
        bp_path_init(&ruta);
        bp_kf_memo memo = {0};
        for (size_t hechos = 0; de < n && hechos < BP_TEXTO_PROPIOS; de++) {
            struct bp_texto_pieza *const p = &s->piezas[de];
            p->v = v;
            hechos += bp_texto_hacer(s, de, surf, &ruta, &memo);
            atomic_fetch_add_explicit(&tx->bytes, p->uso, memory_order_relaxed);
            atomic_store_explicit(&p->hecha, 1, memory_order_relaxed); /* lo publica quien da el trozo por leído */
        }
        bp_kf_memo_soltar(&memo);
        bp_path_free(&ruta);
    }
    pthread_mutex_lock(&tx->m);
    s->piezas_j = j;
    s->piezas_de = de;
    s->piezas_n = n;
    if (de < n) atomic_fetch_add_explicit(&tx->pendientes, 1, memory_order_relaxed);
    pthread_mutex_unlock(&tx->m);
    return de < n;
}

static inline bool bp_texto_hay_piezas(bp_textos *tx) {
    return atomic_load_explicit(&tx->pendientes, memory_order_relaxed) > 0 && atomic_load_explicit(&tx->abierto, memory_order_relaxed);
}

/* Con tx->m. */
static void bp_texto_tomar_hasta(bp_textos *tx, bp_pbin_slot *s, size_t k) {
    if (s->piezas_de < s->piezas_n && k >= s->piezas_n) atomic_fetch_sub_explicit(&tx->pendientes, 1, memory_order_relaxed);
    s->piezas_de = k;
}

/* Hace piezas, una detrás de otra, hasta que no queden o, con una, solo una. false si no ha hecho ninguna. */
static bool bp_texto_ayudar(bp_pbin_ctx *ctx, bool una) {
    bp_textos *const tx = &ctx->textos;
    if (!bp_texto_hay_piezas(tx)) return false;
    bp_path ruta;
    bp_path_init(&ruta);
    bp_kf_memo memo = {0};
    bool algo = false;
    pthread_mutex_lock(&tx->m);
    do {
        bp_pbin_slot *s = NULL;
        if (tx->hay && !tx->no && atomic_load_explicit(&tx->bytes, memory_order_relaxed) < BP_TEXTO_BYTES) {
            for (int r = 0; r < BP_PBIN_MAX_SLOTS; r++) {
                bp_pbin_slot *q = &ctx->slots[r];
                if (q->piezas_de < q->piezas_n && (!s || q->piezas_j < s->piezas_j)) s = q;
            }
        }
        if (!s) break;
        const size_t k = s->piezas_de;
        bp_texto_tomar_hasta(tx, s, k + 1);
        s->piezas_curso++;
        struct bp_texto_pieza *const p = &s->piezas[k];
        p->v = tx->v;
        pthread_mutex_unlock(&tx->m);
        bp_texto_hacer(s, k, ctx->surf, &ruta, &memo);
        atomic_fetch_add_explicit(&tx->bytes, p->uso, memory_order_relaxed);
        algo = true;
        pthread_mutex_lock(&tx->m);
        atomic_store_explicit(&p->hecha, 1, memory_order_release);
        s->piezas_curso--;
        if (tx->espera) pthread_cond_signal(&tx->c);
    } while (!una);
    pthread_mutex_unlock(&tx->m);
    bp_kf_memo_soltar(&memo);
    bp_path_free(&ruta);
    return algo;
}

/* Con tx->m: espera a que se cumpla algo que firma quien ayuda. Solo la repetición. */
static void bp_texto_esperar(bp_textos *tx) {
    tx->espera = true;
    pthread_cond_wait(&tx->c, &tx->m);
    tx->espera = false;
}

/* Cómo se ve el texto con el estado gs de la repetición, para lo que se adelante desde ahora; firme, si es de fiar. true si con
 * eso ya hay con qué ayudar. */
static bool bp_texto_publicar(bp_textos *tx, const bp_gstate *gs, bool firme) {
    bp_texto_vista v;
    const bool hay = bp_texto_vista_de(gs, &v) && firme;
    pthread_mutex_lock(&tx->m);
    tx->v = v;
    tx->hay = hay;
    const bool abierto = hay && !tx->no;
    const bool antes = atomic_exchange_explicit(&tx->abierto, abierto, memory_order_relaxed);
    pthread_mutex_unlock(&tx->m);
    return abierto && !antes && bp_texto_hay_piezas(tx);
}

/* Lo que la repetición de un trozo lleva mirado: la pieza k, y su siguiente rótulo. */
typedef struct bp_texto_lector {
    const struct bp_texto_pieza *p; /* NULL: no está hecha */
    size_t k, en;                   /* k: más uno; 0, ninguna todavía */
} bp_texto_lector;

/* La orden ci de s, un rótulo que se ve, con su matriz ya en gs, con lo adelantado; false, sin hacer nada, si no puede ser. */
static bool bp_texto_usar(bp_pbin_ctx *ctx, bp_pbin_slot *s, bp_gstate *gs, size_t ci, bp_texto_lector *l) {
    const size_t k = ci / BP_TEXTO_PIEZA;
    if (l->k != k + 1) {
        l->k = k + 1;
        l->en = 0;
        l->p = &s->piezas[k];
        if (!atomic_load_explicit(&l->p->hecha, memory_order_acquire)) {
            bp_textos *const tx = &ctx->textos;
            pthread_mutex_lock(&tx->m);
            if (k >= s->piezas_de) {
                bp_texto_tomar_hasta(tx, s, k + 1);
                l->p = NULL;
            } else {
                while (s->piezas_curso > 0 && !atomic_load_explicit(&l->p->hecha, memory_order_relaxed)) bp_texto_esperar(tx);
                if (!atomic_load_explicit(&l->p->hecha, memory_order_relaxed)) l->p = NULL; /* la saltó la repetición */
            }
            pthread_mutex_unlock(&tx->m);
        }
        if (l->p) ctx->textos.hechos += l->p->n;
    }
    const struct bp_texto_pieza *const p = l->p;
    if (!p) return false;
    while (l->en < p->n && p->t[l->en].ci < ci) l->en++;
    if (l->en == p->n || p->t[l->en].ci != ci) return false;
    const bp_texto_hecho *const t = &p->t[l->en++];
    if (!bp_bandas_en(ctx->surf) || gs->t3_font || gs->render_mode != 0 || !(gs->fill_alpha > 1e-7f) ||
        gs->fill_cs == BP_CS_PATTERN || gs->smask_dict || gs->bm != BP_BM_NORMAL ||
        (gs->tk_no && gs->fill_alpha < 0.9999f)) {
        return false;
    }
    bp_texto_vista v;
    if (bp_kf_actual(ctx->doc, gs) != p->v.kf || !bp_texto_vista_de(gs, &v) || memcmp(&v, &p->v, sizeof(v)) != 0) return false;
    if (t->sitio) {
        if (!bp_kf_queda(ctx->doc)) return false;
        bp_rs_ante(gs);
        if (!bp_bandas_contorno_pintar(ctx->doc, gs, p->letras + t->sitio - 1, t->coste, t->y0, t->y1)) return false;
    }
    const bp_mat avance = {1.0, 0.0, 0.0, 1.0, t->dx, t->dy};
    gs->tm = bp_mat_mul(avance, gs->tm);
    ctx->textos.usados++;
    return true;
}

/* El trozo de s ya se ha repetido, o no se va a repetir: nadie toma más piezas suyas y sus contornos se liberan cuando las bandas los
 * hayan pintado. */
static void bp_texto_retirar(bp_textos *tx, bp_pbin_slot *s) {
    if (s->piezas_n == 0) return;
    pthread_mutex_lock(&tx->m);
    bp_texto_tomar_hasta(tx, s, s->piezas_n);
    while (s->piezas_curso > 0) bp_texto_esperar(tx);
    if (tx->hechos - tx->usados > tx->usados + BP_TEXTO_DE_MAS) tx->no = true;
    const size_t n = s->piezas_n;
    s->piezas_n = s->piezas_de = 0;
    pthread_mutex_unlock(&tx->m);
    for (size_t k = 0; k < n; k++) {
        struct bp_texto_pieza *const p = &s->piezas[k];
        if (!atomic_load_explicit(&p->hecha, memory_order_relaxed) || p->uso == 0) continue;
        atomic_fetch_sub_explicit(&tx->bytes, p->uso, memory_order_relaxed);
        bp_bandas_soltar(p->letras, p->letras_cap);
        p->letras = NULL;
        p->uso = p->letras_cap = 0;
    }
}

static bool bp_textos_abrir(bp_textos *tx) {
    memset(tx, 0, sizeof(*tx));
    if (pthread_mutex_init(&tx->m, NULL) != 0) return false;
    if (pthread_cond_init(&tx->c, NULL) == 0) return true;
    pthread_mutex_destroy(&tx->m);
    return false;
}

/* Sin nadie ayudando ya. */
static void bp_textos_cerrar(bp_pbin_ctx *ctx) {
    for (int r = 0; r < BP_PBIN_MAX_SLOTS; r++) {
        bp_pbin_slot *const s = &ctx->slots[r];
        bp_texto_retirar(&ctx->textos, s);
        for (size_t k = 0; k < s->piezas_cap; k++) {
            free(s->piezas[k].t);
            free(s->piezas[k].letras);
        }
        free(s->piezas);
        s->piezas = NULL;
        s->piezas_cap = 0;
    }
    pthread_cond_destroy(&ctx->textos.c);
    pthread_mutex_destroy(&ctx->textos.m);
}
