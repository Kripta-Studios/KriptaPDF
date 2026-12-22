/* SPDX-License-Identifier: AGPL-3.0-only */
/* AO_TUB (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_AO_TUB (src/kripta_profile.h);
 * bp_render.c lo incluye justo antes de bp_k5_exec_contenido.
 *
 * Qué cambia. En K5, un segmento Flate grande pasa por bp_par_flate_run: olas con barrera
 * (DECODE, cosido, CONSUME) y, al final de cada ola, la reproducción en serie en el coordinador
 * mientras los demás hilos esperan. Con núcleos desiguales (M6: 2 Super + 4 P + 6 E) cada ola
 * dura lo que el tramo más lento, y reproducir y descomprimir nunca van a la vez.
 * AO_TUB cambia solo el transporte:
 *   - la tubería continua de G60 (kripta_g60_flujo.inc: zonas repartidas sin barreras, cosedor en
 *     serie, entrega en paralelo) descomprime el segmento con su propio hilo conductor;
 *   - lo decodificado se escribe en trozos FIJOS de AO_TROZO bytes del flujo (j * AO_TROZO), en un
 *     anillo de AO_VENT ranuras; el hilo que completa un trozo lo tokeniza con bp_pbin_on_chunk
 *     (la misma función de K5, ranura = j % AO_VENT);
 *   - el coordinador (este hilo, con los ganchos de A70) reproduce los trozos en orden con el
 *     mismo cuerpo que bp_k5_on_wave aplica a cada ranura, mientras la tubería sigue.
 * Ejecución especulativa: el hilo que tokeniza un trozo adelanta lo que pintan sus puntos (ao_adelantar) suponiendo
 * que se verán (CTM y forma) como los últimos del último trozo reproducido, si los del anterior ya se veían así. El
 * coordinador lo comprueba al reproducirlo; el dibujo no depende de si se acierta.
 * Los cortes no dependen de hilos ni de tiempos (siempre j * AO_TROZO): el resultado es
 * determinista. El contenido que se ejecuta y su orden son los de K5.
 *
 * Contrapresión. Un productor espera si su trozo j >= sig + AO_VENT (sig: siguiente trozo que
 * reproduce el coordinador). Las partes se mapean en el orden del flujo y cada parte de forma
 * secuencial, así que los bytes del trozo sig nunca los retiene un productor parado: no hay
 * interbloqueo. Si el coordinador abandona (memoria, discontinuidad), los productores salen con -1
 * y g60_flujo termina.
 *
 * Resultado de ao_tub_segmento: 0 segmento completo; 1 no aplicable y nada consumido (sigue la
 * ruta original); 2 parcial: k->consumed es exacto y el llamador reanuda en serie desde ahí, como
 * la reanudación de K5 tras un fallo de bp_par_flate_run. */
#ifndef BP_AO_TUB_INC
#define BP_AO_TUB_INC

#if !defined(KRIPTA_K5) || !defined(KRIPTA_G60)
#error "KRIPTA_AO_TUB requiere KRIPTA_K5 y KRIPTA_G60"
#endif

#ifndef BP_G60_FLUJO_INC
#define G60_PREAD(fd, dst, n, off) bp_pread_fd((fd), (dst), (n), (off))
#define AO_G60_RETENER 8u /* g60_recortar: ranuras retenidas hasta 8 * zona_base */
#include "kripta_g60_flujo.inc"
#endif

/* Parámetros: solo kripta_profile.h define KRIPTA_*; aquí, nombres propios. */
#define AO_TROZO ((size_t)1024u * 1024u)
#if defined(KRIPTA_AO_VENT)
#define AO_VENT KRIPTA_AO_VENT
#else
#define AO_VENT 16
#endif
#define AO_RESTA 2
/* Trozos reproducidos entre avisos a los productores parados por la ventana: media ventana en Linux, donde cada
 * despertar cuesta decenas de microsegundos; uno donde es barato (macOS), para que sigan cuanto antes. */
#if defined(__linux__)
#define AO_AVISO(W) ((W) / 2u)
#else
#define AO_AVISO(W) 1u
#endif
#define AO_ZONA ((size_t)1024u * 1024u)
#define AO_ZONA_INI ((size_t)256u * 1024u) /* 2 MiB decodificados, la medida de una parte, con razón 8 */
#define AO_MIN ((size_t)64u * 1024u)
/* Con la ventana llena, la tubería y las bandas ocupan unos 750 MiB, sea cual sea el tamaño del contenido. Con menos
 * memoria que esto (un contenedor), el segmento va por las olas de K5, que se quedan en unos 200. */
#define AO_MEM_MIN ((size_t)1024u * 1024u * 1024u)
#if AO_VENT < 2 || AO_VENT > BP_PBIN_MAX_SLOTS
#error "KRIPTA_AO_VENT fuera de [2, BP_PBIN_MAX_SLOTS]"
#endif

typedef struct ao_tub {
    bp_k5_ctx *k;
    size_t T;
    unsigned W;
    uint8_t *buf[AO_VENT];
    _Atomic size_t lleno[AO_VENT];  /* bytes copiados en el trozo vivo de cada ranura */
    uint64_t listo[AO_VENT];        /* j + 1 del trozo ya tokenizado en la ranura; 0 si no (bajo m) */
    _Atomic uint64_t sig;           /* siguiente trozo que reproduce el coordinador */
    pthread_mutex_t m;
    pthread_cond_t c;               /* el coordinador espera su trozo (listo, fin o err) */
    pthread_cond_t cv;              /* los productores esperan sitio en la ventana (sig o parar) */
    bool coord_espera;              /* el coordinador está en c (bajo m) */
    int prod_esperan;               /* productores en cv (bajo m) */
    uint64_t aviso;                 /* valor de sig en el último aviso a cv (bajo m) */
    int parar;                      /* el coordinador abandona */
    int fin;                        /* el conductor ha terminado */
    int rc;                         /* de g60_flujo */
    int err;                        /* fallo al tokenizar (memoria) */
    uint64_t total;
    bool adelantar;                 /* los puntos van a las bandas: compensa adelantarlos */
    bp_puntos_vista vista;          /* las del intérprete al acabar el último trozo reproducido (bajo m) */
    bool vista_firme;
    g60_cfg cfg;
} ao_tub;

/* Ejecución especulativa: en el hilo que ha leído el trozo de s, lo que pintan sus puntos si al repetirlo se ven como
 * dice v: los tramos de cada orden o, si serían más que puntos, sus centros en el dispositivo. bp_pbin_puntos los usa
 * solo si se ven así, bit a bit; si no, parte de los pares originales, que siguen en nums. */
static void ao_adelantar(bp_pbin_slot *s, const bp_puntos_vista *v, const bp_surface *surf) {
    if (!s->ok || !s->con_puntos) return;
    if (s->adelanto_cap < s->nums_cap) {
        free(s->centros);
        free(s->tramos);
        s->centros = (float *)malloc(s->nums_cap * sizeof(float));
        s->tramos = (bp_punto_tramo *)malloc((s->nums_cap / 2 + 1) * sizeof(bp_punto_tramo));
        s->adelanto_cap = s->centros && s->tramos ? s->nums_cap : 0;
        if (s->adelanto_cap == 0) return;
    }
    s->vista = *v;
    for (size_t i = 0; i < s->cmds_len; i++) {
        bp_pbin_cmd *cmd = &s->cmds[i];
        if (cmd->kind != BP_PBIN_PUNTOS || cmd->str_off >= UINT16_MAX) continue;
        float *c = s->centros + cmd->arg_off;
        const uint32_t nc = bp_puntos_centros(&v->ctm, s->nums + cmd->arg_off, cmd->str_off, surf, c);
        bp_punto_tramo *tr = s->tramos + cmd->arg_off / 2;
        const size_t nt = nc < BP_PBIN_TRAMOS_MIN ? 0 : bp_puntos_tramos(&v->forma, c, nc, surf->w, surf->h, tr);
        if (nt > 0) cmd->n_args |= BP_PBIN_PUNTOS_TRAMOS;
        cmd->str_len = (uint16_t)(1u + (nt > 0 ? nt : nc));
    }
}

static int ao_tokenizar(ao_tub *t, uint64_t j, size_t n) {
    unsigned r = (unsigned)(j % t->W);
    bp_pbin_ctx *ctx = &t->k->base;
    int e = bp_pbin_on_chunk((int)r, j * (uint64_t)t->T, t->buf[r], n, ctx);
    if (!e && t->adelantar) {
        pthread_mutex_lock(&t->m);
        const bp_puntos_vista vista = t->vista;
        const bool firme = t->vista_firme;
        pthread_mutex_unlock(&t->m);
        if (firme) ao_adelantar(&ctx->slots[r], &vista, ctx->surf);
    }
    pthread_mutex_lock(&t->m);
    if (e) t->err = 1;
    else t->listo[r] = j + 1u;
    if (t->coord_espera) pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);
    return e;
}

/* Productores (cualquier hilo de G60): partes cosidas, en orden dentro de cada parte. Sitio en su trozo para los bytes desde
 * pos, hasta el final del trozo; espera a que entre en la ventana. NULL si el coordinador abandona. */
static uint8_t *ao_hueco(void *vc, uint64_t pos, size_t *n) {
    ao_tub *t = (ao_tub *)vc;
    const uint64_t j = pos / t->T;
    const size_t off = (size_t)(pos % t->T);
    if (*n > t->T - off) *n = t->T - off;
    if (j >= atomic_load_explicit(&t->sig, memory_order_acquire) + t->W) {
        pthread_mutex_lock(&t->m);
        while (!t->parar && j >= atomic_load_explicit(&t->sig, memory_order_acquire) + t->W) {
            t->prod_esperan++;
            pthread_cond_wait(&t->cv, &t->m);
            t->prod_esperan--;
        }
        int sal = t->parar;
        pthread_mutex_unlock(&t->m);
        if (sal) return NULL;
    }
    return t->buf[j % t->W] + off;
}

/* Los n bytes desde pos, de un solo trozo, ya están en su sitio; quien lo completa lo tokeniza. */
static int ao_puesto(void *vc, uint64_t pos, size_t n) {
    ao_tub *t = (ao_tub *)vc;
    const uint64_t j = pos / t->T;
    size_t antes = atomic_fetch_add_explicit(&t->lleno[j % t->W], n, memory_order_acq_rel);
    return antes + n == t->T && ao_tokenizar(t, j, t->T) ? -1 : 0;
}

static int ao_mapa8(void *vc, int hilo, uint64_t pos, const uint8_t *p, size_t n) {
    (void)hilo;
    for (size_t m; n > 0; pos += m, p += m, n -= m) {
        m = n;
        uint8_t *d = ao_hueco(vc, pos, &m);
        if (!d) return -1;
        memcpy(d, p, m);
        if (ao_puesto(vc, pos, m)) return -1;
    }
    return 0;
}

static void *ao_conductor(void *a) {
    ao_tub *t = (ao_tub *)a;
    uint64_t tot = 0;
    int rc = g60_flujo(&t->cfg, &tot);
    if (rc == 0 && (tot % t->T) != 0) {
        /* Último trozo, incompleto: ya está copiado entero (g60_flujo ha vuelto). */
        if (ao_tokenizar(t, tot / t->T, (size_t)(tot % t->T))) rc = -1;
    }
    pthread_mutex_lock(&t->m);
    t->rc = rc;
    t->total = tot;
    t->fin = 1;
    pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);
    return NULL;
}

/* Cuerpo de bp_k5_on_wave para una ranura (mismas operaciones y en el mismo orden). */
static int ao_un_trozo(bp_k5_ctx *k, bp_pbin_slot *s) {
    bp_pbin_ctx *ctx = &k->base;
    s->active = false;
    /* Como bp_k5_on_wave, salvo que head/tail solo se exigen si el trozo se tokenizó (s->ok): uno que no (imagen en
     * línea, binario) puede quedar con head_off > tail_off = 0 y va entero a la costura; K5 lo tomaba por
     * discontinuidad y seguía en serie el resto del segmento. */
    if (s->global_off != k->consumed ||
        (s->ok && (s->head_off > s->raw_len || s->tail_off > s->raw_len || s->head_off > s->tail_off))) {
        return -1;
    }
    size_t need = ctx->seam_len + s->raw_len;
    if (need < ctx->seam_len || !bp_pbin_seam_reserve(ctx, need)) {
        k->fatal = true;
        return -1;
    }
    bool tope = bp_k5_tope_salta(k); /* K5_TOPE */
    if (s->ok && !tope) {
        if (s->head_off > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->head_off);
            ctx->seam_len += s->head_off;
        }
        bool seam_clean = false;
        bp_pbin_scan_seam(ctx->seam_buf, ctx->seam_len, &seam_clean);
        if (seam_clean) {
            bp_pbin_exec_seam(ctx, ctx->seam_len);
            bp_pbin_replay_slot(ctx, s);
            size_t tlen = s->raw_len - s->tail_off;
            if (tlen > 0) memcpy(ctx->seam_buf, s->raw + s->tail_off, tlen);
            ctx->seam_len = tlen;
            k->consumed += s->raw_len;
            return 0;
        }
        size_t rem_len = s->raw_len - s->head_off;
        if (rem_len > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw + s->head_off, rem_len);
            ctx->seam_len += rem_len;
        }
    } else {
        if (s->raw_len > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->raw_len);
            ctx->seam_len += s->raw_len;
        }
    }
    bool dummy_clean = false;
    size_t safe_end = tope ? 0 : bp_pbin_scan_seam(ctx->seam_buf, ctx->seam_len, &dummy_clean);
    bp_pbin_exec_seam(ctx, safe_end);
    if (!tope) bp_k5_tope_fija(k); /* K5_TOPE */
    k->consumed += s->raw_len;
    return 0;
}

static int ao_tub_segmento(bp_k5_ctx *k, bp_doc *doc, const bp_cr_seg *sg, int num_threads) {
    if (sg->mode != BP_CR_FLATE || sg->len < AO_MIN) return 1;
    if (doc->mem_budget_bytes != 0 && doc->mem_budget_bytes < AO_MEM_MIN) return 1;
    int h = num_threads - AO_RESTA;
    if (h < 2) h = 2;
    if (h > G60_MAX_HILOS) h = G60_MAX_HILOS;
    ao_tub *t = (ao_tub *)calloc(1, sizeof(ao_tub));
    if (!t) return 1;
    t->k = k;
    t->T = AO_TROZO;
    t->W = AO_VENT;
    for (unsigned r = 0; r < t->W; r++) {
        if (!(t->buf[r] = (uint8_t *)malloc(t->T))) {
            for (unsigned q = 0; q < r; q++) free(t->buf[q]);
            free(t);
            return 1;
        }
        atomic_init(&t->lleno[r], 0);
    }
    atomic_init(&t->sig, 0);
    if (pthread_mutex_init(&t->m, NULL) != 0) {
        for (unsigned r = 0; r < t->W; r++) free(t->buf[r]);
        free(t);
        return 1;
    }
    pthread_cond_init(&t->c, NULL);
    pthread_cond_init(&t->cv, NULL);
    /* Zonas como las de Galgo para flujos medianos: varias por hilo. Con la zona base de 1 MiB, G60 la acorta a
     * 2 MiB / razón y las partes caben en 4 * zona base, así que g60_recortar no libera las ranuras en cada parte
     * (con 256 KiB y razón 4 las liberaba siempre: 3,4 veces más fallos de página). */
    size_t zona = sg->len / ((size_t)h * 4u);
    if (zona > AO_ZONA) zona = AO_ZONA;
    if (zona < 64u * 1024u) zona = 64u * 1024u;
    t->cfg.fd = (doc->owns_mmap && doc->fd >= 0) ? doc->fd : -1;
    t->cfg.src = doc->data;
    t->cfg.pos = (int64_t)sg->off;
    t->cfg.len = (int64_t)sg->len;
    t->cfg.hilos = h;
    t->cfg.zona = zona;
    t->cfg.zona_ini = zona < AO_ZONA_INI ? zona : AO_ZONA_INI;
    t->cfg.parar = 0;
    t->cfg.mapa8 = ao_mapa8;
    t->cfg.mapa16 = NULL;
    t->cfg.hueco = ao_hueco;
    t->cfg.puesto = ao_puesto;
    t->cfg.fin_parte = NULL;
    t->cfg.ctx = t;

    bp_pbin_ctx *ctx = &k->base;
    for (int q = 0; q < BP_PBIN_MAX_SLOTS; q++) ctx->slots[q].active = false;
    k->consumed = 0;
    t->adelantar = ctx->puntos.a70 && !ctx->puntos.contar;
    t->vista = ctx->vista;
    t->vista_firme = ctx->vista_firme;

    pthread_t cond;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1024u * 1024u);
    int lanz = pthread_create(&cond, &at, ao_conductor, t);
    pthread_attr_destroy(&at);
    if (lanz != 0) {
        pthread_cond_destroy(&t->c);
        pthread_cond_destroy(&t->cv);
        pthread_mutex_destroy(&t->m);
        for (unsigned r = 0; r < t->W; r++) free(t->buf[r]);
        free(t);
        return 1;
    }

    int rc_rep = 0;
    for (uint64_t j = 0;; j++) {
        unsigned r = (unsigned)(j % t->W);
        pthread_mutex_lock(&t->m);
        while (t->listo[r] != j + 1u && !t->fin && !t->err) {
            /* Antes de dormir, que sigan los productores a los que la ventana ya deja pasar. */
            if (t->prod_esperan > 0 && t->aviso != j) {
                t->aviso = j;
                pthread_cond_broadcast(&t->cv);
            }
            t->coord_espera = true;
            pthread_cond_wait(&t->c, &t->m);
            t->coord_espera = false;
        }
        bool hay = t->listo[r] == j + 1u;
        pthread_mutex_unlock(&t->m);
        if (!hay) break;
        ctx->hay_vista = false;
        rc_rep = ao_un_trozo(k, &ctx->slots[r]);
        /* Solo este hilo escribe t->vista: aquí la lee sin m. */
        ctx->vista_firme = ctx->hay_vista && memcmp(&t->vista, &ctx->vista, sizeof(t->vista)) == 0;
        atomic_store_explicit(&t->lleno[r], 0, memory_order_relaxed);
        pthread_mutex_lock(&t->m);
        t->listo[r] = 0;
        t->vista = ctx->vista;
        t->vista_firme = ctx->vista_firme;
        atomic_store_explicit(&t->sig, j + 1u, memory_order_release);
        if (rc_rep != 0) t->parar = 1;
        /* Un productor parado por la ventana va W trozos por delante: donde despertarlo cuesta una llamada al
         * sistema cara no se le avisa a cada trozo, sino cada AO_AVISO (y al abandonar). */
        if (rc_rep != 0 || (t->prod_esperan > 0 && j + 1u - t->aviso >= AO_AVISO(t->W))) {
            t->aviso = j + 1u;
            pthread_cond_broadcast(&t->cv);
        }
        pthread_mutex_unlock(&t->m);
        if (rc_rep != 0) break;
    }
    pthread_mutex_lock(&t->m);
    t->parar = 1;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->m);
    pthread_join(cond, NULL);

    for (int q = 0; q < BP_PBIN_MAX_SLOTS; q++) ctx->slots[q].active = false;
    int res;
    if (t->rc == 0 && !t->err && rc_rep == 0 && k->consumed == t->total) res = 0;
    else if (k->consumed == 0 && t->rc == 1) res = 1;
    else res = 2;
    pthread_cond_destroy(&t->c);
    pthread_cond_destroy(&t->cv);
    pthread_mutex_destroy(&t->m);
    for (unsigned r = 0; r < t->W; r++) free(t->buf[r]);
    free(t);
    return res;
}

#endif /* BP_AO_TUB_INC */
