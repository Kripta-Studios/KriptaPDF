/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que un Form XObject hereda del contenido que lo pinta (Kripta Studios; ISO 32000-1, 8.10.1: Do guarda el estado
 * gráfico, aplica /Matrix y /BBox y ejecuta el contenido, que empieza por tanto con el color, el trazo y el texto de quien
 * lo llama). Incluido por bp_render.c antes de bp_exec_cold_op;
 * bp_her_quien y bp_herencia se declaran delante de bp_render_form_xobject_ex.
 *
 * La opacidad, la fusión y la máscara suave se aplican al componer cada objeto de un formulario sencillo sin
 * /Group. La clave de cada textura distingue el ordinal de ese objeto. Los que pasan de BP_HER_CAPAS objetos o no son
 * sencillos (gs, texto, B, Do, imágenes, patrones) se pintan objeto a objeto (bp_form_por_objetos).
 *
 * Solo se hereda lo que el formulario usa sin haberlo puesto antes (bp_her_usa lee su contenido una vez por documento) y que
 * no vale lo mismo que al empezar una página. Si no queda nada, el formulario se dibuja y se guarda en la caché como
 * siempre; si queda algo, sus valores exactos son parte de la clave de su textura. */

enum {
    BP_HER_REL_CS = 1u << 0, BP_HER_REL = 1u << 1, BP_HER_TRZ_CS = 1u << 2, BP_HER_TRZ = 1u << 3,
    BP_HER_GROSOR = 1u << 4, BP_HER_REMATE = 1u << 5, BP_HER_UNION = 1u << 6, BP_HER_INGLETE = 1u << 7,
    BP_HER_GUIONES = 1u << 8, BP_HER_FUENTE = 1u << 9, BP_HER_TC = 1u << 10, BP_HER_TW = 1u << 11, BP_HER_TZ = 1u << 12,
    BP_HER_TL = 1u << 13, BP_HER_TS = 1u << 14, BP_HER_TR = 1u << 15,
    BP_HER_TODO = (1u << 16) - 1u,
    BP_HER_AIS = 1u << 16, /* solo en la clave: /AIS se hereda también al entrar en grupos (11.6.6) */
    BP_HER_TK = 1u << 17,  /* lo mismo con /TK false */
    BP_HER_NUM = 16 + 17 + BP_HER_CAPAS, /* primer bit del número en her_usa */
    BP_HER_MASCARA = (1u << (17 + BP_HER_CAPAS)) - 1u,
    BP_HER_TRAZO = BP_HER_TRZ | BP_HER_GROSOR | BP_HER_REMATE | BP_HER_UNION | BP_HER_INGLETE | BP_HER_GUIONES,
    /* un glifo Type3 puede rellenar y trazar */
    BP_HER_TEXTO = BP_HER_TRAZO | BP_HER_REL | BP_HER_FUENTE | BP_HER_TC | BP_HER_TW | BP_HER_TZ | BP_HER_TS | BP_HER_TR
};
/* Lo que se lee de un formulario para saber qué usa, los niveles que se bajan y lo que se lee en total, en trozos de 4 KB,
 * contando cada formulario de dentro tantas veces como se llama. Un formulario que no cabe en los dos topes se supone que lo
 * usa todo, él y no solo la parte que sobra. Así lo que se sabe de un formulario solo depende de él, y la página lo recibe
 * igual, y le cuesta igual, se haya leído ya o no. */
#define BP_HER_LEER (64u * 1024u)
enum { BP_HER_NIVELES = 8, BP_HER_LEER_TOTAL = 4095, BP_HER_NO_CABE = 15 };
typedef struct bp_her_visto { int num; unsigned usa; } bp_her_visto;
static _Thread_local bp_her_visto bp_her_vistos[BP_HER_VISTOS]; /* los que ya ha contado esta página */

static void bp_her_pagina_nueva(void) {
    memset(bp_her_vistos, 0, sizeof(bp_her_vistos));
    bp_her_leido = 0;
    bp_hc_pagina();
}

/* Una lectura en marcha. */
typedef struct bp_her_lectura {
    int coste;  /* trozos leídos */
    int alto;   /* niveles del último formulario leído */
    bool cabe;
} bp_her_lectura;

static unsigned bp_her_usa(bp_doc *doc, bp_arena *arena, const bp_val *stm, int nivel, bp_her_lectura *l);

/* Lo que usa el XObject `nombre` de los recursos res. */
static unsigned bp_her_usa_do(bp_doc *doc, bp_arena *arena, const bp_val *res, const char *nombre, int nivel,
                              bp_her_lectura *l) {
    const bp_val *xd = bp_dict_get_resolved(doc, arena, res, "XObject");
    const bp_val *x = xd && xd->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, xd, nombre) : NULL;
    if (!x || x->type != BP_VAL_STREAM) return 0;
    const bp_val *sub = bp_dict_get_resolved(doc, arena, x->u.stream.dict, "Subtype");
    if (bp_val_is_name(sub, "Form")) return bp_her_usa(doc, arena, x, nivel + 1, l) & BP_HER_TODO;
    return BP_HER_REL; /* una plantilla (/ImageMask) */
}

/* Pasa de largo lo que más abunda y no dice nada de la herencia, los números sencillos y los operadores de trayecto de una
 * letra, dejando *n_ops operandos como si los leyera bp_next_token_cr. */
static const uint8_t *bp_her_saltar(const uint8_t *p, const uint8_t *fin, bp_op_val *ops, int *n_ops) {
    for (;;) {
        while (p < fin && (bp_cc[*p] & BP_CC_WS)) p++;
        const uint8_t *q = p;
        if (q < fin && (bp_cc[*q] & BP_CC_NUM0)) {
            if (bp_cc[*q] & BP_CC_SIGN) q++;
            const uint8_t *a = q;
            while (q < fin && (bp_cc[*q] & BP_CC_DIGIT)) q++;
            ptrdiff_t cifras = q - a;
            if (q < fin && *q == '.') {
                a = ++q;
                while (q < fin && (bp_cc[*q] & BP_CC_DIGIT)) q++;
                cifras += q - a;
            }
            if (cifras == 0 || (q < fin && !(bp_cc[*q] & BP_CC_STOP))) return p;
            if (*n_ops < BP_MAX_OPS) ops[(*n_ops)++].kind = TOK_NUM;
        } else if (q < fin && (*q == 'c' || *q == 'l' || *q == 'm' || *q == 'h' || *q == 'v' || *q == 'y') &&
                   (q + 1 == fin || (bp_cc[q[1]] & BP_CC_STOP))) {
            q++;
            *n_ops = 0;
        } else {
            return p;
        }
        p = q;
    }
}

static unsigned bp_her_leer(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, int nivel,
                            bp_her_lectura *lec) {
    int alto = 0;
    /* Del bit menos significativo al más significativo, un cero por relleno o sombreado y un uno por
     * trazo, seguidos de un uno de fin. Solo si no cambia la transparencia y se ha leído todo. */
    bool uniforme = n <= BP_HER_LEER;
    unsigned trazos = 0, siguiente = 1;
    unsigned pila[BP_MAX_GSTATE], usa = 0, propio = 0; /* propio: lo que ya ha puesto el formulario */
    int tope = 0, hondos = 0, n_ops = 0; /* hondos: los q que no caben en pila */
    bp_inl_saldo saldo_inl = {0};
    bp_op_val ops[BP_MAX_OPS];
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    const uint8_t *p = d, *fin = d + (n < BP_HER_LEER ? n : BP_HER_LEER);
    char op[32];
    for (;;) {
        p = bp_her_saltar(p, fin, ops, &n_ops);
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < BP_MAX_OPS) ops[n_ops++] = tok;
            continue;
        }
        unsigned lee = 0, pone = 0;
        const size_t l = strlen(op);
        switch (l > 3 ? 0 : (uint32_t)(uint8_t)op[0] | (l > 1 ? (uint32_t)(uint8_t)op[1] << 8 : 0) |
                                (l > 2 ? (uint32_t)(uint8_t)op[2] << 16 : 0)) {
        case BP_OP2('g', 's'): uniforme = false; break;
        case BP_OP1('q'): if (tope + 1 < BP_MAX_GSTATE) pila[tope++] = propio; else hondos++; break;
        case BP_OP1('Q'): if (hondos > 0) hondos--; else if (tope > 0) propio = pila[--tope]; break;
        case BP_OP1('w'): pone = BP_HER_GROSOR; break;
        case BP_OP1('J'): pone = BP_HER_REMATE; break;
        case BP_OP1('j'): pone = BP_HER_UNION; break;
        case BP_OP1('M'): pone = BP_HER_INGLETE; break;
        case BP_OP1('d'): if (n_ops >= 2 && ops[n_ops - 2].kind == TOK_ARRAY) pone = BP_HER_GUIONES; break;
        case BP_OP1('g'): pone = BP_HER_REL_CS | BP_HER_REL; break;
        case BP_OP1('G'): pone = BP_HER_TRZ_CS | BP_HER_TRZ; break;
        case BP_OP2('r', 'g'): if (n_ops >= 3) pone = BP_HER_REL_CS | BP_HER_REL; break;
        case BP_OP2('R', 'G'): if (n_ops >= 3) pone = BP_HER_TRZ_CS | BP_HER_TRZ; break;
        case BP_OP1('k'): if (n_ops >= 4) pone = BP_HER_REL_CS | BP_HER_REL; break;
        case BP_OP1('K'): if (n_ops >= 4) pone = BP_HER_TRZ_CS | BP_HER_TRZ; break;
        case BP_OP2('c', 's'): if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) pone = BP_HER_REL_CS; break;
        case BP_OP2('C', 'S'): if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) pone = BP_HER_TRZ_CS; break;
        case BP_OP2('s', 'c'): case BP_OP3('s', 'c', 'n'):
            if (l == 3 && (n_ops < 1 || ops[n_ops - 1].kind != TOK_NUM)) uniforme = false;
            lee = BP_HER_REL_CS; if (n_ops >= 1) pone = BP_HER_REL; break;
        case BP_OP2('S', 'C'): case BP_OP3('S', 'C', 'N'):
            if (l == 3 && (n_ops < 1 || ops[n_ops - 1].kind != TOK_NUM)) uniforme = false;
            lee = BP_HER_TRZ_CS; if (n_ops >= 1) pone = BP_HER_TRZ; break;
        case BP_OP2('s', 'h'): siguiente <<= 1; break;
        case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): siguiente <<= 1; lee = BP_HER_REL; break;
        case BP_OP1('S'): case BP_OP1('s'): trazos |= siguiente; siguiente <<= 1; lee = BP_HER_TRAZO; break;
        case BP_OP1('B'): case BP_OP1('b'): case BP_OP2('B', '*'): case BP_OP2('b', '*'):
            uniforme = false; lee = BP_HER_REL | BP_HER_TRAZO; break;
        case BP_OP2('T', 'f'): if (n_ops >= 2 && ops[n_ops - 2].kind == TOK_NAME) pone = BP_HER_FUENTE; break;
        case BP_OP2('T', 'c'): pone = BP_HER_TC; break;
        case BP_OP2('T', 'w'): pone = BP_HER_TW; break;
        case BP_OP2('T', 'z'): pone = BP_HER_TZ; break;
        case BP_OP2('T', 'L'): case BP_OP2('T', 'D'): pone = BP_HER_TL; break;
        case BP_OP2('T', 's'): pone = BP_HER_TS; break;
        case BP_OP2('T', 'r'): pone = BP_HER_TR; break;
        case BP_OP2('T', '*'): lee = BP_HER_TL; break;
        case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): lee = BP_HER_TEXTO; break;
        case BP_OP1('\''): case BP_OP1('"'): lee = BP_HER_TEXTO | BP_HER_TL; break;
        case BP_OP2('B', 'I'): uniforme = false; lee = BP_HER_REL; bp_saltar_imagen_linea(doc, arena, res, &saldo_inl, &p, fin); break;
        case BP_OP2('D', 'o'):
            uniforme = false;
            if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME)
                lee = res ? bp_her_usa_do(doc, arena, res, bp_op_name(&tb, &ops[n_ops - 1]), nivel, lec) : BP_HER_TODO;
            if (lec->alto > alto) alto = lec->alto;
            break;
        default: break;
        }
        if ((lee & BP_HER_FUENTE) || siguiente > (1u << BP_HER_CAPAS)) uniforme = false;
        usa |= lee & ~propio;
        propio |= pone;
        if ((!uniforme && usa == BP_HER_TODO) || !lec->cabe) break;
        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    bp_tok_buf_free(&tb);
    if (n > BP_HER_LEER) usa |= BP_HER_TODO & ~(tope > 0 ? pila[0] & propio : propio); /* lo que no se ha leído */
    lec->alto = alto;
    return uniforme ? usa | ((trazos | siguiente) << 16) : usa;
}

/* Lo que usa el formulario stm sin haberlo puesto antes (de más, si no se puede saber). */
static unsigned bp_her_usa(bp_doc *doc, bp_arena *arena, const bp_val *stm, int nivel, bp_her_lectura *l) {
    const int num = stm->u.stream.obj_num;
    uint64_t *v = num > 0 && num < (1 << (64 - BP_HER_NUM)) ? &doc->her_usa[((uint32_t)num * 2654435769u) >> 20] : NULL;
    const uint64_t u = v ? __atomic_load_n(v, __ATOMIC_RELAXED) : 0;
    unsigned usa = BP_HER_TODO;
    if (u && u >> BP_HER_NUM == (uint64_t)num) {
        usa = (unsigned)(u >> 16) & BP_HER_MASCARA;
        l->alto = (int)(u >> 12 & 15);
        l->coste += (int)(u & 4095);
    } else if (nivel >= BP_HER_NIVELES) {
        l->cabe = false;
    } else if (stm->u.stream.data_len > BP_HER_LEER) {
        l->alto = 1;
        l->coste++;
    } else {
        const int antes = l->coste;
        const bp_val *res = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Resources");
        if (res && res->type != BP_VAL_DICT) res = NULL; /* los de quien lo llama, que no son siempre los mismos */
        size_t n = 0;
        uint8_t *d = bp_decode_stream(doc, arena, stm, &n);
        l->coste += 1 + (int)(n / 4096 < BP_HER_LEER_TOTAL ? n / 4096 : BP_HER_LEER_TOTAL);
        l->alto = 0;
        l->cabe = l->cabe && l->coste <= BP_HER_LEER_TOTAL;
        if (l->cabe) usa = d ? bp_her_leer(doc, arena, d, n, res, nivel, l) : 0;
        if (nivel == 0 && num > 0 && d) {
            bp_her_soltar();
            bp_her_abierto.doc = doc;
            bp_her_abierto.num = num;
            bp_her_abierto.d = d;
            bp_her_abierto.n = n;
        } else {
            free(d);
        }
        l->alto++;
        if (v && l->cabe && !bp_dec_dudar(doc))
            __atomic_store_n(v, (uint64_t)num << BP_HER_NUM | (uint64_t)usa << 16 | (uint64_t)l->alto << 12 | (uint64_t)(l->coste - antes),
                             __ATOMIC_RELAXED);
    }
    if (nivel + l->alto > BP_HER_NIVELES || l->coste > BP_HER_LEER_TOTAL) l->cabe = false;
    if (l->cabe) return usa;
    if (v && nivel == 0 && !(u && u >> BP_HER_NUM == (uint64_t)num) && !bp_dec_dudar(doc)) /* ni él ni quien lo incluya caben */
        __atomic_store_n(v, (uint64_t)num << BP_HER_NUM | (uint64_t)BP_HER_TODO << 16 | BP_HER_NO_CABE << 12, __ATOMIC_RELAXED);
    return BP_HER_TODO;
}

/* Lo que usa el formulario stm, que pinta la página. Pasado BP_HER_LEER_TOTAL entre todos, los demás lo usan todo. */
static unsigned bp_her_usa_pagina(bp_doc *doc, bp_arena *arena, const bp_val *stm) {
    const int num = stm->u.stream.obj_num;
    bp_her_visto *v = num > 0 ? &bp_her_vistos[((uint32_t)num * 2654435769u) >> 20] : NULL;
    if (v && v->num == num) return v->usa;
    if (bp_her_leido >= BP_HER_LEER_TOTAL) return BP_HER_TODO;
    bp_her_lectura l = {0, 0, true};
    const unsigned usa = bp_her_usa(doc, arena, stm, 0, &l);
    bp_her_leido += l.cabe ? l.coste : BP_HER_LEER_TOTAL / 4 + 1; /* uno que no cabe se lee una vez */
    if (v) *v = (bp_her_visto){num, usa};
    return usa;
}

/* Lo que en g no vale lo mismo que al empezar una página. */
static unsigned bp_her_distinto(const bp_gstate *g) {
    unsigned d = 0;
    if (g->fill_cs != BP_CS_GRAY) d |= BP_HER_REL_CS;
    if (g->stroke_cs != BP_CS_GRAY) d |= BP_HER_TRZ_CS;
    if (g->fill_rgb[0] != 0.0f || g->fill_rgb[1] != 0.0f || g->fill_rgb[2] != 0.0f || g->fill_cs == BP_CS_PATTERN) d |= BP_HER_REL;
    if (g->stroke_rgb[0] != 0.0f || g->stroke_rgb[1] != 0.0f || g->stroke_rgb[2] != 0.0f || g->stroke_cs == BP_CS_PATTERN) d |= BP_HER_TRZ;
    if (g->line_width != 1.0) d |= BP_HER_GROSOR;
    if (g->line_cap != 0) d |= BP_HER_REMATE;
    if (g->line_join != 0) d |= BP_HER_UNION;
    if (g->miter_limit != 10.0) d |= BP_HER_INGLETE;
    if (g->dash_len > 0) d |= BP_HER_GUIONES;
    if (g->font_res_dict || g->t3_font || g->font_size != 0.0) d |= BP_HER_FUENTE;
    if (g->char_space != 0.0) d |= BP_HER_TC;
    if (g->word_space != 0.0) d |= BP_HER_TW;
    if (g->h_scale != 100.0) d |= BP_HER_TZ;
    if (g->leading != 0.0) d |= BP_HER_TL;
    if (g->text_rise != 0.0) d |= BP_HER_TS;
    if (g->render_mode != 0) d |= BP_HER_TR;
    return d;
}

static void bp_her_clave(bp_herencia *h, const void *p, size_t n) {
    if (h->n + (int)n > BP_HER_CLAVE) {
        h->guardable = false;
        return;
    }
    memcpy(h->clave + h->n, p, n);
    h->n += (int)n;
}

/* Lo que nombra `nombre` en la categoría de los recursos res, para la clave: el objeto al que apunta. */
static void bp_her_clave_recurso(bp_herencia *h, bp_doc *doc, bp_arena *arena, const bp_val *res, const char *categoria,
                                 const char *nombre) {
    const bp_val *c = res && res->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, res, categoria) : NULL;
    const bp_val *v = c && c->type == BP_VAL_DICT ? bp_dict_get(c, nombre) : NULL;
    if (!v || v->type != BP_VAL_REF) h->guardable = false;
    else bp_her_clave(h, &v->u.ref.num, sizeof(v->u.ref.num));
}

#define BP_HER_COPIA(campo) do { memcpy(&h->gs.campo, &g->campo, sizeof(g->campo)); bp_her_clave(h, &g->campo, sizeof(g->campo)); } while (0)

/* Lo que hereda de q el formulario stm, colocado con form_ctm, en *h; NULL si nada, o si q es NULL. */
static const bp_herencia *bp_heredar(bp_doc *doc, bp_arena *arena, const bp_val *stm, bp_mat form_ctm,
                                     const bp_her_quien *q, bp_herencia *h) {
    if (!q) return NULL;
    const bp_gstate *g = q->gs;
    unsigned e = bp_her_distinto(g);
    bool algo = e || g->alfa_forma || g->tk_no || g->sin_color;
    if (algo && !bp_her_agotado()) {
        if (e) e &= bp_her_usa_pagina(doc, arena, stm);
        if (g->alfa_forma) e |= BP_HER_AIS;
        if (g->tk_no) e |= BP_HER_TK;
        algo = e || g->sin_color;
    }
    if (algo && !bp_her_queda()) {
        e = 0;
        algo = false;
    }
    if (!algo && !q->capa) return NULL;
    bp_gstate_init_default(&h->gs, bp_mat_identity());
    h->gs.alfa_forma = g->alfa_forma;
    h->gs.tk_no = g->tk_no;
    h->patron = h->patron_trz = bp_mat_identity();
    h->n = 0;
    h->gs.sin_color = g->sin_color;
    h->guardable = !g->sin_color;
    h->capa = q->capa;
    h->otros = NULL;
    h->cobrar = e != 0;
    const unsigned clave[2] = {e, (unsigned)h->capa};
    bp_her_clave(h, clave, sizeof(clave));
    if (q->capa < 0) {
        BP_HER_COPIA(fill_alpha);
        BP_HER_COPIA(stroke_alpha);
        BP_HER_COPIA(bm);
    }
    const bool patron = (e & (BP_HER_REL | BP_HER_REL_CS)) && g->fill_cs == BP_CS_PATTERN;
    if (patron) {
        bp_mat inv;
        if (!bp_mat_invert(form_ctm, &inv)) return NULL;
        h->patron = bp_mat_mul(g->pat_res ? g->pat_ctm : q->base_ctm, inv);
        h->gs.pat_res = g->pat_res ? g->pat_res : q->resources;
        h->gs.fill_cs = BP_CS_PATTERN;
        h->gs.fill_cs_obj = g->fill_cs_obj;
        memcpy(h->gs.fill_pat_name, g->fill_pat_name, sizeof(h->gs.fill_pat_name));
        BP_HER_COPIA(fill_rgb);
        bp_her_clave(h, &h->patron, sizeof(h->patron));
        if (g->fill_cs_obj) h->guardable = false;
        if (g->fill_pat_name[0]) bp_her_clave_recurso(h, doc, arena, h->gs.pat_res, "Pattern", g->fill_pat_name);
    } else {
        if (e & BP_HER_REL_CS) {
            h->gs.fill_cs_obj = g->fill_cs_obj;
            if (g->fill_cs_obj) h->guardable = false;
            BP_HER_COPIA(fill_cs);
        }
        if (e & BP_HER_REL) BP_HER_COPIA(fill_rgb);
    }
    if ((e & (BP_HER_TRZ | BP_HER_TRZ_CS)) && g->stroke_cs == BP_CS_PATTERN) {
        bp_mat inv;
        if (!bp_mat_invert(form_ctm, &inv)) return NULL;
        h->patron_trz = bp_mat_mul(g->trz_res ? g->trz_ctm : q->base_ctm, inv);
        h->gs.trz_res = g->trz_res ? g->trz_res : q->resources;
        h->gs.stroke_cs = BP_CS_PATTERN;
        h->gs.stroke_cs_obj = g->stroke_cs_obj;
        memcpy(h->gs.stroke_pat_name, g->stroke_pat_name, sizeof(h->gs.stroke_pat_name));
        BP_HER_COPIA(stroke_rgb);
        bp_her_clave(h, &h->patron_trz, sizeof(h->patron_trz));
        if (g->stroke_cs_obj) h->guardable = false;
        if (g->stroke_pat_name[0]) bp_her_clave_recurso(h, doc, arena, h->gs.trz_res, "Pattern", g->stroke_pat_name);
    } else {
        if (e & BP_HER_TRZ_CS) {
            h->gs.stroke_cs_obj = g->stroke_cs_obj;
            if (g->stroke_cs_obj) h->guardable = false;
            BP_HER_COPIA(stroke_cs);
        }
        if (e & BP_HER_TRZ) BP_HER_COPIA(stroke_rgb);
    }
    if (e & BP_HER_GROSOR) BP_HER_COPIA(line_width);
    if (e & BP_HER_REMATE) BP_HER_COPIA(line_cap);
    if (e & BP_HER_UNION) BP_HER_COPIA(line_join);
    if (e & BP_HER_INGLETE) BP_HER_COPIA(miter_limit);
    if (e & BP_HER_GUIONES) {
        BP_HER_COPIA(dash_len);
        BP_HER_COPIA(dash_phase);
        memcpy(h->gs.dash_arr, g->dash_arr, sizeof(h->gs.dash_arr));
        h->gs.dash_largo = g->dash_largo;
        if (g->dash_largo) h->guardable = false; /* no cabe en la clave */
        else bp_her_clave(h, g->dash_arr, (size_t)g->dash_len * sizeof(g->dash_arr[0]));
    }
    if (e & BP_HER_FUENTE) {
        memcpy(h->gs.font_name, g->font_name, sizeof(h->gs.font_name));
        h->gs.font_res_dict = g->font_res_dict;
        h->gs.t3_font = g->t3_font;
        h->gs.t3_res = g->t3_res;
        BP_HER_COPIA(font_size);
        bp_her_clave_recurso(h, doc, arena, g->font_res_dict, "Font", g->font_name);
        if (g->t3_font) h->guardable = false; /* sin /Resources propios, depende de los de la página */
    }
    if (e & BP_HER_TC) BP_HER_COPIA(char_space);
    if (e & BP_HER_TW) BP_HER_COPIA(word_space);
    if (e & BP_HER_TZ) BP_HER_COPIA(h_scale);
    if (e & BP_HER_TL) BP_HER_COPIA(leading);
    if (e & BP_HER_TS) BP_HER_COPIA(text_rise);
    if (e & BP_HER_TR) BP_HER_COPIA(render_mode);
    return h;
}
#undef BP_HER_COPIA

/* El estado con que empieza el intérprete de profundidad depth cuyo espacio va a la superficie con base_ctm. */
static void bp_her_empezar(bp_gstate *gs, const bp_herencia *h, bp_mat base_ctm, int depth) {
    *gs = h->gs;
    gs->ctm = base_ctm;
    if (gs->pat_res) gs->pat_ctm = bp_mat_mul(h->patron, base_ctm);
    if (gs->trz_res) gs->trz_ctm = bp_mat_mul(h->patron_trz, base_ctm);
    if (gs->t3_font) gs->t3_depth = depth;
}
