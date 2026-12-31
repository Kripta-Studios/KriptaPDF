/* SPDX-License-Identifier: AGPL-3.0-only */
/* AO_TUB (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_AO_TUB (src/kripta_profile.h);
 * bp_render.c lo incluye justo antes de bp_k5_exec_contenido.
 *
 * Un segmento Flate grande, sin barreras entre descomprimir, tokenizar y reproducir. En las olas de K5
 * (bp_par_flate_run) la reproducción en serie espera a que acabe la ola, y los demás hilos, a la
 * reproducción; con núcleos desiguales, además, cada ola dura lo que su tramo más lento. Aquí:
 *   - la tubería continua de G60 (kripta_deflate_tuberia.inc: zonas repartidas sin barreras, cosedor en
 *     serie, entrega en paralelo) descomprime el segmento con su propio hilo conductor;
 *   - lo decodificado se escribe en trozos FIJOS de AO_TROZO bytes del flujo (j * AO_TROZO), en un
 *     anillo de W ranuras (AO_VENTANA, AO_VENT como mucho); el hilo que completa un trozo lo tokeniza con bp_pbin_on_chunk
 *     (la misma función de K5, ranura = j % W);
 *   - el coordinador (este hilo, con los ganchos de A70) reproduce los trozos en orden, cada uno como
 *     una ranura de K5 (bp_k5_absorbe), mientras la tubería sigue.
 * Ejecución especulativa: el hilo que tokeniza un trozo adelanta lo que pintan sus puntos (ao_adelantar) suponiendo
 * que se verán (CTM y forma) como los últimos del último trozo reproducido, si los del anterior ya se veían así. El
 * coordinador lo comprueba al reproducirlo; el dibujo no depende de si se acierta.
 * Los cortes no dependen de hilos ni de tiempos (siempre j * AO_TROZO): el resultado es
 * determinista. El contenido que se ejecuta y su orden son los de K5.
 *
 * Contrapresión. Un productor espera si su trozo j >= sig + W (sig: siguiente trozo que
 * reproduce el coordinador). Las partes se mapean en el orden del flujo y cada parte de forma
 * secuencial, así que los bytes del trozo sig nunca los retiene un productor parado: no hay
 * interbloqueo. Si el coordinador abandona (memoria, discontinuidad), los productores salen con -1
 * y g60_flujo termina.
 *
 * Varios segmentos (un /Contents de varios flujos) comparten la tubería: se descomprimen sin esperar a que se reproduzcan, y
 * sus trozos siguen la misma numeración en la misma ventana. Cada uno empieza un trozo. Con dos conductores, uno empieza
 * cuando el anterior ya ha repartido toda su entrada, para que no haya hilos parados entre los dos; lo que descomprima espera a
 * saber en qué trozo empieza (con_j0). Los que no son para la tubería los lee el coordinador cuando les toca. Si uno falla, no se
 * empieza ninguno más, y el coordinador abandona al llegar a él: hasta entonces, los que lo siguen esperan.
 *
 * Resultado de ao_tub_segmento: 0 segmento completo; 1 no aplicable y nada consumido (sigue la
 * ruta original); 2 parcial: k->consumed es exacto y el llamador reanuda en serie desde ahí, como
 * la reanudación de K5 tras un fallo de bp_par_flate_run. Tras un 1 o un 2 hay que cerrar la tubería; con otra
 * se puede seguir desde el segmento siguiente. */

#if !defined(KRIPTA_K5) || !defined(KRIPTA_G60)
#error "KRIPTA_AO_TUB requiere KRIPTA_K5 y KRIPTA_G60"
#endif

#define G60_PREAD(fd, dst, n, off) bp_pread_fd((fd), (dst), (n), (off))
#define AO_G60_RETENER 8u /* g60_recortar: ranuras retenidas hasta 8 * zona_base */
#include "flujos/kripta_deflate_tuberia.inc"

#define AO_TROZO ((size_t)1024u * 1024u)
#define AO_VENT KRIPTA_AO_VENT
#define AO_RESTA 2 /* sin A70, hilos que no leen */
/* Trozos reproducidos entre avisos a los productores parados por la ventana: media ventana en Linux, donde cada
 * despertar cuesta decenas de microsegundos; uno donde es barato (macOS), para que sigan cuanto antes. */
#if defined(__linux__)
#define AO_AVISO(W) ((W) / 2u)
/* Trozos de la ventana: cuatro por hilo que lee. Las ranuras se usan por turno, así que se tocan todas aunque el
 * coordinador vaya al día: con pocos hilos, la ventana entera solo añade memoria y fallos de página. */
#define AO_VENTANA(h) (4u * (unsigned)(h) < AO_VENT ? 4u * (unsigned)(h) : (unsigned)AO_VENT)
#else
#define AO_AVISO(W) 1u
#define AO_VENTANA(h) ((unsigned)AO_VENT)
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

enum { AO_CONDUCTORES = 2 };

/* Un segmento (bajo m, salvo lo atómico). */
typedef struct ao_segmento {
    const bp_cr_seg *sg; /* NULL: no va por la tubería */
    struct ao_tub *t;
    uint64_t j0, j1;     /* sus trozos: [j0, j1) */
    _Atomic int con_j0;  /* j0 ya vale y no cambia */
    uint64_t total;
    bool con_total;      /* antes de entregar lo último */
    bool con_j1;         /* con_j0 y con_total: j1 vale */
    _Atomic size_t resto; /* bytes del último trozo, si no es entero */
    _Atomic uint64_t ultimo;
    bool leido;          /* ese trozo ya está tokenizado (solo de quien lo completa y, después, de su conductor) */
    int fin;             /* su conductor ha terminado con él */
    int rc;              /* de g60_flujo */
    g60_cfg cfg;
} ao_segmento;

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
    unsigned avisos;                /* los dados a cv (bajo m) */
    uint64_t aviso;                 /* valor de sig en el último aviso a cv (bajo m) */
    int parar;                      /* el coordinador abandona */
    int err;                        /* fallo al tokenizar (memoria) */
    ao_segmento *seg;               /* los de la página */
    int n_seg;
    ao_segmento *turno;             /* el que toma el próximo conductor libre, cuando reparte sea NULL; NULL, ninguno (bajo m) */
    ao_segmento *reparte;           /* el último que ha empezado, si le queda entrada por repartir (bajo m) */
    int hilos;                      /* de cada segmento, como mucho */
    uint64_t j;                     /* siguiente que mira el coordinador (solo suyo) */
    pthread_t conductor[AO_CONDUCTORES];
    int conductores;
    bool adelantar;                 /* los puntos van a las bandas: compensa adelantarlos */
    bp_puntos_vista vista;          /* las del intérprete al acabar el último trozo reproducido (bajo m) */
    bool vista_firme;
    bp_mat ctm;                     /* como vista, con la CTM */
    bool ctm_firme;
} ao_tub;

/* Los tramos de la orden cmd de piezas vista como v, para bp_pbin_piezas. En f y k, la forma de la anterior. */
static void bp_piezas_adelantar(bp_pbin_slot *s, const bp_pbin_cmd *cmd, const bp_puntos_vista *v, const bp_surface *surf,
                                bp_pieza_clave *k, bp_pieza_forma *f, bool *hay) {
    bp_piezas_cab cab;
    bp_pieza pz;
    bp_pieza_clave q;
    memcpy(&cab, s->nums + cmd->arg_off, sizeof(cab));
    bp_piezas_de_cab(&cab, &pz);
    if (surf->w > BP_PIEZA_SUP_MAX || surf->h > BP_PIEZA_SUP_MAX ||
        !bp_pieza_clave_de(&pz, v->ctm, v->grosor, (int)v->remate, &q)) {
        return;
    }
    if (!*hay || memcmp(&q, k, sizeof(q)) != 0) {
        *hay = bp_pieza_forma_de(&q, f);
        *k = q;
        if (!*hay) return;
    }
    const size_t de = s->pz_len;
    const double *p = s->nums + cmd->arg_off + BP_PIEZAS_CAB;
    for (uint32_t i = 0; i < cmd->str_off; i += BP_PUNTOS_BUFER) {
        float c[2 * BP_PUNTOS_BUFER];
        const uint32_t m = cmd->str_off - i < BP_PUNTOS_BUFER ? cmd->str_off - i : BP_PUNTOS_BUFER;
        const uint32_t nc = bp_piezas_centros(&v->ctm, f, p + 2 * i, m, surf, c);
        for (size_t j = 0, hechas; j < nc; j += hechas) {
            if (s->pz_len + BP_PIEZAS_TRAMOS > s->pz_cap) {
                const size_t cap = s->pz_cap ? 2 * s->pz_cap : 16 * BP_PIEZAS_TRAMOS;
                bp_punto_tramo *t = (bp_punto_tramo *)realloc(s->pz_tramos, cap * sizeof(*t));
                if (!t) {
                    s->pz_len = de;
                    return;
                }
                s->pz_tramos = t;
                s->pz_cap = cap;
            }
            s->pz_len += bp_piezas_reducir(f, c + 2 * j, nc - j, surf->w, surf->h, s->pz_tramos + s->pz_len, &hechas);
        }
    }
    if (s->pz_len - de > UINT32_MAX) return;
    cab.hechos = 1;
    cab.tramos = de;
    cab.n_tramos = (uint32_t)(s->pz_len - de);
    memcpy(s->nums + cmd->arg_off, &cab, sizeof(cab));
}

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
    s->pz_len = 0;
    bp_pieza_clave pz_clave;
    bp_pieza_forma pz_forma;
    bool hay_pz = false;
    const bool redondos = v->forma.qa > 0.0;
    for (size_t i = 0; i < s->cmds_len; i++) {
        bp_pbin_cmd *cmd = &s->cmds[i];
        if (cmd->kind == BP_PBIN_PIEZAS) bp_piezas_adelantar(s, cmd, v, surf, &pz_clave, &pz_forma, &hay_pz);
        if (cmd->kind != BP_PBIN_PUNTOS || !redondos || cmd->str_off >= UINT16_MAX) continue;
        float *c = s->centros + cmd->arg_off;
        const uint32_t nc = bp_puntos_centros(&v->ctm, s->nums + cmd->arg_off, cmd->str_off, surf, c);
        bp_punto_tramo *tr = s->tramos + cmd->arg_off / 2;
        const size_t nt = nc < BP_PBIN_TRAMOS_MIN ? 0 : bp_puntos_tramos(&v->forma, c, nc, surf->w, surf->h, tr);
        if (nt > 0) cmd->n_args |= BP_PBIN_PUNTOS_TRAMOS;
        cmd->str_len = (uint16_t)(1u + (nt > 0 ? nt : nc));
    }
}

/* Con m: despierta a quien espera en cv. */
static void ao_avisar(ao_tub *t) {
    t->avisos++;
    pthread_cond_broadcast(&t->cv);
}

static int ao_tokenizar(const ao_segmento *sg, uint64_t j, size_t n) {
    ao_tub *const t = sg->t;
    unsigned r = (unsigned)(j % t->W);
    bp_pbin_ctx *ctx = &t->k->base;
    int e = bp_pbin_on_chunk((int)r, (j - sg->j0) * (uint64_t)t->T, t->buf[r], n, ctx);
    bool texto = false;
    if (!e) {
        pthread_mutex_lock(&t->m);
        const bp_puntos_vista vista = t->vista;
        const bp_mat ctm = t->ctm;
        const bool firme = t->adelantar && t->vista_firme, ctm_firme = t->ctm_firme;
        pthread_mutex_unlock(&t->m);
        if (firme) ao_adelantar(&ctx->slots[r], &vista, ctx->surf);
        bp_pbin_anotar(&ctx->slots[r], ctm_firme ? &ctm : NULL, ctx->surf);
        texto = bp_texto_partir(&ctx->textos, &ctx->slots[r], j, ctx->surf);
    }
    pthread_mutex_lock(&t->m);
    if (e) t->err = 1;
    else t->listo[r] = j + 1u;
    if (t->coord_espera) pthread_cond_signal(&t->c);
    if (texto && bp_texto_hay_piezas(&ctx->textos)) ao_avisar(t);
    pthread_mutex_unlock(&t->m);
    bp_texto_ayudar(ctx, false);
    return e;
}

/* Con m: duerme en cv, o antes adelanta una pieza de texto si hay. Mientras ayuda no tiene m: si entretanto ha habido un aviso,
 * no duerme, porque podía ser el último. */
static void ao_esperar(ao_tub *t) {
    bp_pbin_ctx *const ctx = &t->k->base;
    if (bp_texto_hay_piezas(&ctx->textos)) {
        const unsigned avisos = t->avisos;
        pthread_mutex_unlock(&t->m);
        const bool algo = bp_texto_ayudar(ctx, true);
        pthread_mutex_lock(&t->m);
        if (algo || t->avisos != avisos) return;
    }
    pthread_cond_wait(&t->cv, &t->m);
}

/* Productores (cualquier hilo de G60): partes cosidas, en orden dentro de cada parte. Sitio en su trozo para los bytes desde
 * pos, hasta el final del trozo; espera a que entre en la ventana. NULL si el coordinador abandona. */
static uint8_t *ao_hueco(void *vc, uint64_t pos, size_t *n) {
    ao_segmento *const sg = (ao_segmento *)vc;
    ao_tub *const t = sg->t;
    if (!atomic_load_explicit(&sg->con_j0, memory_order_acquire)) {
        pthread_mutex_lock(&t->m);
        while (!t->parar && !sg->con_j0) ao_esperar(t);
        const int sal = t->parar;
        pthread_mutex_unlock(&t->m);
        if (sal) return NULL;
    }
    const uint64_t j = sg->j0 + pos / t->T;
    const size_t off = (size_t)(pos % t->T);
    if (*n > t->T - off) *n = t->T - off;
    if (j >= atomic_load_explicit(&t->sig, memory_order_acquire) + t->W) {
        pthread_mutex_lock(&t->m);
        while (!t->parar && j >= atomic_load_explicit(&t->sig, memory_order_acquire) + t->W) {
            t->prod_esperan++;
            ao_esperar(t);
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
    ao_segmento *const sg = (ao_segmento *)vc;
    ao_tub *const t = sg->t;
    const uint64_t j = sg->j0 + pos / t->T;
    const size_t hay = n + atomic_fetch_add_explicit(&t->lleno[j % t->W], n, memory_order_acq_rel);
    if (hay == t->T) return ao_tokenizar(sg, j, hay) ? -1 : 0;
    /* El último, incompleto: ao_total es anterior a la entrega de sus últimos bytes, y esta suma, a quien los puso. */
    if (hay != atomic_load_explicit(&sg->resto, memory_order_acquire) ||
        j != atomic_load_explicit(&sg->ultimo, memory_order_relaxed)) {
        return 0;
    }
    sg->leido = true;
    return ao_tokenizar(sg, j, hay) ? -1 : 0;
}

static ao_segmento *ao_siguiente(const ao_tub *t, const ao_segmento *sg) {
    for (int i = (int)(sg - t->seg) + 1; i < t->n_seg; i++) {
        if (t->seg[i].sg) return &t->seg[i];
    }
    return NULL;
}

/* Al segmento sg no le queda entrada por repartir: puede empezar el siguiente. */
static void ao_sin_zonas(void *vc) {
    ao_segmento *const sg = (ao_segmento *)vc;
    ao_tub *const t = sg->t;
    pthread_mutex_lock(&t->m);
    if (t->reparte == sg) {
        t->reparte = NULL;
        ao_avisar(t);
    }
    pthread_mutex_unlock(&t->m);
}

/* sg->j0 y sg->total ya se saben (con m): dónde acaba, y dónde empieza el siguiente. */
static void ao_enlazar(ao_tub *t, ao_segmento *sg) {
    for (;;) {
        const uint64_t enteros = sg->total / t->T;
        const size_t resto = (size_t)(sg->total % t->T);
        sg->j1 = sg->j0 + enteros + (resto != 0);
        sg->con_j1 = true;
        atomic_store_explicit(&sg->ultimo, sg->j0 + enteros, memory_order_relaxed);
        atomic_store_explicit(&sg->resto, resto, memory_order_release);
        atomic_store_explicit(&sg->con_j0, 1, memory_order_release);
        ao_segmento *sig = ao_siguiente(t, sg);
        if (!sig) break;
        sig->j0 = sg->j1;
        if (!sig->con_total) {
            atomic_store_explicit(&sig->con_j0, 1, memory_order_release);
            break;
        }
        sg = sig;
    }
    ao_avisar(t);
}

/* El segmento sg tiene n bytes. */
static void ao_total(void *vc, uint64_t n) {
    ao_segmento *const sg = (ao_segmento *)vc;
    ao_tub *const t = sg->t;
    pthread_mutex_lock(&t->m);
    sg->total = n;
    sg->con_total = true;
    if (sg->con_j0) ao_enlazar(t, sg);
    pthread_mutex_unlock(&t->m);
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

/* La tubería de G60 para el segmento s. */
static void ao_configurar(ao_segmento *s) {
    ao_tub *const t = s->t;
    const bp_doc *const doc = t->k->base.doc;
    const bp_cr_seg *const sg = s->sg;
    g60_cfg *const cfg = &s->cfg;
    /* Uno pequeño no da trabajo a todos, y crearlos cuesta. */
    const int h = sg->len / AO_MIN < (size_t)t->hilos ? 1 + (int)(sg->len / AO_MIN) : t->hilos;
    /* Varias zonas por hilo. Con la zona base de 1 MiB, G60 la acorta a 2 MiB / razón y las partes caben en
     * 4 * zona base, así que g60_recortar no libera las ranuras en cada parte (con una zona base menor lo haría, y
     * cada parte volvería a fallar sus páginas de memoria). */
    size_t zona = sg->len / ((size_t)h * 4u);
    if (zona > AO_ZONA) zona = AO_ZONA;
    if (zona < 64u * 1024u) zona = 64u * 1024u;
    cfg->fd = (doc->owns_mmap && doc->fd >= 0) ? doc->fd : -1;
    cfg->src = doc->data;
    cfg->pos = (int64_t)sg->off;
    cfg->len = (int64_t)sg->len;
    cfg->hilos = h;
    cfg->zona = zona;
    cfg->zona_ini = zona < AO_ZONA_INI ? zona : AO_ZONA_INI;
    cfg->fichas = 1; /* los marcadores casi nunca desaparecen de un contenido */
    cfg->parar = 0;
    cfg->mapa8 = ao_mapa8;
    cfg->hueco = ao_hueco;
    cfg->puesto = ao_puesto;
    cfg->fin_parte = NULL;
    cfg->sin_zonas = ao_sin_zonas;
    cfg->total = ao_total;
    cfg->ctx = s;
}

static void *ao_conductor(void *a) {
    ao_tub *const t = (ao_tub *)a;
    pthread_mutex_lock(&t->m);
    for (;;) {
        while (t->turno && t->reparte && !t->parar && !t->err) pthread_cond_wait(&t->cv, &t->m);
        ao_segmento *const sg = t->turno;
        if (!sg || t->parar || t->err) break;
        t->turno = ao_siguiente(t, sg);
        t->reparte = sg;
        pthread_mutex_unlock(&t->m);
        ao_configurar(sg);
        uint64_t tot = 0;
        int rc = g60_flujo(&sg->cfg, &tot);
        /* Si el último trozo es incompleto y lo que venía detrás no traía bytes, nadie lo ha visto completo. */
        if (rc == 0 && (tot % t->T) != 0 && !sg->leido && ao_tokenizar(sg, sg->j0 + tot / t->T, (size_t)(tot % t->T))) rc = -1;
        ao_sin_zonas(sg); /* por si no ha llegado a repartir */
        pthread_mutex_lock(&t->m);
        sg->rc = rc;
        sg->fin = 1;
        if (rc != 0) t->turno = NULL;
        pthread_cond_signal(&t->c);
    }
    ao_avisar(t); /* el otro conductor puede estar esperando para nada */
    pthread_mutex_unlock(&t->m);
    return NULL;
}

/* Una ranura: como en bp_k5_on_wave, salvo que head/tail solo se exigen si el trozo se tokenizó (s->ok). Uno que no
 * (imagen en línea, binario) puede quedar con head_off > tail_off = 0 y va entero a la costura. */
static int ao_un_trozo(bp_k5_ctx *k, bp_pbin_slot *s) {
    s->active = false;
    if (s->global_off != k->consumed ||
        (s->ok && (s->head_off > s->raw_len || s->tail_off > s->raw_len || s->head_off > s->tail_off))) {
        return -1;
    }
    return bp_k5_absorbe(k, s);
}

static bool ao_admite(const bp_doc *doc, const bp_cr_seg *sg) {
    return sg->mode == BP_CR_FLATE && sg->len >= AO_MIN && (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= AO_MEM_MIN);
}

/* Todos los hilos de la tubería han acabado, o van a hacerlo sin esperar al coordinador. NULL-safe. */
static void ao_tub_cerrar(ao_tub *t) {
    if (!t) return;
    pthread_mutex_lock(&t->m);
    t->parar = 1;
    ao_avisar(t);
    pthread_mutex_unlock(&t->m);
    for (int i = 0; i < t->conductores; i++) pthread_join(t->conductor[i], NULL);
    for (int q = 0; q < BP_PBIN_MAX_SLOTS; q++) t->k->base.slots[q].active = false;
    bp_textos_cerrar(&t->k->base);
    pthread_cond_destroy(&t->c);
    pthread_cond_destroy(&t->cv);
    pthread_mutex_destroy(&t->m);
    for (unsigned r = 0; r < t->W; r++) free(t->buf[r]);
    free(t->seg);
    free(t);
}

/* Empieza a leer los segmentos desde..n - 1 de segs que admite la tubería. NULL si no hay ninguno o si no se puede. */
static ao_tub *ao_tub_abrir(bp_k5_ctx *k, bp_doc *doc, const bp_cr_seg *segs, int desde, int n, int num_threads) {
    while (desde < n && !ao_admite(doc, &segs[desde])) desde++;
    if (desde >= n) return NULL;
    /* Con A70 leen tantos hilos como tiene la página: leer es casi todo el trabajo (descomprimir, tokenizar y adelantar
     * los puntos), y el coordinador y las bandas pasan dormidos la mayor parte del tiempo. Restarlos dejaba núcleos
     * parados: con 4 hilos, dos de cuatro. Si pintar cuesta más que leer, la ventana frena a los que leen. */
    int h = k->base.puntos.a70 ? num_threads : num_threads - AO_RESTA;
    if (h < 2) h = 2;
    if (h > G60_MAX_HILOS) h = G60_MAX_HILOS;
    ao_tub *t = (ao_tub *)calloc(1, sizeof(ao_tub));
    if (!t) return NULL;
    t->seg = (ao_segmento *)calloc((size_t)n, sizeof(*t->seg));
    if (!t->seg) {
        free(t);
        return NULL;
    }
    t->n_seg = n;
    int admitidos = 0;
    for (int i = desde; i < n; i++) {
        t->seg[i].t = t;
        if (!ao_admite(doc, &segs[i])) continue;
        t->seg[i].sg = &segs[i];
        admitidos++;
    }
    t->turno = &t->seg[desde];
    atomic_init(&t->turno->con_j0, 1); /* j0 = 0 */
    t->k = k;
    t->T = AO_TROZO;
    t->W = AO_VENTANA(h);
    t->hilos = h;
    bool ok = true;
    for (unsigned r = 0; r < t->W && ok; r++) {
        ok = (t->buf[r] = (uint8_t *)malloc(t->T)) != NULL;
        atomic_init(&t->lleno[r], 0);
    }
    atomic_init(&t->sig, 0);
    ok = ok && bp_textos_abrir(&k->base.textos);
    if (ok && pthread_mutex_init(&t->m, NULL) != 0) {
        bp_textos_cerrar(&k->base);
        ok = false;
    }
    if (ok) {
        k->base.textos.no = !k->base.puntos.a70;
        pthread_cond_init(&t->c, NULL);
        pthread_cond_init(&t->cv, NULL);
        bp_pbin_ctx *ctx = &k->base;
        for (int q = 0; q < BP_PBIN_MAX_SLOTS; q++) ctx->slots[q].active = false;
        t->adelantar = ctx->puntos.a70 && !ctx->puntos.contar;
        t->vista = ctx->vista;
        t->vista_firme = ctx->vista_firme;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 1024u * 1024u);
        while (t->conductores < AO_CONDUCTORES && t->conductores < admitidos &&
               bp_hilo_crear(&t->conductor[t->conductores], &at, ao_conductor, t) == 0) {
            t->conductores++;
        }
        ok = t->conductores > 0;
        pthread_attr_destroy(&at);
        if (!ok) {
            bp_textos_cerrar(ctx);
            pthread_cond_destroy(&t->c);
            pthread_cond_destroy(&t->cv);
            pthread_mutex_destroy(&t->m);
        }
    }
    if (!ok) {
        for (unsigned r = 0; r < t->W; r++) free(t->buf[r]);
        free(t->seg);
        free(t);
        return NULL;
    }
    return t;
}

/* Reproduce el segmento i de los que se abrieron con t. */
static int ao_tub_segmento(ao_tub *t, int i) {
    bp_k5_ctx *const k = t->k;
    bp_pbin_ctx *const ctx = &k->base;
    ao_segmento *const sg = &t->seg[i];
    if (!sg->sg) return 1;
    k->consumed = 0;
    if (t->j == 0) { /* lo que se ve al empezar: lo que haya dejado el contenido de antes */
        pthread_mutex_lock(&t->m);
        t->ctm = ctx->gs_stack[ctx->gs_top].ctm;
        t->ctm_firme = true;
        if (bp_texto_publicar(&ctx->textos, &ctx->gs_stack[ctx->gs_top], true)) ao_avisar(t);
        pthread_mutex_unlock(&t->m);
    }
    int rc_rep = 0;
    bool completo = false;
    for (;; t->j++) {
        const uint64_t j = t->j;
        unsigned r = (unsigned)(j % t->W);
        pthread_mutex_lock(&t->m);
        /* Tras el último trozo del segmento, el j es ya del siguiente: solo falta que acabe su conductor. */
        while ((t->listo[r] != j + 1u || (sg->con_j1 && j == sg->j1)) && !sg->fin && !t->err) {
            /* Antes de dormir, que sigan los productores a los que la ventana ya deja pasar. */
            if (t->prod_esperan > 0 && t->aviso != j) {
                t->aviso = j;
                ao_avisar(t);
            }
            t->coord_espera = true;
            pthread_cond_wait(&t->c, &t->m);
            t->coord_espera = false;
        }
        const bool todos = sg->con_j1 && j == sg->j1;
        completo = todos && sg->fin && sg->rc == 0;
        bool hay = !todos && t->listo[r] == j + 1u;
        pthread_mutex_unlock(&t->m);
        if (!hay) break;
        ctx->hay_vista = false;
        rc_rep = ao_un_trozo(k, &ctx->slots[r]);
        bp_texto_retirar(&ctx->textos, &ctx->slots[r]);
        /* Solo este hilo escribe t->vista: aquí la lee sin m. */
        ctx->vista_firme = ctx->hay_vista && memcmp(&t->vista, &ctx->vista, sizeof(t->vista)) == 0;
        atomic_store_explicit(&t->lleno[r], 0, memory_order_relaxed);
        pthread_mutex_lock(&t->m);
        t->listo[r] = 0;
        t->vista = ctx->vista;
        t->vista_firme = ctx->vista_firme;
        const bp_mat *const ctm = &ctx->gs_stack[ctx->gs_top].ctm;
        t->ctm_firme = memcmp(&t->ctm, ctm, sizeof(*ctm)) == 0;
        t->ctm = *ctm;
        if (bp_texto_publicar(&ctx->textos, &ctx->gs_stack[ctx->gs_top], t->ctm_firme)) ao_avisar(t);
        atomic_store_explicit(&t->sig, j + 1u, memory_order_release);
        if (rc_rep != 0) t->parar = 1;
        /* Un productor parado por la ventana va W trozos por delante: donde despertarlo cuesta una llamada al
         * sistema cara no se le avisa a cada trozo, sino cada AO_AVISO (y al abandonar). */
        if (rc_rep != 0 || (t->prod_esperan > 0 && j + 1u - t->aviso >= AO_AVISO(t->W))) {
            t->aviso = j + 1u;
            ao_avisar(t);
        }
        pthread_mutex_unlock(&t->m);
        if (rc_rep != 0) break;
    }
    pthread_mutex_lock(&t->m);
    const bool bien = completo && k->consumed == sg->total;
    const bool rechazado = sg->fin && sg->rc == 1;
    if (!bien) {
        t->parar = 1;
        ao_avisar(t);
    }
    pthread_mutex_unlock(&t->m);
    return bien ? 0 : k->consumed == 0 && rechazado ? 1 : 2;
}
