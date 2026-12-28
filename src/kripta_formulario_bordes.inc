/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un formulario con recortes oblicuos, puesto a su tamaño dentro de una textura, se compone con sus bordes y no se guarda en la caché: con
 * varias copias en cada nivel, cada una volvía a dibujar todo lo de dentro (Kripta Studios, 2026-12-26). Aquí se queda tal cual, en coma
 * flotante y con sus bordes, mientras se dibuja la textura de más afuera. Solo vale si al dibujarlo otra vez pasaría lo mismo
 * (kripta_formulario_memo.inc), así que da igual que esté o no. */

#define BP_FB_COPIAS 12
#define BP_FB_BYTES (64u << 20) /* de todo el documento; con un presupuesto de memoria, la octava parte de él si es menos */

typedef struct {
    float *rgba; /* NULL: libre */
    bp_rs_memoria bordes;
    int obj_num, recursos, w, h, n_clave, contexto, alto;
    float muestras;
    double bbox[4];
    uint8_t *clave;
    bp_form_memo memo;
    unsigned de; /* no 0: dibujado como la textura con este memo.id (bp_form_falta.bordes), y vale donde valga ella */
    int64_t trabajo, smask, smask_tope; /* lo que gastó; de smask, si cupo todo */
    unsigned usos_smask;
    int pila[BP_SMASK_NIVELES], n_pila, depth; /* las máscaras de fuera y la profundidad al dibujarla; n_pila -1: no gastó en máscaras */
    size_t bytes;
    unsigned uso;
} bp_fb_copia;

static _Thread_local struct {
    bool abierto;
    unsigned hora;
    bp_fb_copia c[BP_FB_COPIAS];
} bp_fb;

static bool bp_patron_dentro(void); /* kripta_patron_mosaico.inc */
/* ¿Se está pintando un mosaico, una letra Type 3 o un knockout? Lo de dentro depende de él: un mosaico no se pinta a sí mismo, y las letras
 * de dentro de otra tienen un cupo. */
static bool bp_fb_dentro(void) { return bp_t3_nivel > 0 || bp_ko_dentro || bp_patron_dentro(); }

/* ¿Están las mismas máscaras a medias que al dibujar c, y a la misma profundidad? Las suyas dependen de eso: cuáles se niegan y qué gastan. */
static bool bp_fb_mismo_sitio(const bp_doc *doc, const bp_fb_copia *c, int depth) {
    return c->n_pila < 0 || (!__atomic_load_n(&doc->cortado, __ATOMIC_RELAXED) && !bp_fb_dentro() && c->n_pila == bp_smask_n && c->depth == depth &&
                             memcmp(c->pila, bp_smask_pila, (size_t)bp_smask_n * sizeof(int)) == 0);
}

static void bp_fb_soltar(bp_doc *doc, bp_fb_copia *c) {
    if (!c->rgba) return;
    __atomic_sub_fetch(&doc->bordes_bytes, c->bytes, __ATOMIC_RELAXED);
    free(c->rgba);
    free(c->clave);
    free(c->memo.lista);
    bp_rs_memoria_soltar(&c->bordes);
    memset(c, 0, sizeof(*c));
}

/* Empieza la textura de más afuera: true, y al acabar, bp_fb_cerrar. */
static bool bp_fb_abrir(void) {
    if (bp_fb.abierto) return false;
    return bp_fb.abierto = true;
}

static void bp_fb_cerrar(bp_doc *doc) {
    for (int i = 0; i < BP_FB_COPIAS; i++) bp_fb_soltar(doc, &bp_fb.c[i]);
    bp_fb.abierto = false;
}

/* El guardado que saldría igual ahora, o NULL. Si lo hay, la página queda como si se hubiera dibujado. */
static bp_fb_copia *bp_fb_buscar(const bp_doc *doc, unsigned de, int obj_num, int recursos, int w, int h, float muestras, const double bbox[4], const uint8_t *clave,
                                 int n_clave, int depth) {
    for (int i = 0; bp_fb.abierto && i < BP_FB_COPIAS; i++) {
        bp_fb_copia *c = &bp_fb.c[i];
        if (!c->rgba || c->de != de || c->obj_num != obj_num || c->recursos != recursos || c->w != w || c->h != h || c->muestras != muestras ||
            c->contexto != bp_form_contexto() || memcmp(c->bbox, bbox, sizeof(c->bbox)) != 0 || c->n_clave != n_clave ||
            (n_clave > 0 && memcmp(c->clave, clave, (size_t)n_clave) != 0) || (!de && !bp_memo_cumple(&c->memo)) || !bp_fb_mismo_sitio(doc, c, depth) ||
            (c->smask > 0 && bp_cupo.smask + c->smask > bp_cupo.smask_tope)) continue;
        if (!de) {
            bp_memo_otra_vez(&c->memo);
            bp_cupo.trabajo += c->trabajo;
            bp_cupo.smask += c->smask;
            bp_cupo.smask_tope += c->smask_tope;
            bp_cupo.usos += c->usos_smask;
            bp_smask_usos += c->usos_smask;
        }
        c->uso = ++bp_fb.hora;
        return c;
    }
    return NULL;
}

/* Se queda con rgba y con bordes, si caben y si, desde antes, dibujarlo solo ha hecho cosas que se pueden repetir; si no, NULL y son de
 * quien llama. trabajo: el bp_cupo.trabajo de antes. */
static bp_fb_copia *bp_fb_guardar(bp_doc *doc, unsigned de, int obj_num, int recursos, int w, int h, float muestras, const double bbox[4], const uint8_t *clave,
                                  int n_clave, bp_form_antes antes, const bp_form_cuenta *cuenta, int64_t trabajo, float *rgba,
                                  bp_rs_memoria *bordes, int depth) {
    const bp_form_gasto a = cuenta->gasto, b = bp_form_cuenta_abrir().gasto;
    const unsigned usos_smask = bp_smask_usos - antes.usos_smask;
    const bool mascaras = usos_smask != 0 || a.smask != b.smask || a.smask_tope != b.smask_tope;
    if (mascaras && (de || bp_fb_dentro() || __atomic_load_n(&doc->cortado, __ATOMIC_RELAXED) || bp_smask_texturas != antes.texturas || bp_pagina_a_medias())) return NULL;
    if (!bp_fb.abierto || recursos == BP_FORM_AJENOS || bordes->fuera != 0 || bp_rt_gasto(antes.rt) != 0 || bp_dec_a_medias(doc) ||
        bp_cupo.usos - antes.usos != bp_memo.usos - antes.usos_memo + usos_smask || a.grupos != b.grupos || a.heredados != b.heredados || a.formas != b.formas ||
        a.inl != b.inl || a.patrones != b.patrones || a.guiones != b.guiones ||
        a.trabajo != b.trabajo) return NULL;
    size_t tope = BP_FB_BYTES;
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 8u < tope) tope = doc->mem_budget_bytes / 8u;
    const size_t bytes = (size_t)w * (size_t)h * 4u * sizeof(float) + bordes->cap * sizeof(*bordes->v);
    if (bytes > tope) return NULL;
    bp_form_memo memo = {0};
    if (!de && !bp_memo_resumir(antes.orden, &memo)) return NULL;
    bool repetible = memo.nd == 0;
    for (int k = 0; k < memo.n; k++) repetible = repetible && !(memo.lista[k] & 4);
    uint8_t *copia = repetible ? (uint8_t *)malloc((size_t)n_clave + 1u) : NULL;
    if (!copia) {
        free(memo.lista);
        return NULL;
    }
    if (n_clave > 0) memcpy(copia, clave, (size_t)n_clave);
    bp_fb_copia *c = NULL;
    for (;;) { /* el libre, o el que lleva más sin usarse */
        c = &bp_fb.c[0];
        bp_fb_copia *viejo = NULL;
        for (int i = 0; i < BP_FB_COPIAS; i++) {
            bp_fb_copia *q = &bp_fb.c[i];
            if (c->rgba && !q->rgba) c = q;
            if (q->rgba && (!viejo || (int)(q->uso - viejo->uso) < 0)) viejo = q;
        }
        if (!c->rgba && __atomic_load_n(&doc->bordes_bytes, __ATOMIC_RELAXED) + bytes <= tope) break;
        if (!viejo) { /* lo demás es de otros hilos */
            free(copia);
            free(memo.lista);
            return NULL;
        }
        bp_fb_soltar(doc, viejo);
    }
    __atomic_add_fetch(&doc->bordes_bytes, bytes, __ATOMIC_RELAXED);
    free(bordes->cob);
    free(bordes->orla);
    free(bordes->dentro);
    free(bordes->lugar);
    bordes->cob = bordes->orla = bordes->dentro = NULL;
    bordes->lugar = NULL;
    *c = (bp_fb_copia){.rgba = rgba, .bordes = *bordes, .obj_num = obj_num, .recursos = recursos, .w = w, .h = h, .n_clave = n_clave,
                       .contexto = bp_form_contexto(), .alto = bp_form_alto + 1, .muestras = muestras, .clave = copia, .memo = memo, .de = de,
                       .trabajo = bp_cupo.trabajo - trabajo, .smask = b.smask - a.smask, .smask_tope = b.smask_tope - a.smask_tope,
                       .usos_smask = usos_smask, .n_pila = mascaras ? bp_smask_n : -1, .depth = depth, .bytes = bytes, .uso = ++bp_fb.hora};
    memcpy(c->bbox, bbox, sizeof(c->bbox));
    memcpy(c->pila, bp_smask_pila, sizeof(c->pila));
    return c;
}
