/* SPDX-License-Identifier: AGPL-3.0-only */
/* ¿Se pintan los grupos knockout de la página con la forma de lo que llevan dentro? (Kripta Studios, 2026-12-29). Incluido por bp_render.c.
 *
 * Un knockout que se queda sin presupuesto a medias sale muy distinto, y si pasa en la página y no en una de sus ventanas, no se parecen. Aquí se
 * decide antes de pintar el primero, una vez para todos los de la página. Se suma lo que costarían, con sus repeticiones, mirando los contenidos: los
 * píxeles de cada grupo, lo que se cobra por cada objeto de un knockout y los de volver a dibujar los formularios, mosaicos y glifos que lleva.
 * Si caben, solo queda por cobrar el trabajo interior de las formas (bp_ko_silueta_acabar). Si no cabe, ninguno: el presupuesto
 * se gasta y se acaba como siempre, el fondo de un grupo de
 * dentro es lo que el knockout lleva pintado, y su alfa vale por su forma.
 *
 * La decisión es la misma en la página y en sus ventanas, a cualquier escala, con cualquier número de hilos y se haya dibujado antes lo que se haya
 * dibujado: el coste va en páginas, no en píxeles, y lo que se lee se lee aparte (bp_leer_propia), con una cuenta y unos límites que no son los de la
 * página. Se cuenta de más, y en la duda es que no: contenidos que no se pueden leer enteros o que pasan de los límites, formularios que se
 * contienen, que heredan los recursos y pintan otros, y knockouts o grupos no aislados en una máscara suave, un patrón o una letra Type 3: lo que
 * se pinta ahí no se suma, y el presupuesto ya no lo pararía. */

#define BP_COTA_BYTES ((size_t)1 << 20)   /* de contenido que se miran, contando las repeticiones */
#define BP_COTA_GASTO ((int64_t)8 << 20)  /* que se descodifican, y otros tantos de object streams */
#define BP_COTA_PASADAS ((double)BP_GRUPO_PINTURA_MIN) /* bytes de contenido, contando las pasadas de cada grupo: los del menor presupuesto */
#define BP_COTA_FORMULARIOS 4096          /* los Do que se siguen */
#define BP_COTA_RECURSOS 16384            /* los que se miran */
#define BP_COTA_ESTADOS 512               /* q abiertos entre todos los niveles */
#define BP_COTA_TEXTURA (BP_FORM_MUESTRAS * BP_FORM_MUESTRAS) /* píxeles de la textura de un formulario por cada uno de los de la página */

static uint8_t *bp_load_page_contents(bp_doc *doc, bp_arena *arena, const bp_val *page_dict, size_t *out_len);
static uint8_t *bp_anot_preparar(bp_doc *doc, bp_arena *arena, const bp_page_resolved *page, const bp_val **res_out, size_t *len_out);
static void bp_caja_visible(const bp_page_resolved *page, double *x0, double *y0, double *x1, double *y1);

/* Lo que ya se sabe de cada objeto. */
enum { BP_COTA_MIRADO = 1, BP_COTA_TRAMA = 2, BP_COTA_LEIDO = 4, BP_COTA_FUNDE = 8, BP_COTA_SU_TRAMA = 16, BP_COTA_OPACO = 32 };

typedef struct bp_cota {
    bp_doc *doc;
    bp_arena *arena;
    uint8_t *sabe; /* por número de objeto */
    int n_sabe;
    bp_op_val *ops; /* de un contenido cada vez */
    bp_tok_buf tb;
    bp_mat *estados;
    int n_estados;
    double area; /* de la página */
    size_t bytes;
    int formularios, recursos, funden; /* los que quedan por mirar */
    int knockouts;
    int pila[BP_GRUPO_MAX_PROF + 1]; /* los formularios en los que está el que se mira */
    bool cambia_tr; /* se ha podido cambiar el modo de texto, también en quien llama al formulario */
    bool no;
} bp_cota;

/* Lo que pinta un contenido, o un formulario, en páginas. */
typedef struct bp_cota_suma {
    double grupos, formas; /* lo que gasta de cada presupuesto */
    double caro;           /* imágenes, sombreados y objetos sueltos, que al pintar su forma se pintan otra vez */
    double objetos, caras; /* del contenido, sin los de sus formularios */
    double directas;       /* formas de mosaicos y glifos que puede pintar directamente el knockout */
    double de_tramas;      /* esas formas en páginas, con las de los formularios */
    double bytes;          /* que se interpretan: un grupo pequeño dentro de otros no aislados apenas pinta, pero se recorre muchas veces */
    bool trama;            /* puede pintar con un patrón de mosaico o una letra Type 3: lo que cuesta repetirlo se cobra al pintar */
} bp_cota_suma;

static bool bp_cota_es_k(bp_cota *c, const bp_val *stm) {
    const bp_val *g = bp_grupo_dic(c->doc, c->arena, stm->u.stream.dict), *k = g ? bp_dict_get_resolved(c->doc, c->arena, g, "K") : NULL;
    return k && k->type == BP_VAL_BOOL && k->u.b;
}

/* Mira los recursos res: con todos, también sus formularios. Que no, si ahí hay un knockout o un grupo que se funde con su fondo. Devuelve si llevan algún patrón de mosaico o alguna
 * fuente Type 3. */
static bool bp_cota_mirar(bp_cota *c, const bp_val *res, bool todos, int hondo) {
    static const char *const clases[] = {"Pattern", "Font", "ExtGState", "XObject"};
    bool trama = false;
    if (!res || res->type != BP_VAL_DICT) return false;
    if (hondo > BP_GRUPO_MAX_PROF) c->no = true;
    for (int k = 0; k < (todos ? 4 : 3) && !c->no; k++) {
        const bp_val *d = bp_dict_get_resolved(c->doc, c->arena, res, clases[k]);
        for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len && !c->no; i++) {
            const bp_val *v = d->u.dict.kvs[i].val;
            if (--c->recursos < 0) {
                c->no = true;
                break;
            }
            const int num = v && v->type == BP_VAL_REF && v->u.ref.num > 0 && v->u.ref.num < c->n_sabe ? v->u.ref.num : 0;
            if (num && (c->sabe[num] & BP_COTA_MIRADO)) {
                trama |= (c->sabe[num] & BP_COTA_TRAMA) != 0;
                continue;
            }
            if (num) c->sabe[num] |= BP_COTA_MIRADO;
            const bp_val *o = bp_resolve(c->doc, c->arena, d->u.dict.kvs[i].val), *stm = NULL, *f = k == 1 ? o : NULL;
            bool suya = false;
            if (o && k == 2 && o->type == BP_VAL_DICT) {
                const bp_val *m = bp_dict_get_resolved(c->doc, c->arena, o, "SMask"), *l = bp_dict_get_resolved(c->doc, c->arena, o, "Font");
                if (m && m->type == BP_VAL_DICT) stm = bp_dict_get_resolved(c->doc, c->arena, m, "G");
                if (l && l->type == BP_VAL_ARRAY && l->u.arr.len > 0) f = bp_resolve(c->doc, c->arena, l->u.arr.items[0]);
            } else if (o && o->type == BP_VAL_STREAM && k != 1) {
                if (k == 0) suya = true;
                if (k == 0 || bp_val_is_name(bp_dict_get_resolved(c->doc, c->arena, o->u.stream.dict, "Subtype"), "Form")) stm = o;
            }
            if (stm && stm->type == BP_VAL_STREAM) {
                const bp_val *r = bp_dict_get_resolved(c->doc, c->arena, stm->u.stream.dict, "Resources");
                if (!r || bp_cota_es_k(c, stm)) c->no = true; /* sin los suyos, los de quien lo pinta */
                else if (k != 0 && !bp_grupo_aislado(c->doc, c->arena, stm->u.stream.dict) && bp_grupo_funde(c->doc, c->arena, r, &c->funden, 0, NULL)) c->no = true;
                else bp_cota_mirar(c, r, true, hondo + 1);
            }
            if (f && f->type == BP_VAL_DICT && bp_val_is_name(bp_dict_get_resolved(c->doc, c->arena, f, "Subtype"), "Type3")) {
                const bp_val *r = bp_dict_get_resolved(c->doc, c->arena, f, "Resources");
                suya = true;
                if (!r) c->no = true;
                else bp_cota_mirar(c, r, true, hondo + 1);
            }
            if (num && suya) c->sabe[num] |= BP_COTA_TRAMA;
            trama |= suya;
        }
    }
    return trama;
}

static bp_cota_suma bp_cota_formulario(bp_cota *c, const bp_val *stm, const bp_val *res, bp_mat ctm, const double fuera[4], double muestras,
                                       bool trama, int hondo, double *area);

/* Un contenido: d, con los recursos res y la matriz m, en una superficie de caja. ko: es de un knockout; propios: los recursos son suyos. */
static bp_cota_suma bp_cota_contenido(bp_cota *c, const uint8_t *d, size_t n, const bp_val *res, bp_mat m, const double caja[4], double muestras,
                                      bool ko, bool propios, bool trama, int hondo) {
    bp_cota_suma s = {.trama = trama};
    const bp_val *const xobj = bp_dict_get_resolved(c->doc, c->arena, res, "XObject");
    const int base = c->n_estados;
    const uint8_t *p = d, *fin = d + n, *ini = d; /* ini: antes de los operandos */
    char op[32];
    int n_ops = 0;
    bp_inl_saldo saldo_inl = {0};
    while (!c->no) {
        if (n_ops == 0) ini = p;
        p = bp_her_saltar(p, fin, c->ops, &n_ops);
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &c->tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < BP_MAX_OPS) c->ops[n_ops++] = tok;
            continue;
        }
        switch (tok.op_code) {
        case BP_OP1('q'):
            if (c->n_estados == BP_COTA_ESTADOS) c->no = true;
            else c->estados[c->n_estados++] = m;
            break;
        case BP_OP1('Q'):
            if (c->n_estados > base) m = c->estados[--c->n_estados];
            break;
        case BP_OP2('c', 'm'): { /* bp_her_saltar no guarda los números */
            const uint8_t *q = ini, *hasta = p;
            for (n_ops = 0;;) {
                const bp_op_val t = bp_next_token_cr(&q, &hasta, NULL, &c->tb, op);
                if (t.kind == TOK_NONE || (t.kind == TOK_OP && t.op_code == BP_OP2('c', 'm'))) break;
                if (t.kind == TOK_OP) n_ops = 0;
                else if (n_ops < BP_MAX_OPS) c->ops[n_ops++] = t;
            }
            if (n_ops >= 6) {
                double v[6];
                for (int i = 0; i < 6; i++) v[i] = bp_op_num(c->ops, n_ops, n_ops - 6 + i, 0.0);
                m = bp_mat_mul((bp_mat){v[0], v[1], v[2], v[3], v[4], v[5]}, m);
            }
            break;
        }
        case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
            if (ko && trama) s.directas += 2.0;
            s.objetos += 2.0; /* con dos opacidades, el relleno y el trazo van uno detrás de otro */
            break;
        case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'):
            if (ko && trama) s.directas += 1.0;
            s.objetos += 1.0;
            break;
        case BP_OP2('T', 'r'):
            c->cambia_tr = true;
            break;
        case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
            /* Sin Tr solo hay una forma por objeto de texto. Con Tr podría rellenar y trazar. */
            if (ko && trama) s.directas += c->cambia_tr ? 2.0 : 1.0;
            s.objetos += 1.0;
            break;
        case BP_OP2('B', 'I'):
            bp_saltar_imagen_linea(c->doc, c->arena, res, &saldo_inl, &p, fin);
            if (ko && trama) s.directas += 1.0; /* estarcido */
            s.objetos += 1.0;
            s.caras += 1.0;
            break;
        case BP_OP2('s', 'h'):
            s.objetos += 1.0;
            s.caras += 1.0;
            break;
        case BP_OP2('D', 'o'): {
            const bp_val *x = n_ops >= 1 && c->ops[n_ops - 1].kind == TOK_NAME && xobj && xobj->type == BP_VAL_DICT
                ? bp_dict_get_resolved(c->doc, c->arena, xobj, bp_op_name(&c->tb, &c->ops[n_ops - 1])) : NULL;
            const bool hay = s.objetos > 0.0; /* algo que tapar */
            s.objetos += 1.0;
            if (!x || x->type != BP_VAL_STREAM) break;
            if (!bp_val_is_name(bp_dict_get_resolved(c->doc, c->arena, x->u.stream.dict, "Subtype"), "Form")) {
                if (ko && trama) s.directas += 1.0;
                s.caras += 1.0;
                break;
            }
            if (!propios) {
                c->no = true;
                break;
            }
            double suya = 0.0;
            const bp_cota_suma h = bp_cota_formulario(c, x, res, m, caja, muestras, trama, hondo + 1, &suya);
            s.grupos += h.grupos;
            s.formas += h.formas;
            s.de_tramas += h.de_tramas;
            s.caro += h.caro;
            s.bytes += h.bytes;
            s.trama |= h.trama;
            if (!ko || !hay || c->no || suya <= 0.0) break;
            const int num = x->u.stream.obj_num;
            if (num > 0 && num < c->n_sabe && (c->sabe[num] & BP_COTA_OPACO)) break;
            if (bp_ko_alfa_es_forma(c->doc, x)) {
                if (num > 0 && num < c->n_sabe) c->sabe[num] |= BP_COTA_OPACO;
                break;
            }
            s.formas += suya + h.grupos + h.caro; /* otra vez, sin opacidad: ya no se busca la forma de lo de dentro */
            s.bytes += h.bytes;
            break;
        }
        default: break;
        }
        n_ops = 0;
        bp_tok_buf_reset(&c->tb);
        if (s.grupos > BP_GRUPO_PINTURA_PAGINA || s.formas > BP_GRUPO_PINTURA_PAGINA || s.bytes > BP_COTA_PASADAS) c->no = true;
    }
    c->n_estados = base;
    return s;
}

/* El formulario stm, pintado con la matriz ctm en una superficie de caja fuera, con muestras por píxel. En *area, la suya. */
static bp_cota_suma bp_cota_formulario(bp_cota *c, const bp_val *stm, const bp_val *res, bp_mat ctm, const double fuera[4], double muestras,
                                       bool trama, int hondo, double *area) {
    bp_cota_suma s = {0};
    const bp_val *dic = stm->u.stream.dict;
    const int num = stm->u.stream.obj_num;
    if (hondo > BP_GRUPO_MAX_PROF || --c->formularios < 0 || num <= 0 || num >= c->n_sabe) c->no = true;
    for (int i = 1; i < hondo && !c->no; i++) c->no = c->pila[i] == num;
    if (c->no) return s;
    c->pila[hondo] = num;
    double caja[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    bp_form_bbox_screen_bounds(c->doc, c->arena, dic, ctm, 0, 0, &caja[0], &caja[1], &caja[2], &caja[3]);
    for (int k = 0; k < 2; k++) {
        caja[k] = fmax(caja[k], fuera[k]);
        caja[2 + k] = fmin(caja[2 + k], fuera[2 + k]);
    }
    if (!(caja[0] < caja[2] && caja[1] < caja[3])) return s; /* no se ve */
    const bp_val *suyos = bp_dict_get_resolved(c->doc, c->arena, dic, "Resources");
    const bool propios = suyos && suyos->type == BP_VAL_DICT, con_grupo = bp_grupo_dic(c->doc, c->arena, dic) != NULL;
    const bool ko = bp_cota_es_k(c, stm), aislado = bp_grupo_aislado(c->doc, c->arena, dic);
    if (!(c->sabe[num] & BP_COTA_LEIDO)) {
        c->sabe[num] |= BP_COTA_LEIDO;
        if (propios && bp_cota_mirar(c, suyos, false, hondo)) c->sabe[num] |= BP_COTA_SU_TRAMA;
        if (!aislado && (!propios || bp_grupo_funde(c->doc, c->arena, suyos, &c->funden, 0, NULL))) c->sabe[num] |= BP_COTA_FUNDE;
    }
    if (propios) trama = (c->sabe[num] & BP_COTA_SU_TRAMA) != 0;
    const bool grupo = ko || (c->sabe[num] & BP_COTA_FUNDE), dos = grupo && !ko; /* dos pasadas (bp_grupo_tramo) */
    size_t n = 0;
    uint8_t *d = c->no ? NULL : bp_decode_contenido(c->doc, c->arena, stm, &n);
    c->bytes += n + 64;
    if ((!d && stm->u.stream.data_len > 0) || c->bytes > BP_COTA_BYTES) c->no = true;
    if (c->no) {
        free(d);
        return s;
    }
    c->knockouts += ko;
    bp_mat fm = bp_mat_identity();
    bp_val *const mat = bp_dict_get_resolved(c->doc, c->arena, dic, "Matrix");
    if (mat) bp_read_matrix(c->doc, c->arena, mat, &fm);
    const double a = (caja[2] - caja[0]) * (caja[3] - caja[1]) / c->area * muestras, veces = dos ? 2.0 : 1.0;
    s = bp_cota_contenido(c, d, n, propios ? suyos : res, bp_mat_mul(fm, ctm), caja, grupo ? muestras : BP_COTA_TEXTURA, ko, propios, trama, hondo);
    free(d);
    s.caro = veces * (s.caro + a * (s.caras + (con_grupo ? 0.0 : s.objetos)));
    s.grupos = veces * (s.grupos + (grupo ? a : 0.0)) + (ko ? s.objetos * a / BP_KO_PARTE : 0.0);
    s.formas *= veces;
    s.de_tramas = veces * (s.de_tramas + a * s.directas);
    s.bytes = veces * (s.bytes + (double)n + 64.0);
    *area = a;
    return s;
}

static bool bp_cota_cabe(bp_cota *c, int pagina) {
    bp_page_resolved page;
    if (bp_resolve_page(c->doc, c->arena, pagina, &page) != 0 || !page.resources || page.resources->type != BP_VAL_DICT) return false;
    double caja[4];
    bp_caja_visible(&page, &caja[0], &caja[1], &caja[2], &caja[3]);
    const double w = caja[2] - caja[0], h = caja[3] - caja[1];
    if (!(w > 1e-9 && h > 1e-9 && w * h < 1e30)) return false;
    c->area = w * h;
    for (int k = 0; k < 4; k++) caja[k] += (k < 2 ? -1.0 : 1.0) * (k & 1 ? h : w) / 64.0; /* lo que cae justo en el borde, también */
    double grupos = 0.0, formas = 0.0, de_tramas = 0.0, bytes = 0.0;
    for (int k = 0; k < 2 && !c->no; k++) { /* la página y sus anotaciones */
        const bp_val *res = page.resources;
        size_t n = 0;
        uint8_t *const d = k ? bp_anot_preparar(c->doc, c->arena, &page, &res, &n) : bp_load_page_contents(c->doc, c->arena, page.page_dict, &n);
        if ((c->bytes += n) > BP_COTA_BYTES) c->no = true;
        if (d && !c->no) {
            const bool trama = bp_cota_mirar(c, res, false, 0);
            const bp_cota_suma s = bp_cota_contenido(c, d, n, res, bp_mat_identity(), caja, 1.0, false, true, trama, 0);
            bp_cota_pagina.tramas |= s.trama;
            grupos += s.grupos;
            formas += s.formas;
            de_tramas += s.de_tramas;
            bytes += s.bytes;
        }
        if (k == 0) free(d); /* las otras están en la arena */
    }
    /* Si falta sitio para repetir también las tramas directas, solo ellas se quedan con su alfa.
     * Retirar la cota de los grupos que sí caben haría que se cortaran antes en una ventana. */
    bp_cota_pagina.sin_directas = formas + de_tramas > BP_GRUPO_PINTURA_PAGINA;
    return !c->no && bytes <= BP_COTA_PASADAS && grupos <= BP_GRUPO_PINTURA_PAGINA && formas <= BP_GRUPO_PINTURA_PAGINA;
}

static bool bp_cota_formas(void) {
    if (bp_cota_pagina.formas || !bp_cota_pagina.doc) return bp_cota_pagina.formas > 0;
    bp_doc *const doc = bp_cota_pagina.doc;
    bp_cota_pagina.formas = -1;
    const unsigned faltas = bp_reserva_faltas();
    bp_cuenta propia = {.dec_pagina = bp_dec_para(doc, BP_COTA_GASTO), .dec_objstm = bp_dec_para(doc, BP_COTA_GASTO)};
    bp_cuenta *const fuera = bp_cuenta_abrir(&propia);
    const bool antes = bp_leer_propia(true);
    bp_arena t;
    bp_arena_init(&t, 16 * 1024);
    bp_cota c = {.doc = doc, .arena = &t, .n_sabe = doc->xref_cap > 0 ? doc->xref_cap : 0, .formularios = BP_COTA_FORMULARIOS,
                 .recursos = BP_COTA_RECURSOS, .funden = BP_COTA_RECURSOS};
    c.sabe = (uint8_t *)calloc((size_t)c.n_sabe + 1u, 1);
    c.ops = (bp_op_val *)malloc(BP_MAX_OPS * sizeof(*c.ops));
    c.estados = (bp_mat *)malloc(BP_COTA_ESTADOS * sizeof(*c.estados));
    bp_tok_buf_init(&c.tb);
    bool falta = !c.sabe || !c.ops || !c.estados;
    const bool cabe = !falta && bp_cota_cabe(&c, bp_cota_pagina.pagina) && !bp_dec_agotada(doc) && !bp_propia_falto();
    bp_tok_buf_free(&c.tb);
    free(c.sabe);
    free(c.ops);
    free(c.estados);
    falta |= t.falta || bp_reserva_faltas() != faltas;
    bp_arena_free(&t);
    bp_leer_propia(antes);
    bp_cuenta_abrir(fuera);
    bp_cuenta_pasar(&propia);
    if (falta) bp_pintura_dudosa(); /* con memoria podría ser que sí */
    bp_cota_pagina.caben = cabe && !falta && !propia.sin_pila && !propia.dudosa;
    if (bp_cota_pagina.caben && c.knockouts > 0) bp_cota_pagina.formas = 1;
    return bp_cota_pagina.formas > 0;
}
