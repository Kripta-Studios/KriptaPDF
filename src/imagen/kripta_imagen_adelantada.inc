/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las imágenes de un contenido, por adelantado (Kripta Studios, 2026-12-26). Incluido por kripta_imagen_guardada.inc.
 *
 * Antes de ejecutar un contenido que ya está entero en memoria, unos hilos descodifican las imágenes Flate y JPEG que nombra, también el
 * JPEG que va dentro de Flate, y sus máscaras, en el orden en que salen, mientras el que dibuja hace lo demás. Al llegar a una, si está,
 * la coge; si está a medias, la espera; y si nadie ha empezado con ella, la descodifica él como siempre. Solo cambia quién descodifica
 * y cuándo.
 *
 * Un contenido puede nombrar imágenes que luego no se ven, y un flujo dar mucho más de lo que dice su diccionario. Por eso aquí solo se
 * mira lo que ya está leído (bp_leer_leido); lo que da cada flujo se apunta en la cuenta de la página al cogerlo, y no si no se usa; el
 * que da más de lo que se apartó para él se deja, y lo lee quien dibuja; y lo apartado y los hilos se cuentan por documento. Si se tiran
 * más de unas pocas, como al ver una página de fotos por ventanas, el documento deja de adelantar. Al acabar no se espera a quien siga
 * descodificando: lo hace bp_close.
 *
 * Una página adelanta también las de dentro de los formularios y de las máscaras suaves que nombra, sin leer sus contenidos: las que
 * hay en sus recursos, con topes, si son pocas, y no lo que va en una capa. Al dibujar un formulario, lo que ya hacen los hilos de
 * fuera no se repite; lo que se han saltado se le deja, y lo que nombra y no pinta, si nadie ha empezado con ello, se quita.
 *
 * Y también se inflan los formularios grandes que nombra un contenido (bp_adl_flujo los da a quien los lee). Llevan su cuenta de tirados:
 * uno que ya se guardó pintado, o que se lee a trozos, no se pide. */

#define BP_ADL_MAX 128                             /* flujos de un contenido */
#define BP_ADL_HILOS 3                             /* y uno más si las hay de dentro */
#define BP_ADL_HILOS_DOC 8
#define BP_ADL_UNO ((uint64_t)12u * 1024u * 1024u) /* lo que da como mucho uno; y lo que hay a la vez sin coger, por documento */
#define BP_ADL_TODOS ((uint64_t)24u * 1024u * 1024u)
#define BP_ADL_MEMORIA ((size_t)1 << 30)           /* con menos en la máquina, no */
#define BP_ADL_TIRADAS 3u                          /* y una más por cada ocho que se usan */
#define BP_ADL_DE_MAS 65536                        /* un flujo puede traer alguna fila más */
#define BP_ADL_JPEG_FLATE 4u                       /* veces lo que ocupa: lo que se aparta para un JPEG que va dentro de Flate */
#define BP_ADL_FORMA ((size_t)48 * 1024)           /* bytes comprimidos de un formulario; con menos, se infla enseguida */
#define BP_ADL_FORMA_DA 8u                         /* veces lo que ocupa: lo que se aparta para lo que da */
#define BP_ADL_LEJOS 600u                          /* bytes de contenido; antes, quien dibuja llega enseguida */
#define BP_ADL_BARATA 0.04                         /* ms: con menos, cuesta más pasarla de un hilo a otro */
#define BP_ADL_MENUDA 0.15                         /* ms: con menos, para decidir si se arrancan hilos cuenta la mitad */

typedef struct bp_adl_uno {
    bp_img_guardada k; /* qué es, cómo se ha leído y lo que ha costado */
    bool jpeg;
    bool forma;        /* un formulario: en m, su contenido */
    bool grupo;        /* y de grupo: antes de leerlo, quien dibuja prepara su superficie */
    bool va;           /* lo hacen los hilos; si uno se la salta, ya no. Con mu desde que arrancan */
    bool hondo;        /* no la nombra la página, sino algo que nombra ella */
    int de;            /* la imagen: ella, o la que la lleva de máscara */
    bool reparte;      /* quien dibuja lo descodificaría entre todos sus hilos */
    enum { BP_ADL_ESPERA, BP_ADL_EN_ELLO, BP_ADL_HECHO, BP_ADL_FUERA } estado;
    uint64_t mide;     /* lo que dará como mucho */
    uint64_t dentro;   /* si es un JPEG dentro de Flate, lo que ocupará como mucho sin él; si no, 0 */
    uint64_t ocupa;    /* con lo que hay que leer; está en doc->adl_vivos de EN_ELLO a HECHO */
    double ms;         /* más o menos */
    size_t lejos;      /* dónde está su primer Do */
    bp_muestras m;
} bp_adl_uno;

struct bp_adelanto {
    struct bp_adelanto *padre; /* el del contenido de fuera, que acaba después */
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bp_doc *doc;
    int quedan; /* los que lo usan: quien dibuja y los hilos */
    bool acabar;
    int n;
    bp_adl_uno u[BP_ADL_MAX];
};

static _Thread_local struct bp_adelanto *bp_adl_tls;

static void bp_adl_devolver(bp_doc *doc, uint64_t n) { __atomic_sub_fetch(&doc->adl_vivos, n, __ATOMIC_RELAXED); }

static bool bp_adl_apartar(bp_doc *doc, uint64_t n) {
    if (__atomic_add_fetch(&doc->adl_vivos, n, __ATOMIC_RELAXED) <= BP_ADL_TODOS) return true;
    bp_adl_devolver(doc, n);
    return false;
}

static int bp_adl_clase(const bp_adl_uno *u) { return u->forma ? 2 : u->hondo; }

static void bp_adl_tirar(bp_doc *doc, const bp_adl_uno *u) {
    bp_adl_devolver(doc, u->ocupa);
    __atomic_add_fetch(&doc->adl_tiradas[bp_adl_clase(u)], 1, __ATOMIC_RELAXED);
}

/* Las de dentro llevan su cuenta: no se sabe tan bien si se usarán, y no han de quitar las otras. Los formularios, la suya. */
static bool bp_adl_acierta(const bp_doc *doc, int clase) {
    return __atomic_load_n(&doc->adl_tiradas[clase], __ATOMIC_RELAXED) <=
           BP_ADL_TIRADAS + __atomic_load_n(&doc->adl_cogidas[clase], __ATOMIC_RELAXED) / 8u;
}

/* ¿Se adelanta algo, con hilos hilos? */
static bool bp_adl_puede(const bp_doc *doc, int hilos) {
    return hilos > 1 && bp_adl_acierta(doc, false) && (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= BP_ADL_MEMORIA);
}

static void bp_adl_soltar(struct bp_adelanto *a) { /* con mu */
    const bool ultimo = --a->quedan == 0;
    pthread_mutex_unlock(&a->mu);
    if (!ultimo) return;
    for (int i = 0; i < a->n; i++) {
        if (a->u[i].estado != BP_ADL_HECHO) continue;
        free(a->u[i].m.px);
        bp_adl_tirar(a->doc, &a->u[i]);
    }
    pthread_cond_destroy(&a->cv);
    pthread_mutex_destroy(&a->mu);
    free(a);
}

/* La marca SOF de un JPEG; 0xDA si no la hay antes de los datos, y 0 si no se encuentra. */
static int bp_adl_sof(const uint8_t *d, size_t n) {
    size_t p = 2;
    for (int i = 0; i < 64 && p + 4 <= n && d[p] == 0xFF; i++) {
        const int m = d[p + 1];
        if (m == 0xDA) return m;
        if (m >= 0xC0 && m < 0xD0 && m != 0xC4 && m != 0xC8 && m != 0xCC) return m;
        p += m == 0xFF ? 1u : 2u + ((size_t)d[p + 2] << 8 | d[p + 3]);
    }
    return 0;
}

/* Descodifica u, que ya es de este hilo; en k, cómo se ha leído: en u lo pone quien llama, con mu, que otros lo miran. */
static bool bp_adl_hacer(bp_doc *doc, bp_adl_uno *u, bp_img_guardada *k) {
    /* una cuenta a la que solo le queda lo apartado: el flujo que da más no se acaba de inflar */
    const int64_t pagina = bp_dec_para(doc, BP_ADL_DE_MAS + (int64_t)(u->forma ? u->mide : u->dentro)), imagenes = (int64_t)(BP_DEC_IMAGENES - u->mide);
    bp_cuenta cuenta = {.dec_pagina = pagina, .dec_imagenes = imagenes}, *const antes = bp_cuenta_abrir(&cuenta);
    bp_arena arena;
    bp_arena_init(&arena, 8 * 1024);
    bp_leer_leido();
    const bp_val *stm = bp_load_obj(doc, &arena, u->k.num);
    bp_image_info info = {.is_dct = u->jpeg, .cs_type = BP_CS_RGB};
    bool vale = stm && stm->type == BP_VAL_STREAM && !stm->u.stream.en_memoria && stm->u.stream.data_len == u->k.len &&
                stm->u.stream.data_off <= doc->data_len && u->k.len <= doc->data_len - stm->u.stream.data_off;
    if (vale && u->forma) {
        u->m = (bp_muestras){0};
        u->m.px = bp_decode_stream(doc, &arena, stm, &u->m.n);
        vale = u->m.px != NULL;
    } else if (vale && u->jpeg) { /* las medidas que valen son las del JPEG */
        int w = 0, h = 0;
        u->m = (bp_muestras){0};
        u->m.px = bp_decode_stream(doc, &arena, stm, &u->m.n);
        vale = u->m.px && u->m.n <= INT32_MAX && stbi_info_from_memory(u->m.px, (int)u->m.n, &w, &h, &info.comps) && w > 0 && h > 0 &&
               (uint64_t)w * (uint64_t)h * (u->k.mascara ? 1u : 4u) <= u->mide;
        if (u->k.comps == 4) info.comps = 4;
        if (vale) vale = bp_muestras_jpeg(doc, &arena, stm, &info, u->k.mascara, false, 1, 0, &u->m);
        else free(u->m.px);
    } else {
        vale = vale && bp_muestras_leer(doc, &arena, stm, &info, u->k.mascara, false, 1, 0, &u->m);
    }
    if (!bp_leer_todo() && vale) {
        free(u->m.px);
        vale = false;
    }
    if (vale) {
        if (u->forma) *k = u->k;
        else bp_img_clave(k, stm, &info, u->k.mascara, false);
        k->de_pagina = cuenta.dec_pagina - pagina;
        k->de_imagenes = cuenta.dec_imagenes - imagenes;
    }
    bp_cuenta_abrir(antes);
    bp_arena_free(&arena);
    return vale;
}

/* ¿Valen las muestras de a, leídas por adelantado, para quien pide k? De un JPEG se da lo que sale si no se pide nada especial. */
static bool bp_adl_vale(const bp_img_guardada *a, const bp_img_guardada *k, bool jpeg) {
    if (a->num != k->num || a->off != k->off || a->len != k->len) return false;
    if (!jpeg) return true;
    if (a->mascara || k->mascara) return a->mascara && k->mascara;
    return !k->clave && !k->tinta && k->cs != BP_CS_INDEXED && k->cs != BP_CS_LAB && (a->comps == 4) == (k->comps == 4);
}

static void *bp_adl_hilo(void *arg) {
    struct bp_adelanto *a = (struct bp_adelanto *)arg;
    bp_doc *doc = a->doc;
    pthread_mutex_lock(&a->mu);
    for (int i = 0; i < a->n && !a->acabar; i++) {
        bp_adl_uno *u = &a->u[i];
        if (u->estado != BP_ADL_ESPERA) continue;
        if (!bp_adl_acierta(doc, bp_adl_clase(u)) || !bp_adl_apartar(doc, u->ocupa)) {
            u->va = false;
            continue;
        }
        u->estado = BP_ADL_EN_ELLO;
        pthread_mutex_unlock(&a->mu);
        bp_img_guardada k;
        const bool vale = bp_adl_hacer(doc, u, &k);
        pthread_mutex_lock(&a->mu);
        u->estado = vale ? BP_ADL_HECHO : BP_ADL_FUERA;
        if (vale) u->k = k;
        else bp_adl_tirar(doc, u);
        pthread_cond_broadcast(&a->cv);
    }
    bp_adl_soltar(a);
    pthread_mutex_lock(&doc->ig_mu);
    if (--doc->adl_hilos == 0) pthread_cond_broadcast(&doc->adl_cv);
    pthread_mutex_unlock(&doc->ig_mu);
    return NULL;
}

void bp_adelanto_esperar(bp_doc *doc) {
    pthread_mutex_lock(&doc->ig_mu);
    while (doc->adl_hilos > 0) pthread_cond_wait(&doc->adl_cv, &doc->ig_mu);
    pthread_mutex_unlock(&doc->ig_mu);
}

/* ¿Pide cuatro componentes quien pinta una imagen con ese /ColorSpace, de familia de? Como bp_parse_base_cs. */
static bool bp_adl_cmyk(bp_doc *doc, bp_arena *arena, const bp_val *cs, const bp_val *de) {
    if (!de || !bp_val_is_name(de, "ICCBased")) return bp_name_eq(de ? de : cs, "DeviceCMYK", "CMYK");
    const bp_val *icc = cs->u.arr.len >= 2 ? bp_resolve(doc, arena, cs->u.arr.items[1]) : NULL;
    if (icc && icc->type == BP_VAL_STREAM) icc = icc->u.stream.dict;
    return bp_val_int(bp_dict_get_resolved(doc, arena, icc, "N"), 3) == 4;
}

/* ¿Reparte kripta_jpeg_hilos.inc este JPEG? Los progresivos y los pequeños, no. */
static bool bp_adl_se_reparte(const uint8_t *d, size_t n) {
    const int m = bp_adl_sof(d, n);
    return m == 0 || ((m == 0xC0 || m == 0xC1) && n >= 2u * JH_TROZO_BYTES);
}

/* ¿Hacen el objeto num los hilos de un contenido de fuera? La que se han saltado, o se van a saltar, se deja a quien pregunta. */
static bool bp_adl_fuera(int num) {
    bool hacen = false;
    for (struct bp_adelanto *p = bp_adl_tls; p && !hacen; p = p->padre) {
        pthread_mutex_lock(&p->mu); /* al acabar una, su hilo escribe k */
        for (int i = 0; i < p->n; i++) {
            bp_adl_uno *u = &p->u[i];
            if (u->k.num != num) continue;
            if (u->estado == BP_ADL_ESPERA && !(u->va && bp_adl_acierta(p->doc, bp_adl_clase(u)))) u->estado = BP_ADL_FUERA;
            hacen |= u->estado != BP_ADL_FUERA;
        }
        pthread_mutex_unlock(&p->mu);
    }
    return hacen;
}

/* Quita de lo que esperan los hilos de fuera las imágenes de xo que no están entre las nv de v, las que pinta quien llama. */
static void bp_adl_sobran(const bp_val *xo, const bp_img_do *v, int nv) {
    for (struct bp_adelanto *p = bp_adl_tls; p; p = p->padre) {
        pthread_mutex_lock(&p->mu);
        for (int i = 0; i < p->n; i++) {
            bp_adl_uno *u = &p->u[i];
            if (u->estado != BP_ADL_ESPERA || !u->hondo) continue;
            bool nombra = false, pinta = false;
            for (int j = 0; j < xo->u.dict.len; j++) {
                const bp_val *ref = xo->u.dict.kvs[j].val;
                nombra |= ref && ref->type == BP_VAL_REF && ref->u.ref.num == u->de;
            }
            for (int j = 0; j < nv; j++) pinta |= v[j].ref->u.ref.num == u->de;
            if (nombra && !pinta) u->estado = BP_ADL_FUERA;
        }
        pthread_mutex_unlock(&p->mu);
    }
}

/* Apunta en a el formulario stm, si es grande y su único filtro es Flate. Entre bp_leer_leido y bp_leer_todo. */
static void bp_adl_apuntar_forma(struct bp_adelanto *a, const bp_val *stm, const bp_val *f, const bp_img_do *v) {
    bp_doc *doc = a->doc;
    const size_t len = stm->u.stream.data_len;
    if (v->hondo || len < BP_ADL_FORMA || len > BP_ADL_UNO || !f || !bp_name_eq(f, "FlateDecode", "Fl") || stm->u.stream.en_memoria ||
        bp_dict_get(stm->u.stream.dict, "OC") || !bp_adl_acierta(doc, 2) || bp_adl_fuera(stm->u.stream.obj_num)) return;
    bp_adl_uno u = {.k = {.num = stm->u.stream.obj_num, .len = len}, .forma = true, .lejos = v->lejos, .de = v->ref->u.ref.num,
                    .grupo = bp_dict_get(stm->u.stream.dict, "Group") != NULL, .ms = (double)len / 250e3};
    u.mide = (uint64_t)len * BP_ADL_FORMA_DA < BP_ADL_UNO ? (uint64_t)len * BP_ADL_FORMA_DA : BP_ADL_UNO;
    u.ocupa = u.mide + len;
    a->u[a->n++] = u;
}

/* Apunta en a la imagen stm, o la máscara de una, si es de las que se adelantan. Entre bp_leer_leido y bp_leer_todo. */
static void bp_adl_apuntar(struct bp_adelanto *a, bp_arena *arena, const bp_val *stm, bool mascara, const bp_img_do *v) {
    if (a->n == BP_ADL_MAX || !stm || stm->type != BP_VAL_STREAM || !stm->u.stream.dict || stm->u.stream.obj_num <= 0) return;
    bp_doc *doc = a->doc;
    const bp_val *dict = stm->u.stream.dict, *f = bp_dict_get_resolved(doc, arena, dict, "Filter");
    bool dentro = false; /* de Flate */
    if (f && f->type == BP_VAL_ARRAY && f->u.arr.len == 2) {
        const bp_val *fuera = bp_resolve(doc, arena, f->u.arr.items[0]);
        f = bp_resolve(doc, arena, f->u.arr.items[1]);
        dentro = fuera && f && bp_name_eq(fuera, "FlateDecode", "Fl") && bp_name_eq(f, "DCTDecode", "DCT");
        if (!dentro) return;
    } else if (f && f->type == BP_VAL_ARRAY && f->u.arr.len == 1) {
        f = bp_resolve(doc, arena, f->u.arr.items[0]);
    }
    const bp_val *tipo = bp_dict_get_resolved(doc, arena, dict, "Subtype");
    if (tipo && !dentro && !mascara && bp_val_is_name(tipo, "Form")) bp_adl_apuntar_forma(a, stm, f, v);
    if (!f || !bp_val_is_name(tipo, "Image")) return;
    bp_adl_uno u = {.k = {.num = stm->u.stream.obj_num, .len = stm->u.stream.data_len, .mascara = mascara},
                    .jpeg = bp_name_eq(f, "DCTDecode", "DCT"), .lejos = v->lejos, .hondo = v->hondo,
                    .de = v->ref->u.ref.num};
    if (!u.jpeg && !bp_name_eq(f, "FlateDecode", "Fl")) return;
    for (int i = 0; i < a->n; i++) if (a->u[i].k.num == u.k.num && (!u.jpeg || a->u[i].k.mascara == mascara)) return;
    const double px = bp_val_num(bp_dict_get_resolved(doc, arena, dict, "Width"), 0.0) *
                      bp_val_num(bp_dict_get_resolved(doc, arena, dict, "Height"), 0.0);
    if (!u.jpeg) u.mide = bp_dec_medida(doc, arena, dict);
    else if (px > 0.0 && px < 1e9) u.mide = (uint64_t)px * (mascara ? 1u : 4u);
    if (dentro) u.dentro = (uint64_t)u.k.len * BP_ADL_JPEG_FLATE;
    u.ocupa = u.mide + u.k.len + u.dentro;
    if (u.mide == 0 || u.mide > BP_ADL_UNO || u.k.len > BP_ADL_UNO || bp_adl_fuera(u.k.num) || bp_img_hay(doc, u.k.num) ||
        bp_img_sujeta(bp_cuenta_de(doc), u.k.num, u.jpeg, mascara)) return;
    if (u.jpeg && !mascara) { /* con estos no se piden las muestras corrientes */
        const bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
        const bp_val *de = cs && cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0 ? bp_resolve(doc, arena, cs->u.arr.items[0]) : NULL;
        if (de && (bp_val_is_name(de, "Indexed") || bp_val_is_name(de, "Lab") || bp_val_is_name(de, "Separation") ||
                   bp_val_is_name(de, "DeviceN"))) return;
        u.k.comps = bp_adl_cmyk(doc, arena, cs, de) ? 4 : 3;
    }
    u.ms = (double)stm->u.stream.data_len / 250e3 + (u.jpeg ? px / 200e3 : (double)u.mide / 4e6);
    const size_t off = stm->u.stream.data_off;
    u.reparte = u.jpeg && !mascara && !stm->u.stream.en_memoria && off <= doc->data_len && u.k.len <= doc->data_len - off &&
                (dentro ? u.k.len >= 2u * JH_TROZO_BYTES : bp_adl_se_reparte(doc->data + off, u.k.len)); /* sin inflar no se ve si es progresivo */
    a->u[a->n++] = u;
}

/* Empieza con las n imágenes de v, que las pinta quien llama, con hilos hilos; las de dentro se leen en mira. NULL si no compensa. En
 * *antes, lo que hay que dar a bp_adelanto_acabar. */
static struct bp_adelanto *bp_adl_lanzar(bp_doc *doc, bp_arena *de, bp_arena *mira, const bp_img_do *v, int n, int hilos) {
    if (KRIPTA_WEB || n == 0 || !bp_adl_puede(doc, hilos)) return NULL;
    struct bp_adelanto t = {.padre = bp_adl_tls, .doc = doc, .quedan = 1}, *a = &t; /* casi nunca compensa: aún sin pedir memoria */
    for (int i = 0; i < n && a->n < BP_ADL_MAX; i++) {
        const int antes = a->n;
        const unsigned faltas = bp_faltas;
        bp_arena *const arena = v[i].hondo ? mira : de;
        bp_leer_leido();
        const bp_val *stm = bp_resolve(doc, arena, v[i].ref);
        if (stm && stm->type == BP_VAL_STREAM && stm->u.stream.dict) {
            const bp_val *masc = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "SMask");
            if (!masc) masc = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Mask");
            bp_adl_apuntar(a, arena, stm, false, &v[i]);
            if (a->n > antes && a->u[antes].jpeg && masc && masc->type == BP_VAL_ARRAY) a->n = antes; /* con clave se lee de otra forma */
            bp_adl_apuntar(a, arena, masc, true, &v[i]);
        }
        if (!bp_leer_todo() || (v[i].hondo && bp_faltas != faltas)) a->n = antes;
        if (v[i].hondo) bp_faltas = faltas; /* la página no pierde nada */
    }
    /* Los que no compensan los hace quien dibuja: los baratos; el primero, si llega enseguida, que a un grupo no; y el JPEG que acaba
     * él antes, aunque empiece al llegar, porque lo reparte entre todos: en la cuarta parte, más o menos. */
    double ms = 0.0, llega = 0.0;
    int m = 0, mas = 0;
    for (int i = 0; i < a->n; i++) {
        bp_adl_uno *u = &a->u[i];
        const double cuando = llega + (double)u->lejos / 5000.0;
        const double solo = u->reparte ? u->ms / (hilos < 4 ? hilos : 4) : u->ms;
        const bool suyo = (i == 0 && u->lejos < BP_ADL_LEJOS && !u->grupo) || (solo < u->ms && u->ms > cuando + solo + 0.5);
        if (suyo) llega += solo;
        if (suyo || u->ms < BP_ADL_BARATA) u->estado = BP_ADL_FUERA;
        else ms += u->ms < BP_ADL_MENUDA ? u->ms / 2.0 : u->ms, m++, mas |= u->hondo, u->va = true;
    }
    if (m == 0 || ms < 0.6) return NULL;
    a = (struct bp_adelanto *)malloc(sizeof(*a));
    if (!a) return NULL;
    *a = t;
    if (pthread_mutex_init(&a->mu, NULL) != 0) {
        free(a);
        return NULL;
    }
    pthread_cond_init(&a->cv, NULL);
    /* Quien dibuja hace la primera de un formulario y los hilos las demás; si las hacen todas los hilos, él las espera: hace falta otro. */
    const int h = m < BP_ADL_HILOS + mas ? m : BP_ADL_HILOS + mas;
    int van = 0;
    for (; van < h && van < hilos - 1 + mas; van++) {
        pthread_t hilo;
        pthread_mutex_lock(&doc->ig_mu);
        const bool cabe = doc->adl_hilos < BP_ADL_HILOS_DOC;
        if (cabe) doc->adl_hilos++;
        pthread_mutex_unlock(&doc->ig_mu);
        if (!cabe) break;
        pthread_mutex_lock(&a->mu);
        a->quedan++;
        pthread_mutex_unlock(&a->mu);
        if (bp_pthread_create_small(&hilo, bp_adl_hilo, a) == 0) {
            pthread_detach(hilo);
            continue;
        }
        pthread_mutex_lock(&a->mu);
        a->quedan--;
        pthread_mutex_unlock(&a->mu);
        pthread_mutex_lock(&doc->ig_mu);
        doc->adl_hilos--;
        pthread_mutex_unlock(&doc->ig_mu);
        break;
    }
    for (int i = 0; van == 0 && i < a->n; i++) a->u[i].va = false; /* no hay quien las haga: que las adelante lo de dentro */
    return a;
}

void bp_adelanto_acabar(struct bp_adelanto *a, struct bp_adelanto *antes) {
    bp_adl_tls = antes;
    if (!a) return;
    pthread_mutex_lock(&a->mu);
    a->acabar = true;
    bp_adl_soltar(a);
}

/* Las muestras de la imagen k, que son de quien las pide, y lo que han costado; false si le toca hacerlas a él. */
static bool bp_adl_coger(bp_doc *doc, const bp_img_guardada *k, bool jpeg, bp_muestras *m, bp_cuenta *coste) {
    bool hecho = false, hondo = false;
    for (struct bp_adelanto *a = bp_adl_tls; a && a->doc == doc && !hecho; a = a->padre) {
        pthread_mutex_lock(&a->mu);
        for (int i = 0; i < a->n && !hecho; i++) {
            bp_adl_uno *u = &a->u[i];
            if (u->k.num != k->num || u->forma || u->jpeg != jpeg || u->estado == BP_ADL_FUERA) continue;
            if (jpeg && u->k.mascara != k->mascara) continue;
            while (u->estado == BP_ADL_EN_ELLO) pthread_cond_wait(&a->cv, &a->mu);
            if (u->estado == BP_ADL_ESPERA) u->estado = BP_ADL_FUERA; /* la hace quien la pide */
            if (u->estado == BP_ADL_HECHO && bp_adl_vale(&u->k, k, jpeg)) {
                *m = u->m;
                coste->dec_pagina = u->k.de_pagina;
                coste->dec_imagenes = u->k.de_imagenes;
                u->m.px = NULL;
                bp_adl_devolver(doc, u->ocupa);
                u->estado = BP_ADL_FUERA;
                hecho = true;
                hondo = u->hondo;
            }
        }
        pthread_mutex_unlock(&a->mu);
    }
    if (hecho) __atomic_add_fetch(&doc->adl_cogidas[hondo], 1, __ATOMIC_RELAXED);
    return hecho;
}

/* Los datos del flujo stm, que son de quien los pide, si es un formulario inflado por adelantado, y a la cuenta de la página, lo que
 * han costado; NULL si le toca hacerlo a él: también si con lo que queda de la cuenta no le habrían salido enteros. */
static uint8_t *bp_adl_flujo(bp_doc *doc, const bp_val *stm, size_t *n) {
    const int num = stm->u.stream.obj_num;
    if (!bp_adl_tls || num <= 0 || stm->u.stream.en_memoria || stm->u.stream.data_len < BP_ADL_FORMA) return NULL;
    uint8_t *d = NULL;
    bp_cuenta coste = {0};
    for (struct bp_adelanto *a = bp_adl_tls; a && a->doc == doc && !d; a = a->padre) {
        pthread_mutex_lock(&a->mu);
        for (int i = 0; i < a->n && !d; i++) {
            bp_adl_uno *u = &a->u[i];
            if (!u->forma || u->k.num != num || u->k.len != stm->u.stream.data_len || u->estado == BP_ADL_FUERA) continue;
            while (u->estado == BP_ADL_EN_ELLO) pthread_cond_wait(&a->cv, &a->mu);
            if (u->estado == BP_ADL_ESPERA) u->estado = BP_ADL_FUERA; /* lo hace quien lo pide */
            if (u->estado != BP_ADL_HECHO || !bp_dec_queda(doc, u->k.de_pagina)) continue;
            d = u->m.px;
            *n = u->m.n;
            coste.dec_pagina = u->k.de_pagina;
            u->m.px = NULL;
            bp_adl_devolver(doc, u->ocupa);
            u->estado = BP_ADL_FUERA;
        }
        pthread_mutex_unlock(&a->mu);
    }
    if (!d) return NULL;
    bp_dec_cobrar(doc, &coste);
    __atomic_add_fetch(&doc->adl_cogidas[2], 1, __ATOMIC_RELAXED);
    return d;
}
