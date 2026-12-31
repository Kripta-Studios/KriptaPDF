/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fuentes por adelantado (Kripta Studios, 2026). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Solo lo incluye
 * src/fuentes/kripta_fuentes.c.
 *
 * De cargar una fuente incrustada, casi todo es inflar su programa. Al empezar una página, el explorador de
 * kripta_objstm_adelantado.inc busca los de sus fuentes sin cargar y otros hilos los inflan; kf_leer_flujo se queda con el que ya
 * esté, espera al que esté a medias y, si no, lo infla como siempre. Son los mismos bytes: inflar solo depende del fichero. Aquí
 * no se cobra nada: lo que cuesta una fuente lo paga quien la usa, al usarla, la haya inflado quien la haya inflado.
 *
 * Lleva los de una página a la vez, como mucho KF_ADE_MAX, de los que caben KF_ADE_SALE bytes. Un programa se adelanta una vez
 * por documento: los que la página no usa se sueltan al acabarla, sin esperar a nadie, y no se vuelven a inflar en las demás. Si lo
 * inflado sin usar pasa de KF_ADE_VANO bytes, el documento deja de adelantar; lo que se usa lo descuenta. */
enum { KF_ADE_MAX = 8, KF_ADE_HILOS = 3, KF_ADE_VISTOS = 65536 };
#define KF_ADE_ENTRA_MIN ((size_t)8 << 10) /* bytes comprimidos: menos se inflan antes de lo que tarda en llegar otro hilo */
#define KF_ADE_ENTRA_MAX ((size_t)2 << 20)
#define KF_ADE_SALE ((size_t)4 << 20)      /* bytes inflados de cada uno; el que pasa no se adelanta */
#define KF_ADE_JUNTOS ((size_t)8 << 20)    /* bytes inflados de una página: desde ahí no se empieza otro */
#define KF_ADE_VANO ((size_t)8 << 20)

typedef enum kf_ade_estado { KF_ADE_FUERA, KF_ADE_ESPERA, KF_ADE_A_MEDIAS, KF_ADE_HECHO } kf_ade_estado;
typedef struct kf_ade_flujo {
    size_t off, len;
    kf_ade_estado estado;
    uint8_t *d; /* solo si KF_ADE_HECHO */
    size_t n;
} kf_ade_flujo;

struct kf_adelanto {
    pthread_mutex_t mu; /* de todo lo demás; el último que se toma */
    pthread_cond_t c;   /* algún flujo ha dejado de estar a medias */
    bp_doc *doc;
    kf_indice vistos;   /* posición + 1 de los flujos ya leídos o adelantados, y KF_CLAVE_REF de lo que dio bp_kf_faltan */
    kf_ade_flujo v[KF_ADE_MAX];
    int n, sig;         /* los que hay, y el primero que no ha mirado ningún hilo */
    size_t sale, vano;  /* bytes inflados para esta página, y los del documento que nadie ha usado */
    bool abierto;       /* hay una página a la que servir */
    pthread_t th[KF_ADE_HILOS];
    int hilos, creados, vivos; /* tope de esta página, y los suyos; no se empieza otra mientras quede alguno vivo */
};

static void *kf_ade_hilo(void *arg) {
    struct kf_adelanto *const x = (struct kf_adelanto *)arg;
    pthread_mutex_lock(&x->mu);
    while (x->abierto && x->sig < x->n && x->sale < KF_ADE_JUNTOS) {
        kf_ade_flujo *const e = &x->v[x->sig++];
        if (e->estado != KF_ADE_ESPERA) continue;
        e->estado = KF_ADE_A_MEDIAS;
        pthread_mutex_unlock(&x->mu);
        uint8_t *d = NULL;
        size_t n = 0;
        const bool ok = bp_flate_doc(x->doc, e->off, e->len, &d, &n, KF_ADE_SALE);
        pthread_mutex_lock(&x->mu);
        if (ok) {
            x->sale += n;
            x->vano += n; /* hasta que alguien lo use */
        }
        if (ok && x->abierto) {
            e->d = d;
            e->n = n;
            e->estado = KF_ADE_HECHO;
        } else {
            if (ok) free(d);
            e->estado = KF_ADE_FUERA;
        }
        pthread_cond_broadcast(&x->c);
    }
    x->vivos--;
    pthread_mutex_unlock(&x->mu);
    return NULL;
}

/* El flujo de off, si está adelantado y no pasa de tope bytes. Desde ahora no se adelanta más. */
static bool kf_ade_tomar(struct kf_adelanto *x, size_t off, size_t len, uint8_t **d, size_t *n, size_t tope) {
    bool ok = false;
    pthread_mutex_lock(&x->mu);
    const uint64_t k = (uint64_t)off + 1u;
    if (x->vistos.n < KF_ADE_VISTOS && kf_indice_buscar(&x->vistos, k) < 0) (void)kf_indice_poner(&x->vistos, k, 0);
    for (int i = 0; i < x->n; i++) {
        kf_ade_flujo *const e = &x->v[i];
        if (e->off != off || e->len != len) continue;
        /* mientras espera, la página que lo pidió puede acabar y otra reutilizar el hueco */
        while (e->estado == KF_ADE_A_MEDIAS && e->off == off && e->len == len) pthread_cond_wait(&x->c, &x->mu);
        if (e->off != off || e->len != len) break;
        if (e->estado == KF_ADE_HECHO) {
            ok = e->n <= tope;
            if (ok) {
                x->vano -= x->vano < e->n ? x->vano : e->n;
                *d = e->d;
                *n = e->n;
            } else free(e->d);
            e->d = NULL;
        }
        e->estado = KF_ADE_FUERA;
        break;
    }
    pthread_mutex_unlock(&x->mu);
    return ok;
}

/* Con x->mu, o sin nadie más. */
static void kf_ade_soltar(struct kf_adelanto *x) {
    x->abierto = false;
    for (int i = 0; i < x->n; i++) {
        kf_ade_flujo *const e = &x->v[i];
        if (e->estado == KF_ADE_A_MEDIAS) continue; /* lo suelta quien lo infla */
        free(e->d);
        e->d = NULL;
        e->estado = KF_ADE_FUERA;
    }
}

static void kf_ade_recoger(struct kf_adelanto *x) {
    for (int i = 0; i < x->creados; i++) pthread_join(x->th[i], NULL);
    x->creados = 0;
}

static struct kf_adelanto *kf_ade_crear(bp_doc *doc) {
    struct kf_adelanto *x = (struct kf_adelanto *)calloc(1, sizeof(*x));
    if (!x) return NULL;
    pthread_mutex_init(&x->mu, NULL);
    pthread_cond_init(&x->c, NULL);
    x->doc = doc;
    return x;
}

static void kf_ade_liberar(struct kf_adelanto *x) {
    if (!x) return;
    pthread_mutex_lock(&x->mu);
    kf_ade_soltar(x);
    pthread_mutex_unlock(&x->mu);
    kf_ade_recoger(x);
    kf_indice_liberar(&x->vistos);
    pthread_cond_destroy(&x->c);
    pthread_mutex_destroy(&x->mu);
    free(x);
}

int bp_kf_faltan(bp_doc *doc, const bp_val *fuentes, int *num, int max) {
    struct bp_kf_cache *const c = doc->kf;
    if (!c || !c->ade || !fuentes || (fuentes->type != BP_VAL_DICT && fuentes->type != BP_VAL_REF)) return 0;
    kf_indice *const vistos = &c->ade->vistos;
    const bool una = fuentes->type == BP_VAL_REF;
    const int hay = una ? 1 : fuentes->u.dict.len < 256 ? fuentes->u.dict.len : 256;
    int n = 0;
    if (pthread_mutex_trylock(&c->mu) == 0) {
        pthread_mutex_lock(&c->ade->mu);
        for (int i = 0; i < hay && n < max; i++) {
            const bp_val *v = una ? fuentes : fuentes->u.dict.kvs[i].val;
            if (!v || v->type != BP_VAL_REF || vistos->n >= KF_ADE_VISTOS) continue;
            const uint64_t k = KF_CLAVE_REF(v->u.ref.num);
            /* una sola vez, se use o no: si no, las que ninguna página usa arrancarían un hilo en todas */
            if (kf_indice_buscar(&c->ent_ind, k) < 0 && kf_indice_buscar(vistos, k) < 0 && kf_indice_poner(vistos, k, 0)) num[n++] = v->u.ref.num;
        }
        pthread_mutex_unlock(&c->ade->mu);
        pthread_mutex_unlock(&c->mu);
    }
    return n;
}

bool bp_kf_adelanto_abrir(bp_doc *doc, int hilos) {
    struct kf_adelanto *const x = doc->kf ? doc->kf->ade : NULL;
    if (!x || hilos < 2) return false;
    pthread_mutex_lock(&x->mu);
    const bool si = !x->abierto && x->vivos == 0 && x->vistos.n < KF_ADE_VISTOS && x->vano < KF_ADE_VANO;
    if (si) {
        kf_ade_recoger(x); /* ya han acabado: no esperan a nadie */
        memset(x->v, 0, sizeof(x->v));
        x->n = x->sig = 0;
        x->sale = 0;
        x->hilos = hilos - 1 < KF_ADE_HILOS ? hilos - 1 : KF_ADE_HILOS;
        x->abierto = true;
    }
    pthread_mutex_unlock(&x->mu);
    return si;
}

void bp_kf_adelantar(bp_doc *doc, const bp_val *stm) {
    struct kf_adelanto *const x = doc->kf->ade;
    if (!stm || stm->type != BP_VAL_STREAM || !stm->u.stream.dict) return;
    const size_t off = stm->u.stream.data_off, len = stm->u.stream.data_len;
    if (len < KF_ADE_ENTRA_MIN || len > KF_ADE_ENTRA_MAX || off > doc->data_len || len > doc->data_len - off) return;
    const bp_val *f = bp_dict_get(stm->u.stream.dict, "Filter");
    if (f && f->type == BP_VAL_ARRAY && f->u.arr.len == 1) f = f->u.arr.items[0];
    if (!f || f->type != BP_VAL_NAME || (strcmp(f->u.str.s, "FlateDecode") != 0 && strcmp(f->u.str.s, "Fl") != 0)) return;
    if (bp_dict_get(stm->u.stream.dict, "DecodeParms")) return;
    const uint64_t k = (uint64_t)off + 1u;
    pthread_mutex_lock(&x->mu);
    if (x->abierto && x->n < KF_ADE_MAX && x->vistos.n < KF_ADE_VISTOS && kf_indice_buscar(&x->vistos, k) < 0 &&
        kf_indice_poner(&x->vistos, k, 0)) {
        x->v[x->n++] = (kf_ade_flujo){.off = off, .len = len, .estado = KF_ADE_ESPERA};
        if (x->creados < x->hilos && bp_pthread_create_small(&x->th[x->creados], kf_ade_hilo, x) == 0) {
            x->creados++;
            x->vivos++;
        }
    }
    pthread_mutex_unlock(&x->mu);
}

void bp_kf_adelanto_cerrar(bp_doc *doc) {
    struct kf_adelanto *const x = doc->kf->ade;
    pthread_mutex_lock(&x->mu);
    kf_ade_soltar(x);
    pthread_mutex_unlock(&x->mu);
}
