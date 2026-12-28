/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las muestras de una imagen, y las de las que salen varias veces, guardadas (Kripta Studios, 2026-12-26). Incluido por bp_stream.c.
 *
 * El logotipo de cada página, el fondo de unas diapositivas, la viñeta repetida o la imagen de una página que se dibuja por ventanas
 * se descodificaban cada vez. Ahora se guardan por documento, pero solo si se sabe que se repiten: porque ya se pintaron antes, o
 * porque el contenido que se va a ejecutar las nombra dos veces (bp_img_mirar). Un libro escaneado no guarda ninguna.
 *
 * Guardada o no, sale lo mismo: son las muestras del flujo, antes de convertir el color, y a la cuenta de la página se le apunta lo
 * que costaría descodificarlas (BP_DEC_POR_BYTE). Con la cuenta a medio gastar no se guarda nada, y se lee como siempre. */

#define BP_IMG_GUARDADAS ((size_t)48 << 20) /* bytes por documento, y no más de 1/64 de la memoria */

typedef struct bp_img_guardada {
    int usan;             /* la lista y cada quien la está pintando; con __atomic */
    int num;              /* el objeto, y dónde está su flujo */
    size_t off, len;
    bool mascara, clave;  /* para qué se leyó: de un JPEG no sale lo mismo */
    int comps;
    bp_cs_type cs;
    bool tinta;
    uint8_t *px;
    size_t n;
    int w, h, ch;
    bool propias;
    int64_t de_pagina, de_imagenes; /* lo que cuesta en cada cuenta */
    uint64_t usada;
} bp_img_guardada;

/* Las muestras de una imagen: de quien las pide o de una guardada, y entonces no se tocan (bp_muestras_propias). */
typedef struct bp_muestras {
    uint8_t *px;
    size_t n;
    int w, h, ch;  /* si es JPEG: sus medidas y las componentes que trae */
    bool propias;  /* las muestras del JPEG van como vienen, y no en RGB */
    bp_img_guardada *de;
    bool no_cabe;  /* los planos medirían más de lo pedido: no se ha descodificado */
    void *jpeg;    /* los planos de un JPEG que se lee por filas (stbi_kripta_planos): entonces no hay px, y n es lo que mediría */
} bp_muestras;

static void bp_img_dejar(bp_img_guardada *g) {
    if (!g || __atomic_sub_fetch(&g->usan, 1, __ATOMIC_ACQ_REL) > 0) return;
    free(g->px);
    free(g);
}

static void bp_muestras_soltar(bp_muestras *m) {
    stbi_kripta_cerrar((stbi_kripta_planos *)m->jpeg);
    m->jpeg = NULL;
    if (m->de) bp_img_dejar(m->de);
    else free(m->px);
    m->px = NULL;
    m->de = NULL;
}

/* Deja en m unas muestras que se puedan cambiar. */
static bool bp_muestras_propias(bp_muestras *m) {
    if (!m->de) return true;
    uint8_t *px = (uint8_t *)malloc(m->n ? m->n : 1);
    if (!px) return false;
    memcpy(px, m->px, m->n);
    bp_img_dejar(m->de);
    m->px = px;
    m->de = NULL;
    return true;
}

static int bp_color_transform(bp_doc *doc, bp_arena *arena, const bp_val *dict);

/* Cambia el JPEG que hay en m, de la imagen stm, por sus muestras. Las de una máscara, en gris. Con filas, de uno que saldría en RGB
 * se dan sus planos (m->jpeg), y quien lo pinta pide las filas con stbi_kripta_filas: son las mismas muestras, sin que lleguen a estar
 * todas a la vez. filas son los bytes que pueden medir; con más, m->no_cabe. */
static bool bp_muestras_jpeg(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_image_info *info, bool mascara, bool clave,
                             int hilos, size_t filas, bp_muestras *m) {
    uint8_t *const d = m->px;
    const int n = (int)m->n, comps = info->comps; /* los del /ColorSpace del diccionario */
    int pide = 1;
    if (!mascara) {
        /* Un JPEG de cuatro componentes da sus valores tal cual (YCCK pasado a CMYK según el APP14 de Adobe) y se
         * pinta como cualquier imagen CMYK, con su /Decode: en PDF el decodificador no invierte por su cuenta el
         * CMYK de Adobe; si hay que invertir, lo dice el /Decode (8.9.5.2). */
        /* En Indexed, Lab, Separation o DeviceN las muestras del JPEG son las de su espacio, y no gris o RGB; y la clave
         * de color de una imagen gris es de una componente. */
        if (info->cs_type == BP_CS_INDEXED || info->cs_type == BP_CS_LAB || info->transformacion || (clave && comps == 1)) {
            if (!stbi_info_from_memory(d, n, &m->w, &m->h, &m->ch)) { /* rota, o sin memoria: no se toma por RGB ni se guarda así */
                free(d);
                m->px = NULL;
                m->n = 0;
                return false;
            }
            m->propias = m->ch == comps;
        }
        pide = comps == 4 ? 4 : m->propias ? comps : 3;
        stbi__color_transform_pdf = bp_color_transform(doc, arena, stm->u.stream.dict);
    }
    stbi__hilos = hilos;
    if (filas && !mascara && !m->propias && pide == 3 && stbi_kripta_es_jpeg(d, n)) {
        m->no_cabe = stbi_kripta_miden(d, n) > filas;
        stbi_kripta_planos *jp = m->no_cabe ? NULL : stbi_kripta_abrir(d, n, pide, hilos);
        stbi__color_transform_pdf = -1;
        stbi__hilos = 1;
        free(d);
        m->px = NULL;
        if (jp && (jp->w <= 0 || jp->h <= 0)) {
            stbi_kripta_cerrar(jp);
            jp = NULL;
        }
        if (!jp) {
            m->n = 0;
            return false;
        }
        m->jpeg = jp;
        m->w = jp->w;
        m->h = jp->h;
        m->ch = jp->ch;
        m->n = (size_t)m->w * (size_t)m->h * (size_t)pide;
        return true;
    }
    m->px = stbi_load_from_memory(d, n, &m->w, &m->h, &m->ch, pide);
    stbi__color_transform_pdf = -1;
    stbi__hilos = 1;
    free(d);
    if (m->px && (m->w <= 0 || m->h <= 0)) {
        free(m->px);
        m->px = NULL;
    }
    m->n = m->px ? (size_t)m->w * (size_t)m->h * (size_t)pide : 0;
    return m->px != NULL;
}

/* Descodifica el flujo stm, de info: las muestras o, si es JPEG 2000, su flujo. */
static bool bp_muestras_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_image_info *info, bool mascara, bool clave,
                             int hilos, size_t filas, bp_muestras *m) {
    *m = (bp_muestras){0};
    m->px = bp_decode_stream(doc, arena, stm, &m->n);
    if (!m->px || !info->is_dct) return m->px != NULL;
    return bp_muestras_jpeg(doc, arena, stm, info, mascara, clave, hilos, filas, m);
}

static size_t bp_img_tope(const bp_doc *doc) {
    const size_t parte = doc->mem_budget_bytes / 64u;
    return doc->mem_budget_bytes == 0 || parte > BP_IMG_GUARDADAS ? BP_IMG_GUARDADAS : parte;
}

/* Qué se lee, y cómo, en k. */
static void bp_img_clave(bp_img_guardada *k, const bp_val *stm, const bp_image_info *info, bool mascara, bool clave) {
    *k = (bp_img_guardada){.num = stm->u.stream.obj_num, .off = stm->u.stream.data_off, .len = stm->u.stream.data_len};
    if (!info->is_dct) return;
    k->mascara = mascara;
    k->clave = clave;
    k->comps = info->comps;
    k->cs = info->cs_type;
    k->tinta = info->transformacion != NULL;
}

static bool bp_img_misma(const bp_img_guardada *a, const bp_img_guardada *b) {
    return a->num == b->num && a->off == b->off && a->len == b->len && a->mascara == b->mascara && a->clave == b->clave &&
           a->comps == b->comps && a->cs == b->cs && a->tinta == b->tinta;
}

/* La guardada que se leyó como k, o NULL. Con ig_mu. */
static bp_img_guardada *bp_img_buscar(bp_doc *doc, const bp_img_guardada *k) {
    for (int i = 0; i < BP_IMG_SITIOS; i++) if (doc->ig[i] && bp_img_misma(doc->ig[i], k)) return doc->ig[i];
    return NULL;
}

/* ¿Está guardada la del objeto num, leída de alguna forma? */
static bool bp_img_hay(bp_doc *doc, int num) {
    bool hay = false;
    pthread_mutex_lock(&doc->ig_mu);
    for (int i = 0; i < BP_IMG_SITIOS && !hay; i++) hay = doc->ig[i] && doc->ig[i]->num == num;
    pthread_mutex_unlock(&doc->ig_mu);
    return hay;
}

/* Una imagen que nombra un contenido: su referencia, y dónde está el Do. */
typedef struct bp_img_do {
    bp_val *ref;
    size_t lejos;
    bool hondo; /* de dentro de algo que nombra la página */
} bp_img_do;

#include "kripta_imagen_adelantada.inc"

/* Guarda las muestras de m, leídas como k, quitando las que hace más que no se usan. */
static void bp_img_guardar(bp_doc *doc, const bp_img_guardada *k, bp_muestras *m) {
    const size_t tope = bp_img_tope(doc);
    if (m->n == 0 || m->n > tope) return;
    bp_img_guardada *g = (bp_img_guardada *)malloc(sizeof(*g));
    if (!g) return;
    uint8_t *justo = (uint8_t *)realloc(m->px, m->n); /* sin lo que sobra, que es lo que se cuenta */
    if (!justo) {
        free(g);
        return;
    }
    m->px = justo;
    *g = *k;
    g->px = m->px;
    g->n = m->n;
    g->w = m->w;
    g->h = m->h;
    g->ch = m->ch;
    g->propias = m->propias;
    g->usan = 2;
    pthread_mutex_lock(&doc->ig_mu);
    int sitio = bp_img_buscar(doc, k) ? -1 : 0; /* otro hilo ha llegado antes */
    while (sitio >= 0) {
        int vieja = -1;
        sitio = -1;
        for (int i = 0; i < BP_IMG_SITIOS; i++) {
            if (!doc->ig[i]) sitio = i;
            else if (vieja < 0 || doc->ig[i]->usada < doc->ig[vieja]->usada) vieja = i;
        }
        if (sitio >= 0 && doc->ig_bytes + m->n <= tope) break;
        doc->ig_bytes -= doc->ig[vieja]->n; /* n cabe en tope: si no hay sitio, hay alguna */
        bp_img_dejar(doc->ig[vieja]);
        doc->ig[vieja] = NULL;
        sitio = vieja;
    }
    if (sitio >= 0) {
        g->usada = ++doc->ig_veces;
        doc->ig_bytes += m->n;
        doc->ig[sitio] = g;
        m->de = g;
    }
    pthread_mutex_unlock(&doc->ig_mu);
    if (sitio < 0) free(g);
}

/* Las muestras de la imagen stm, de info; clave: con clave de color; mascara: es la de otra; filas: de un JPEG valen sus planos
 * (bp_muestras_leer), si no está guardada ni se va a guardar. false si no valen. */
static bool bp_muestras_de(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_image_info *info, bool mascara, bool clave,
                           int hilos, size_t filas, bp_muestras *m) {
    const int num = stm->u.stream.obj_num;
    if (num <= 0 || stm->u.stream.en_memoria || info->is_raw || info->is_jpx)
        return bp_muestras_leer(doc, arena, stm, info, mascara, clave, hilos, filas, m);
    bp_img_guardada k;
    bp_img_clave(&k, stm, info, mascara, clave);
    pthread_mutex_lock(&doc->ig_mu);
    bp_img_guardada *g = bp_img_buscar(doc, &k);
    int *visto = &doc->ig_vistas[(unsigned)num % BP_IMG_VISTAS];
    bool repetida = *visto == num;
    *visto = num;
    if (g) {
        __atomic_add_fetch(&g->usan, 1, __ATOMIC_RELAXED);
        g->usada = ++doc->ig_veces;
        doc->ig_aciertos++;
    }
    pthread_mutex_unlock(&doc->ig_mu);
    const bp_cuenta *c = bp_cuenta_de(doc);
    const int64_t pagina = __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED), imagenes = __atomic_load_n(&c->dec_imagenes, __ATOMIC_RELAXED);
    /* A media cuenta queda 1 GiB como poco: lo que gasta menos sale entero, y lo mismo que con la cuenta a cero. */
    const bool holgada = pagina >= 0 && pagina < (int64_t)(bp_dec_tope(doc) / 2u) && imagenes < (int64_t)(BP_DEC_MAX / 2u);
    bp_cuenta aparte = {0};
    if (g && holgada) {
        aparte.dec_pagina = g->de_pagina;
        aparte.dec_imagenes = g->de_imagenes;
        bp_dec_cobrar(doc, &aparte);
        *m = (bp_muestras){g->px, g->n, g->w, g->h, g->ch, g->propias, g, false, NULL};
        return true;
    }
    bp_img_dejar(g);
    /* la que no va a caber guardada se lee sin más: si gasta mucho, abajo habría que leerla otra vez */
    if (repetida && holgada && !info->is_dct && bp_dec_medida(doc, arena, stm->u.stream.dict) > bp_img_tope(doc)) repetida = false;
    if (repetida && filas && (uint64_t)info->img_w * (uint64_t)info->img_h * 3u > bp_img_tope(doc)) repetida = false; /* ni el JPEG */
    const bool cogida = holgada && bp_adl_coger(doc, &k, info->is_dct, m, &aparte);
    if (!cogida && (!repetida || !holgada)) return bp_muestras_leer(doc, arena, stm, info, mascara, clave, hilos, filas, m);
    bool vale = cogida;
    const unsigned reservas = bp_reserva_faltas();
    if (!cogida) {
        bp_cuenta *const antes = bp_cuenta_hilo;
        bp_cuenta_hilo = &aparte;
        vale = bp_muestras_leer(doc, arena, stm, info, mascara, clave, hilos, 0, m); /* para guardarla, entera */
        bp_cuenta_hilo = antes;
    }
    if (aparte.dec_pagina + aparte.dec_imagenes >= (int64_t)(BP_DEC_MIN / 2u)) {
        free(m->px);
        return bp_muestras_leer(doc, arena, stm, info, mascara, clave, hilos, 0, m);
    }
    bp_dec_cobrar(doc, &aparte);
    k.de_pagina = aparte.dec_pagina;
    k.de_imagenes = aparte.dec_imagenes;
    if (vale && repetida && !bp_cuenta_perdida(doc) && (cogida ? !bp_reserva_a_medias() : bp_reserva_faltas() == reservas)) bp_img_guardar(doc, &k, m);
    return vale;
}

static inline bool bp_img_blanco(uint8_t c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }

enum { BP_ADL_NIVELES = 4, BP_ADL_MIRADOS = 96, BP_ADL_NOMBRES = 8, BP_ADL_GS_BYTES = 1 << 20, BP_ADL_LEIDOS = 2 << 20 };

/* Lo que se va encontrando al mirar dentro. Se lee en mira, que se suelta después: de haber mirado no le queda nada a la página. */
typedef struct bp_adl_busca {
    bp_arena *mira;
    bp_img_do *v;
    int n, quedan; /* imágenes, y objetos por mirar */
} bp_adl_busca;

/* El siguiente operador op, de dos letras y con un nombre delante, de [p, fin), en el contenido que empieza en s; o NULL. */
static const uint8_t *bp_adl_operador(const uint8_t *s, const uint8_t *p, const uint8_t *fin, const char *op, char nombre[64]) {
    for (; fin - p > 1 && (p = (const uint8_t *)memchr(p, op[0], (size_t)(fin - p - 1))) != NULL; p++) {
        if (p[1] != (uint8_t)op[1] || p == s || !bp_img_blanco(p[-1]) || (fin - p > 2 && !bp_img_blanco(p[2]))) continue;
        const uint8_t *e = p;
        while (e > s && bp_img_blanco(e[-1])) e--;
        const uint8_t *b = e;
        while (b > s && e - b < 64 && !bp_img_blanco(b[-1]) && b[-1] != '/') b--;
        if (b > s && b[-1] == '/' && bp_nombre_pdf(b, (size_t)(e - b), nombre, 64) > 0) return p;
    }
    return NULL;
}

/* La entrada k de los recursos res si es un diccionario; con pocos, solo si tiene pocos nombres: los que son de todo el documento no
 * dicen qué usa cada uno. */
static const bp_val *bp_adl_recursos(bp_doc *doc, bp_arena *arena, const bp_val *res, const char *k, bool pocos) {
    const bp_val *d = res && res->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, res, k) : NULL;
    return d && d->type == BP_VAL_DICT && (!pocos || d->u.dict.len <= BP_ADL_NOMBRES) ? d : NULL;
}

/* El grupo de la máscara suave del estado gráfico e, si la lleva. */
static bp_val *bp_adl_mascara(bp_doc *doc, bp_adl_busca *b, bp_val *e) {
    if (b->mira->total > BP_ADL_LEIDOS) return NULL;
    bp_leer_leido();
    const bp_val *g = bp_resolve(doc, b->mira, e);
    const bp_val *m = g && g->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, b->mira, g, "SMask") : NULL;
    bp_val *const de = m && m->type == BP_VAL_DICT ? bp_dict_get(m, "G") : NULL;
    return bp_leer_todo() ? de : NULL;
}

/* Añade a b las imágenes de los recursos del formulario ref, de los que nombran y de sus máscaras suaves: salen donde él, en lejos. */
static void bp_adl_dentro(bp_doc *doc, bp_adl_busca *b, bp_val *ref, size_t lejos, int nivel) {
    if (!ref || ref->type != BP_VAL_REF || nivel > BP_ADL_NIVELES || b->n == BP_ADL_MAX || b->quedan <= 0) return;
    bp_arena *const mira = b->mira;
    if (mira->total > BP_ADL_LEIDOS) return;
    bp_leer_leido();
    const bp_val *x = bp_resolve(doc, mira, ref);
    const bp_val *d = x && x->type == BP_VAL_STREAM && x->u.stream.dict && !bp_dict_get(x->u.stream.dict, "OC") ? x->u.stream.dict : NULL;
    const bp_val *tipo = d ? bp_dict_get_resolved(doc, mira, d, "Subtype") : NULL;
    const bool imagen = tipo && bp_val_is_name(tipo, "Image");
    const bp_val *res = tipo && bp_val_is_name(tipo, "Form") ? bp_dict_get_resolved(doc, mira, d, "Resources") : NULL;
    const bp_val *xo = bp_adl_recursos(doc, mira, res, "XObject", true), *gs = bp_adl_recursos(doc, mira, res, "ExtGState", true);
    if (!bp_leer_todo() || (imagen && nivel == 0)) return; /* las que nombra la página ya están */
    b->quedan--;
    if (imagen) b->v[b->n++] = (bp_img_do){.ref = ref, .lejos = lejos, .hondo = true};
    for (int i = 0; xo && i < xo->u.dict.len; i++) bp_adl_dentro(doc, b, xo->u.dict.kvs[i].val, lejos, nivel + 1);
    for (int i = 0; gs && i < gs->u.dict.len; i++) bp_adl_dentro(doc, b, bp_adl_mascara(doc, b, gs->u.dict.kvs[i].val), lejos, nivel + 1);
}

/* Añade a v, que trae nv de una página, las de dentro de lo que nombra, y lo deja en el orden en que sale. Si falta memoria al mirar, es
 * como si no se hubiera mirado. */
static int bp_adl_buscar(bp_doc *doc, bp_arena *mira, const uint8_t *s, size_t n, const bp_val *res, bp_img_do *v, int nv) {
    const unsigned faltas = bp_faltas;
    bp_adl_busca b = {.mira = mira, .v = v, .n = nv, .quedan = BP_ADL_MIRADOS};
    for (int i = 0; i < nv; i++) bp_adl_dentro(doc, &b, v[i].ref, v[i].lejos, 0);
    bp_leer_leido();
    const bp_val *gs = bp_adl_recursos(doc, mira, res, "ExtGState", false);
    if (!bp_leer_todo()) gs = NULL;
    bp_val *grupo[BP_ADL_MIRADOS];
    int hay = 0;
    const int estados = !gs ? 0 : gs->u.dict.len < BP_ADL_MIRADOS ? gs->u.dict.len : BP_ADL_MIRADOS;
    for (int i = 0; i < estados; i++) hay += (grupo[i] = bp_adl_mascara(doc, &b, gs->u.dict.kvs[i].val)) != NULL;
    char nombre[64];
    const uint8_t *p = s, *const fin = s + (n < BP_ADL_GS_BYTES ? n : BP_ADL_GS_BYTES);
    for (; hay > 0 && b.quedan > 0 && (p = bp_adl_operador(s, p, fin, "gs", nombre)) != NULL; p++) {
        for (int i = 0; i < estados; i++) {
            if (!grupo[i] || strcmp(gs->u.dict.kvs[i].key, nombre) != 0) continue;
            bp_adl_dentro(doc, &b, grupo[i], (size_t)(p - s), 1);
            grupo[i] = NULL;
            hay--;
        }
    }
    if (bp_faltas != faltas) {
        bp_faltas = faltas;
        return nv;
    }
    for (int i = nv; i < b.n; i++) { /* cada una tras las que salen antes o donde ella */
        const bp_img_do x = v[i];
        int j = i;
        for (; j > 0 && v[j - 1].lejos > x.lejos; j--) v[j] = v[j - 1];
        v[j] = x;
    }
    return b.n;
}

/* Antes de ejecutar el contenido s, de recursos res, con hilos hilos: apunta como vistas las imágenes que nombra más de una vez, que
 * así ya se guarda la primera, y empieza a descodificar por adelantado; si es el de una página, también lo de dentro de lo que nombra.
 * Al acabar, bp_adelanto_acabar con lo que da y *antes. */
struct bp_adelanto *bp_adelanto_empezar(bp_doc *doc, bp_arena *arena, const uint8_t *s, size_t n, const bp_val *res, int hilos,
                                        bool pagina, struct bp_adelanto **antes) {
    *antes = bp_adl_tls;
    if (!s || !res || res->type != BP_VAL_DICT) return NULL;
    const bp_val *xo = bp_dict_get_resolved(doc, arena, res, "XObject");
    bp_img_do v[BP_ADL_MAX];
    int hay[64] = {0}, nv = 0;
    const uint8_t *p = s, *const fin = s + n;
    char nombre[64];
    const bool nombra = xo && xo->type == BP_VAL_DICT && xo->u.dict.len > 0;
    for (int vistos = 0; nombra && vistos < 256 && (p = bp_adl_operador(s, p, fin, "Do", nombre)) != NULL; p++, vistos++) {
        bp_val *ref = bp_dict_get(xo, nombre);
        if (!ref || ref->type != BP_VAL_REF || ref->u.ref.num <= 0) continue;
        const int num = ref->u.ref.num;
        int *h = &hay[(unsigned)num % 64u];
        if (*h == num) {
            pthread_mutex_lock(&doc->ig_mu);
            doc->ig_vistas[(unsigned)num % BP_IMG_VISTAS] = num;
            pthread_mutex_unlock(&doc->ig_mu);
        } else if (nv < BP_ADL_MAX) {
            v[nv++] = (bp_img_do){.ref = ref, .lejos = (size_t)(p - s)};
        }
        *h = num;
    }
    if (!p && !pagina && nv < BP_ADL_MAX && xo->u.dict.len <= BP_ADL_NOMBRES) bp_adl_sobran(xo, v, nv); /* se ha visto entero */
    bp_arena mira;
    bp_arena_init(&mira, 16 * 1024);
    if (pagina && bp_adl_puede(doc, hilos) && bp_adl_acierta(doc, true)) nv = bp_adl_buscar(doc, &mira, s, n, res, v, nv);
    struct bp_adelanto *const a = bp_adl_lanzar(doc, arena, &mira, v, nv, hilos);
    bp_arena_free(&mira);
    if (a) bp_adl_tls = a;
    return a;
}

/* Suelta las guardadas; las que alguien está pintando, cuando acabe. */
void bp_img_vaciar(bp_doc *doc) {
    pthread_mutex_lock(&doc->ig_mu);
    for (int i = 0; i < BP_IMG_SITIOS; i++) {
        bp_img_dejar(doc->ig[i]);
        doc->ig[i] = NULL;
    }
    doc->ig_bytes = 0;
    pthread_mutex_unlock(&doc->ig_mu);
}
