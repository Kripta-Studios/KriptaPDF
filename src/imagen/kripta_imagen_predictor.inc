/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imagen gigante con predictor PNG o TIFF, descomprimida y deshecha por varios hilos (Kripta Studios).
 * kripta_imagen_gigante.inc lo incluye.
 *
 * La tubería (kripta_deflate_tuberia.inc) entrega el flujo en partes de unos MiB, cada una a un hilo. Una fila solo depende
 * de la de arriba si su filtro es Arriba, Media o Paeth; con Ninguno, Izquierda y el predictor de TIFF, no. Cada hilo
 * deshace en su sitio las filas de su parte desde la primera que no depende de la anterior y deja una copia de la última
 * para la parte siguiente; después deshace las del principio, con la última de la parte de antes, que para entonces suele
 * estar. Si todas dependen, las partes avanzan a la vez en diagonal: cada una va por teselas (tramos de columnas, en todas
 * sus filas) y empieza cada tesela en cuanto la parte de antes ha acabado la suya.
 *
 * La fila partida entre dos partes es de la segunda, que recibe el trozo de la primera. Entre la parte k - 1 y la k está la
 * costura k. Solo se espera a partes anteriores, que ya han empezado: no hay esperas en círculo.
 *
 * Las filas deshechas van a la misma suma que sin predictor (kripta_imagen_gigante_caja.inc). Lo que no salga bien (flujo
 * dañado o más corto que la imagen, sin memoria) se deja como estaba, y el llamador lo dibuja en serie. */

enum { BP_PRED_COSTURAS = 64, BP_PRED_TESELAS = 16, BP_PRED_TESELA_MIN = 1536 };
#define BP_PRED_MEM_MAX ((size_t)64 << 20)   /* filas sueltas: en costuras y por hilo */
#define BP_PRED_COPIA_MAX ((size_t)256 << 20) /* copia de la superficie; y a lo sumo un cuarto del presupuesto del documento */

typedef struct bp_pred_costura {
    bool viva, espera;
    bool leida;           /* la parte que la lee ya ha acabado con ella */
    unsigned parte;       /* la que la lee */
    uint8_t *trozo;       /* principio de la fila partida, con su filtro; una fila entera de sitio */
    bool hay_trozo;
    uint8_t *ultima;      /* la última fila entera, deshecha */
    size_t hecho;         /* cuántos de sus bytes están ya */
    pthread_cond_t c;
} bp_pred_costura;

typedef struct bp_pred {
    bp_par_render_ctx *ctx;
    g60_caja *caja;       /* NULL: la fila va a bp_par_process_row */
    bool png;             /* cada fila lleva delante su filtro; si no, TIFF */
    bool a_rgb;           /* CMYK o indexada: a la caja va en RGB */
    size_t fila, paso;    /* bytes de una fila sin el filtro y con él */
    size_t bpp, tesela;
    int64_t filas;        /* las que hacen falta: [0, filas) */
    uint8_t *lado[G60_MAX_HILOS]; /* fila partida entre los dos tramos de una parte */
    uint8_t *rgb[G60_MAX_HILOS];
    bp_par_curso curso[G60_MAX_HILOS]; /* sin caja: lo que cada hilo tiene a medias entre una fila y otra */
    bp_pred_costura cos[BP_PRED_COSTURAS];
    uint8_t *libres[2 * BP_PRED_COSTURAS];
    int nlibres, ncond;
    bool error, hay_m;
    pthread_mutex_t m;
    uint8_t *copia;       /* lo que había en la superficie en las filas ya compuestas */
    uint8_t *copiada;
} bp_pred;

/* Los bytes de una parte y sus filas; la 0 es la partida, si la hay. */
typedef struct bp_pred_vista {
    uint8_t *a, *b;
    size_t na, nb;
    size_t o;             /* bytes de la fila 0 que son de partes anteriores */
    size_t paso;
    uint8_t *trozo, *lado;
} bp_pred_vista;

/* ---------------------------------------------------------------- costuras (con el cerrojo) */

static uint8_t *bp_pred_pedir(bp_pred *p) {
    return p->nlibres ? p->libres[--p->nlibres] : (uint8_t *)malloc(p->paso);
}

static void bp_pred_soltar(bp_pred *p, uint8_t *f) {
    if (f) p->libres[p->nlibres++] = f; /* cabe: hay a lo sumo dos por costura */
}

static void bp_pred_avisar(bp_pred_costura *c) {
    if (c->espera) pthread_cond_broadcast(&c->c);
    c->espera = false;
}

static void bp_pred_dormir(bp_pred *p, bp_pred_costura *c) {
    c->espera = true;
    pthread_cond_wait(&c->c, &p->m);
}

static int bp_pred_fallar(bp_pred *p) {
    pthread_mutex_lock(&p->m);
    p->error = true;
    for (int i = 0; i < BP_PRED_COSTURAS; i++) bp_pred_avisar(&p->cos[i]);
    pthread_mutex_unlock(&p->m);
    return -1;
}

/* Abre la costura de la parte k, cuando la k - BP_PRED_COSTURAS haya soltado el sitio. NULL si hay que abandonar. */
static bp_pred_costura *bp_pred_abrir(bp_pred *p, unsigned k, bool trozo, bool ultima) {
    bp_pred_costura *c = &p->cos[k % BP_PRED_COSTURAS];
    bool bien = true;
    pthread_mutex_lock(&p->m);
    while (c->viva && !p->error) bp_pred_dormir(p, c);
    if (p->error) {
        bien = false;
    } else {
        c->viva = true;
        c->leida = false;
        c->parte = k;
        c->hay_trozo = false;
        c->hecho = 0;
        c->trozo = trozo ? bp_pred_pedir(p) : NULL;
        c->ultima = ultima ? bp_pred_pedir(p) : NULL;
        bien = (!trozo || c->trozo) && (!ultima || c->ultima);
    }
    pthread_mutex_unlock(&p->m);
    return bien ? c : NULL;
}

/* Espera el trozo de la costura de la parte k, si lo pide, y los primeros `hasta` bytes de la última fila. */
static bp_pred_costura *bp_pred_esperar(bp_pred *p, unsigned k, bool trozo, size_t hasta) {
    bp_pred_costura *c = &p->cos[k % BP_PRED_COSTURAS];
    pthread_mutex_lock(&p->m);
    while (!p->error && !(c->viva && c->parte == k && (!trozo || c->hay_trozo) && c->hecho >= hasta)) bp_pred_dormir(p, c);
    const bool bien = !p->error;
    pthread_mutex_unlock(&p->m);
    return bien ? c : NULL;
}

/* La costura se cierra cuando está leída y completa: quien no necesita la última fila puede acabar antes de que esté. */
static void bp_pred_cerrar(bp_pred *p, bp_pred_costura *c) {
    if (!c->leida || !c->hay_trozo || (p->png && c->hecho < p->fila)) return;
    bp_pred_soltar(p, c->trozo);
    bp_pred_soltar(p, c->ultima);
    c->trozo = c->ultima = NULL;
    c->viva = false;
}

static void bp_pred_publicar(bp_pred *p, bp_pred_costura *c, bool trozo, size_t hecho) {
    pthread_mutex_lock(&p->m);
    if (trozo) c->hay_trozo = true;
    if (hecho > c->hecho) c->hecho = hecho;
    bp_pred_cerrar(p, c);
    bp_pred_avisar(c);
    pthread_mutex_unlock(&p->m);
}

static void bp_pred_leida(bp_pred *p, bp_pred_costura *c) {
    pthread_mutex_lock(&p->m);
    c->leida = true;
    bp_pred_cerrar(p, c);
    bp_pred_avisar(c);
    pthread_mutex_unlock(&p->m);
}

/* ---------------------------------------------------------------- filas */

/* Copia n bytes de la parte desde el byte `desde`. */
static void bp_pred_copiar(const bp_pred_vista *v, uint8_t *d, size_t desde, size_t n) {
    if (desde < v->na) {
        const size_t m = v->na - desde < n ? v->na - desde : n;
        memcpy(d, v->a + desde, m);
        d += m;
        desde += m;
        n -= m;
    }
    if (n) memcpy(d, v->b + (desde - v->na), n);
}

static inline uint8_t *bp_pred_fila(const bp_pred_vista *v, size_t i) {
    if (i == 0 && v->o) return v->trozo;
    const size_t off = i * v->paso - v->o;
    if (off >= v->na) return v->b + (off - v->na);
    return off + v->paso <= v->na ? v->a + off : v->lado;
}

static inline bool bp_pred_depende(const bp_pred *p, uint8_t filtro) { return p->png && filtro >= 2 && filtro <= 4; }

static void bp_pred_deshacer(const bp_pred *p, uint8_t *fila, const uint8_t *arriba, size_t c0, size_t c1) {
    uint8_t *x = fila + p->png;
    bp_png_tramo(p->png ? fila[0] : 1, x, arriba, x, c0, c1, p->bpp);
}

/* Suma la fila r de la imagen, ya deshecha, en sus filas de salida. */
static int bp_pred_sumar(bp_pred *p, int hilo, int64_t r, const uint8_t *x) {
    bp_par_render_ctx *c = p->ctx;
    if (!p->caja) {
        bp_par_process_row(c, r, x, &p->curso[hilo], c->thread_row_acc[hilo]);
        return 0;
    }
    if (!g60_caja_fila_util(p->caja, r)) return 0;
    if (p->a_rgb) {
        /* Lo mismo que suma bp_accum_span_rgb de cada píxel. */
        uint8_t *d = p->rgb[hilo];
        const size_t w = (size_t)c->info->img_w;
        if (c->info->cs_type == BP_CS_CMYK) {
            kripta_cmyk8 cmyk = {.perfil = c->info->cal.tintas};
            for (size_t i = 0; i < w; i++) {
                const uint32_t rgb = kripta_cmyk8_rgb(&cmyk, x + 4 * i);
                for (int k = 0; k < 3; k++) d[3 * i + k] = (uint8_t)(rgb >> 8 * k);
            }
        } else {
            for (size_t i = 0; i < w; i++) memcpy(d + 3 * i, c->info->palette + 3u * (size_t)x[i], 3);
        }
        x = d;
    }
    return g60_caja_mapa8(p->caja, hilo, (uint64_t)r * p->caja->row_bytes, x, p->caja->row_bytes);
}

/* La parte no acaba ninguna fila: lo suyo se añade al trozo, que pasa a la costura siguiente con la última fila. */
static int bp_pred_parte_corta(bp_pred *p, unsigned k, const bp_pred_vista *v) {
    bp_pred_costura *u = bp_pred_esperar(p, k, v->o > 0, 0);
    bp_pred_costura *s = u ? bp_pred_abrir(p, k + 1u, v->o == 0, false) : NULL;
    if (!s) return bp_pred_fallar(p);
    if (v->o) {
        s->trozo = u->trozo;
        u->trozo = NULL;
    }
    bp_pred_copiar(v, s->trozo + v->o, 0, v->na + v->nb);
    bp_pred_publicar(p, s, true, 0);
    if (p->png) {
        if (!bp_pred_esperar(p, k, false, p->fila)) return bp_pred_fallar(p);
        s->ultima = u->ultima;
        u->ultima = NULL;
        bp_pred_publicar(p, s, false, p->fila);
    }
    bp_pred_leida(p, u);
    return 0;
}

/* Sin caja: con el flujo acabado, entrega lo que ha quedado a medias. No antes: volcar una columna recorre toda la salida, y
 * de una imagen girada de millones de filas de tres píxeles caen miles en cada una. */
static void bp_pred_entregar(bp_pred *p, int hilos) {
    for (int t = 0; !p->caja && t < hilos; t++) bp_par_vaciar(p->ctx, &p->curso[t], p->ctx->thread_row_acc[t]);
}

/* Una parte del flujo (g60_cfg.parte). */
static int bp_pred_parte(void *vc, int hilo, unsigned k, uint64_t pos, uint8_t *a, size_t na, uint8_t *b, size_t nb) {
    bp_pred *p = (bp_pred *)vc;
    const size_t paso = p->paso, n = na + nb;
    const int64_t r0 = (int64_t)(pos / paso);
    if (r0 >= p->filas) return 0;
    bp_pred_vista v = {a, b, na, nb, (size_t)(pos % paso), paso, NULL, p->lado[hilo]};
    size_t m = (size_t)((pos + n) / paso - (uint64_t)r0);  /* filas que acaban en la parte */
    const size_t resto = (size_t)((pos + n) % paso);
    if (m == 0) return bp_pred_parte_corta(p, k, &v);
    const bool sigue = r0 + (int64_t)m < p->filas;         /* a la parte siguiente le toca algo */
    if (!sigue) m = (size_t)(p->filas - r0);

    bp_pred_costura *s = NULL;
    if (sigue) {
        s = bp_pred_abrir(p, k + 1u, resto > 0, p->png);
        if (!s) return bp_pred_fallar(p);
        if (resto) bp_pred_copiar(&v, s->trozo, n - resto, resto);
        bp_pred_publicar(p, s, true, 0);
    }
    /* La fila que empieza en un tramo y acaba en el otro, si la hay. */
    const size_t cruza = (na + v.o) / paso;
    if (cruza < m && (cruza || !v.o) && cruza * paso - v.o < na) bp_pred_copiar(&v, v.lado, cruza * paso - v.o, paso);

    size_t ini = v.o > 0; /* la primera fila que no depende de la parte de antes */
    while (ini < m && bp_pred_depende(p, *bp_pred_fila(&v, ini))) ini++;
    for (size_t i = ini; i < m; i++) {
        uint8_t *f = bp_pred_fila(&v, i);
        bp_pred_deshacer(p, f, i > ini ? bp_pred_fila(&v, i - 1) + p->png : NULL, 0, p->fila);
        if (bp_pred_sumar(p, hilo, r0 + (int64_t)i, f + p->png)) return bp_pred_fallar(p);
    }
    if (ini < m && s && p->png) {
        memcpy(s->ultima, bp_pred_fila(&v, m - 1) + 1, p->fila);
        bp_pred_publicar(p, s, false, p->fila);
    }

    bp_pred_costura *u = bp_pred_esperar(p, k, v.o > 0, 0);
    if (!u) return bp_pred_fallar(p);
    if (ini) {
        if (v.o) {
            v.trozo = u->trozo;
            bp_pred_copiar(&v, v.trozo + v.o, 0, paso - v.o);
        }
        const bool depende = bp_pred_depende(p, *bp_pred_fila(&v, 0));
        for (size_t c0 = 0, c1; c0 < p->fila; c0 = c1) {
            c1 = p->fila - c0 > p->tesela ? c0 + p->tesela : p->fila;
            if (depende && !bp_pred_esperar(p, k, false, c1)) return bp_pred_fallar(p);
            const uint8_t *arriba = depende ? u->ultima : NULL;
            for (size_t i = 0; i < ini; i++) {
                uint8_t *f = bp_pred_fila(&v, i);
                bp_pred_deshacer(p, f, arriba, c0, c1);
                arriba = f + p->png;
            }
            if (ini == m && s && p->png) {
                memcpy(s->ultima + c0, arriba + c0, c1 - c0);
                bp_pred_publicar(p, s, false, c1);
            }
        }
        for (size_t i = 0; i < ini; i++)
            if (bp_pred_sumar(p, hilo, r0 + (int64_t)i, bp_pred_fila(&v, i) + p->png)) return bp_pred_fallar(p);
    }
    bp_pred_leida(p, u);
    return 0;
}

static void bp_pred_fin_parte(void *vc, int hilo) {
    bp_pred *p = (bp_pred *)vc;
    if (p->caja) g60_caja_fin_parte(p->caja, hilo);
}

/* ---------------------------------------------------------------- superficie */

static uint8_t *bp_pred_salida(const bp_par_render_ctx *c, int dy, size_t *n) {
    const size_t i = (size_t)(c->dy0 + dy) * (size_t)c->surf->w + (size_t)c->dx0;
    const bool directa = c->surf->rgba8_direct && !c->surf->rgba; /* como bp_composite_accum_row */
    const size_t px = directa ? 4u : 4u * sizeof(float);
    *n = (size_t)c->dst_w * px;
    return (directa ? c->surf->rgba8_direct : (uint8_t *)c->surf->rgba) + i * px;
}

/* La caja compone cada fila de salida una vez, y una a una; antes se guarda lo que había. */
static void bp_pred_componer(void *user, int dy, const uint64_t *celdas) {
    bp_pred *p = (bp_pred *)user;
    size_t n;
    const uint8_t *x = bp_pred_salida(p->ctx, dy, &n);
    memcpy(p->copia + (size_t)dy * n, x, n);
    p->copiada[dy] = 1;
    bp_g60_componer(p->ctx, dy, celdas);
}

static void bp_pred_restaurar(bp_pred *p) {
    for (int dy = 0; p->copiada && dy < p->ctx->dst_h; dy++) {
        size_t n;
        uint8_t *x = bp_pred_salida(p->ctx, dy, &n);
        if (p->copiada[dy]) memcpy(x, p->copia + (size_t)dy * n, n);
    }
}

/* ---------------------------------------------------------------- entrada */

/* La tubería solo sabe empezar por el medio en bloques dinámicos. Un flujo que no abre con uno suele ser todo de bloques
 * sin comprimir o de códigos fijos: en serie cuesta menos. */
static bool bp_pred_dinamico(const bp_doc *doc, size_t off, size_t len, bool use_pread) {
    uint8_t cab[3];
    if (len < sizeof(cab)) return false;
    if (!use_pread) memcpy(cab, doc->data + off, sizeof(cab));
    else if (bp_pread_fd(doc->fd, cab, sizeof(cab), off) != (int64_t)sizeof(cab)) return false;
    return ((cab[2] >> 1) & 3u) == 2u;
}

/* Zona de entrada de la tubería: la suya, o más corta si no daría para cuatro por hilo. */
static size_t bp_pred_zona(size_t len, int hilos) {
    const size_t z = len / (4u * (size_t)hilos), max = (size_t)KRIPTA_G60_ZONA_KIB * 1024u;
    return z > max ? max : z < 65536u ? 65536u : z;
}

/* Los hilos con los que las filas sueltas caben en BP_PRED_MEM_MAX, que no depende del tamaño de la imagen. Vivas a la vez
 * hay a lo sumo dos costuras por hilo y una más, con dos filas cada una; y por hilo, su fila partida y la que pasa a RGB. */
static int bp_pred_hilos(const bp_image_info *info, size_t fila, int hilos) {
    const size_t paso = fila + 1u, por_hilo = 5u * paso + 3u * (size_t)info->img_w;
    if (paso > BP_PRED_MEM_MAX / 4u) return 1;
    const size_t caben = (BP_PRED_MEM_MAX - 2u * paso) / por_hilo;
    return caben < (size_t)hilos ? (int)caben : hilos;
}

/* Prepara el paso de las filas a la caja (o a bp_par_process_row si es NULL). false: no aplica o no hay memoria. */
static bool bp_pred_iniciar(bp_pred *p, bp_par_render_ctx *ctx, g60_caja *caja, int hilos, int64_t filas,
                            size_t presupuesto) {
    const bp_image_info *info = ctx->info;
    memset(p, 0, sizeof(*p));
    p->ctx = ctx;
    p->caja = caja;
    p->png = info->predictor >= 10;
    p->a_rgb = caja && (info->cs_type == BP_CS_CMYK || info->cs_type == BP_CS_INDEXED);
    p->fila = ctx->row_bytes;
    p->paso = p->fila + p->png;
    p->bpp = (size_t)info->comps;
    p->filas = filas;
    for (int t = 0; t < hilos; t++) p->curso[t] = (bp_par_curso)BP_PAR_CURSO;
    p->tesela = p->fila / BP_PRED_TESELAS + 1u;
    if (p->tesela < BP_PRED_TESELA_MIN) p->tesela = BP_PRED_TESELA_MIN;
    p->tesela += p->bpp - 1u - (p->tesela - 1u) % p->bpp;

    if (pthread_mutex_init(&p->m, NULL) != 0) return false;
    p->hay_m = true;
    for (; p->ncond < BP_PRED_COSTURAS; p->ncond++)
        if (pthread_cond_init(&p->cos[p->ncond].c, NULL) != 0) return false;
    for (int t = 0; t < hilos; t++) {
        if (!(p->lado[t] = (uint8_t *)malloc(p->paso))) return false;
        if (p->a_rgb && !(p->rgb[t] = (uint8_t *)malloc((size_t)info->img_w * 3u))) return false;
    }
    if (caja) {
        size_t n;
        (void)bp_pred_salida(ctx, 0, &n);
        const size_t tope = presupuesto && presupuesto / 4u < BP_PRED_COPIA_MAX ? presupuesto / 4u : BP_PRED_COPIA_MAX;
        if (n > tope / (size_t)ctx->dst_h) return false;
        p->copia = (uint8_t *)malloc(n * (size_t)ctx->dst_h);
        p->copiada = (uint8_t *)calloc((size_t)ctx->dst_h, 1);
        if (!p->copia || !p->copiada) return false;
    }
    /* La costura de la parte 0: encima de la imagen, ceros. */
    bp_pred_costura *c = bp_pred_abrir(p, 0, false, false);
    if (!c || !(c->ultima = (uint8_t *)calloc(p->paso, 1))) return false;
    bp_pred_publicar(p, c, true, p->fila);
    return true;
}

static void bp_pred_liberar(bp_pred *p) {
    for (int t = 0; t < G60_MAX_HILOS; t++) {
        free(p->lado[t]);
        free(p->rgb[t]);
    }
    for (int i = 0; i < BP_PRED_COSTURAS; i++) {
        free(p->cos[i].trozo);
        free(p->cos[i].ultima);
    }
    for (int i = 0; i < p->nlibres; i++) free(p->libres[i]);
    for (int i = 0; i < p->ncond; i++) pthread_cond_destroy(&p->cos[i].c);
    if (p->hay_m) pthread_mutex_destroy(&p->m);
    free(p->copia);
    free(p->copiada);
}
