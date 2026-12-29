/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fundir antes de promediar, sin dibujar más fino (Kripta Studios; ISO 32000-1, 11.3 y 11.4). Lo incluye kripta_formulario_franjas.inc.
 *
 * Un formulario se dibuja en una textura, y al colocarlo se lee su media en cada punto. Si por debajo de un téxel aún hay detalle, con
 * |a − b| (Difference, y Darken y Lighten, que son (a + b ∓ |a − b|) / 2) la media de lo fundido no es lo fundido de las medias. Más
 * resolución no lo arregla cuando los formularios se anidan: siempre quedan niveles por debajo. Aquí cada téxel guarda también cuánto varía:
 *
 *   P = E[a·c]   A = E[a]   Q = E[a·c²]   AA = E[a²]          (c el color de cada canal; a, el alfa)
 *
 * De A y AA salen la parte cubierta, A² / AA, y la opacidad de lo que cubre, AA / A: un borde y una tinta translúcida tienen
 * la misma media y funden distinto. De P y Q, la media y la varianza del color donde lo hay. Al componer se separan las tres
 * partes de 11.3.6 (solo el fondo, solo la fuente, los dos), con lo cubierto y el color de fondo y fuente independientes por
 * debajo del téxel, y la fusión se cambia por su valor esperado, el de una normal en |a − b|. Sin varianza ni bordes, todas las
 * cuentas son las de siempre. Los modos separables que son sumas y productos salen exactos. En Luminosity y Color se
 * aproximan el recorte a [0, 1] y la varianza: no se guarda cuánto van juntos los tres canales.
 *
 * El grupo se lee entero antes de dibujar nada (bp_mom_leer): cada formulario una vez, con sus copias. Con eso y su escala se hace un plan
 * (bp_mom_planear): las muestras por píxel, qué texturas, qué trabajo y cuánta memoria a la vez. Si no cabe, o el grupo es otro, se dibuja
 * como siempre. El plan y la prueba son del grupo entero, esté donde esté en la página: después se coloca (bp_mom_situar). Nada de eso mira
 * la ventana, los hilos, lo guardado ni lo gastado al dibujar, solo el documento, lo que mide la página y los grupos que coloca: o van así todos o ninguno (bp_mom_ver). Todo lo que
 * se lee para decidir y para dibujar las hojas se lee en frío (bp_mom_abrir), y lo que no se haya podido leer es un no. */

#define BP_MOM_SOBRE_MAX 8       /* hasta cuántas muestras por píxel y eje, */
#define BP_MOM_ANCHO 4608.0      /* y hasta cuántas a lo ancho del grupo; si no cabe, con menos, hasta la mitad, y si tampoco, como siempre */
#define BP_MOM_TRABAJO (160.0 * 1024.0 * 1024.0) /* de un grupo, en puntos compuestos o dibujados */
#define BP_MOM_TRABAJO_PAGINA (192.0 * 1024.0 * 1024.0) /* de una página, como mucho; y según lo que mida, */
#define BP_MOM_TRABAJO_PIXEL 320.0                      /* tantos por píxel, como si fuera cuadrada, */
#define BP_MOM_TRABAJO_POCO (32.0 * 1024.0 * 1024.0)    /* y siempre hasta aquí */
#define BP_MOM_BYTES (168.0 * 1024.0 * 1024.0) /* las texturas que hay a la vez y lo que se dibuja: caben diez de 512 × 512 con una hoja a medias */
#define BP_MOM_HOLGURA 1.2       /* los texels por muestra, como poco (bp_mom_lado) */
#define BP_MOM_TOPE 2048         /* el lado mayor */
#define BP_MOM_LADO 256          /* el lado menor de una textura: las de los niveles hondos cuestan poco y las usan todos */
#define BP_MOM_ESTRECHA 16       /* y el del lado corto de las alargadas */
#define BP_MOM_DENTRO 2          /* los niveles que se componen sin textura, sobre las muestras del grupo */
#define BP_MOM_NUEVE 2.4         /* hasta cuántos se leen 3 × 3 texels; con más, los del nivel siguiente */
#define BP_MOM_TOMAS 1.2         /* con más texels por muestra, cuatro tomas */
#define BP_MOM_FINO 4            /* hasta cuántas muestras por texel y eje se dibujan las hojas */
#define BP_MOM_FINO_LADO 1024
#define BP_MOM_REDUCCIONES 10    /* niveles de reducción, en las de lado hasta BP_MOM_PIRAMIDE */
#define BP_MOM_PIRAMIDE 512
#define BP_MOM_ZONAS 8           /* al probar si vale, en cada formulario: zonas por eje, */
#define BP_MOM_PARCHES 4         /* parches del tamaño de un punto en cada una, */
#define BP_MOM_PUNTOS 32         /* puntos en cada parche; */
#define BP_MOM_PARCHES_BIEN 32   /* y donde parece que no, otra vez con más */
#define BP_MOM_PUNTOS_BIEN 64
#define BP_MOM_SOLAPES 48       /* solapes pequeños que además se miran aparte, */
#define BP_MOM_NIVELES 3         /* de lo que hay hasta tantos niveles más abajo */
#define BP_MOM_PASOS (24.0 * 1024.0 * 1024.0) /* y copias que se miran entre todos los puntos, como mucho: cuestan como un punto que se compone, */
#define BP_MOM_PARTE 0.25        /* según lo que cueste dibujarlo, */
#define BP_MOM_PASOS_POCO (8.0 * 1024.0 * 1024.0) /* y siempre hasta aquí; */
#define BP_MOM_TRAMO 4096        /* cada hilo los toma así del total */
#define BP_MOM_FILAS 16
#define BP_MOM_TROZO 64
#define BP_MOM_TAREAS 16
#define BP_MOM_GASTO (2 * 1024 * 1024) /* lo que puede descomprimir una hoja cada vez que se dibuja */
#define BP_MOM_VISTOS 64         /* los grupos de una página que se miran, contando aparte cada escala (bp_mom_pagina.libro) */
#define BP_MOM_ESCRITO (512.0 * 1024) /* lo que ocupa el contenido de una página que se mira, como esté escrito, */
#define BP_MOM_TROZOS 1024       /* y en cuántos flujos */
#define BP_MOM_SITIOS 65536      /* y las veces que coloca formularios */
#define BP_MOM_ALTURA (BP_MOM_DENTRO + 2) /* con menos niveles que fundan, todo lo que funde va sobre las muestras: basta con ellas */
#define BP_MOM_JUNTAS 256        /* las copias que coloca un formulario, como mucho */
enum { BP_MOM_COPIAS = 1024, BP_MOM_OPS = 4096, BP_MOM_TEXTURAS = 96, BP_MOM_CRUCES = 512 };

typedef float bp_mv4 __attribute__((vector_size(16)));

/* Un formulario del grupo y lo que coloca, en su espacio. */
typedef struct bp_mom_nodo {
    int num, desde, n;  /* sus copias; n = 0: una hoja, que dibuja el intérprete */
    int altura;         /* niveles, contándolo */
    double caja[4];
    const bp_val *res;
    uint8_t *datos;
    size_t bytes;
    double parche[4]; /* si coloca algo: lo que ocupa en su espacio un punto de donde se compone, el mayor */
} bp_mom_nodo;
typedef struct bp_mom_copia {
    int nodo, objeto;   /* objeto: solo ese, que lleva él la opacidad y la fusión (11.6.6), o −1 */
    bp_mat m;
    float alfa;
    bp_blend_mode bm;
    int mascara;        /* el nodo de su máscara suave, o −1 */
    bp_mat mm;
} bp_mom_copia;

/* El plan. Una composición, en los puntos de donde se compone: las muestras de la página o los texels de otra textura. */
typedef struct bp_mom_op {
    bp_mat inv;         /* de esos puntos a [0, 1] × [0, 1] de su textura */
    int x0, y0, x1, y1;
    int tex;            /* −1: sin textura, sus composiciones son las n desde `desde` */
    int desde, n;
    bp_recorte recorte; /* entonces, la /BBox */
    int lum;            /* la textura de su máscara, o −1 */
    bp_mat lum_inv;
    float alfa;
    bp_blend_mode bm;
} bp_mom_op;
typedef struct bp_mom_tex {
    int nodo, objeto, w, h, desde, n, usos, quedan, fino, niveles;
    size_t bytes;
    uint16_t *t[BP_MOM_REDUCCIONES]; /* 8 canales: P (3), A, Q (3), AA; t[0] es el bloque entero */
} bp_mom_tex;
typedef struct bp_mom {
    bp_arena arena;     /* los diccionarios de los nodos */
    int nn, nc, no, nt, ntex, s;
    bp_mom_nodo nodos[BP_FJ_OBJETOS];
    bp_mom_copia copias[BP_MOM_COPIAS];
    bp_mom_op ops[BP_MOM_OPS];
    bp_mom_tex tex[BP_MOM_TEXTURAS];
    int orden[BP_MOM_TEXTURAS]; /* cada una, detrás de las que coloca */
    double trabajo, bytes, probar, pasos; /* probar: lo que puede costar ver si vale (bp_mom_vale), que se paga entero valga o no; pasos, en copias */
    bp_mat matriz, total; /* la /Matrix del grupo, y de él a los píxeles de la página */
} bp_mom;

static void bp_mom_liberar(bp_mom *M) {
    if (!M) return;
    for (int i = 0; i < M->nn; i++) free(M->nodos[i].datos);
    bp_arena_free(&M->arena);
    free(M);
}

static void bp_mom_olvidar(void) {
    bp_mom_liberar(bp_mom_pagina.toca);
    bp_mom_pagina.toca = NULL;
    bp_mom_pagina.num = 0;
}
/* Otra vez el contenido de la página, desde el principio. Lo decidido vale para todas. */
static void bp_mom_empezar(void) {
    bp_mom_olvidar();
    if (!bp_mom_pagina.sigue) bp_mom_pagina.van = 0;
}
static void bp_mom_seguir(bool si) { bp_mom_pagina.sigue = si; }
static void bp_mom_pagina_nueva(void) {
    free(bp_mom_pagina.orden);
    bp_mom_pagina.orden = NULL;
    bp_mom_pagina.n = bp_mom_pagina.no = bp_mom_pagina.son = 0;
    bp_mom_pagina.sigue = false;
    bp_mom_empezar();
}

/* La página entera empieza con pagina, sea lo que sea lo que se dibuja. */
static void bp_mom_desde(bp_mat pagina) { bp_mom_pagina.entera = pagina; }

/* ---- El grupo, leído ---- */

/* Una lectura en frío: con cuenta y arena suyas y sin lo que el documento recuerda. Lo que salga solo depende del fichero. */
typedef struct bp_mom_frio {
    bp_arena arena;
    bp_cuenta propia, *fuera;
    unsigned faltas;
    bool antes;
} bp_mom_frio;
static void bp_mom_abrir(bp_doc *doc, bp_mom_frio *f, int64_t gasto) {
    f->faltas = bp_reserva_faltas();
    f->propia = (bp_cuenta){.dec_pagina = bp_dec_para(doc, gasto), .dec_objstm = bp_dec_para(doc, gasto), .pagina = bp_cuenta_de(doc)->pagina};
    f->fuera = bp_cuenta_abrir(&f->propia);
    f->antes = bp_leer_propia(true);
    bp_arena_init(&f->arena, 4096);
}
/* ¿Se ha leído todo? Si no ha sido por memoria, siempre dirá lo mismo. */
static bool bp_mom_cerrar(bp_doc *doc, bp_mom_frio *f) {
    const bool cabe = !bp_dec_agotada(doc) && !bp_propia_falto();
    bp_leer_propia(f->antes);
    bp_cuenta_abrir(f->fuera);
    bp_cuenta_pasar(&f->propia);
    const bool falta = f->arena.falta || bp_reserva_faltas() != f->faltas || f->propia.sin_pila || f->propia.dudosa;
    if (falta) bp_pintura_dudosa();
    bp_arena_free(&f->arena);
    return cabe && !falta;
}

/* Sin leer nada: ¿puede ser de estos? Con sus recursos escritos en él y sin fusiones, no. */
static bool bp_mom_quiza(const bp_val *stm) {
    const bp_val *res = stm->type == BP_VAL_STREAM && stm->u.stream.obj_num > 0 ? bp_dict_get(stm->u.stream.dict, "Resources") : NULL;
    return res && stm->u.stream.data_len <= 4096u && (res->type != BP_VAL_DICT || bp_dict_get(res, "ExtGState"));
}

/* ¿Puede ser de estos el formulario num? Solo q, Q, cm, gs y Do, dos Do al menos, y recursos con fusiones. No toca nada de la página: lo que no
 * se compone así sale como si no se hubiera preguntado. */
static bool bp_mom_puede(bp_doc *doc, int num) {
    bp_mom_frio f;
    bp_mom_abrir(doc, &f, BP_FJ_GASTO);
    bp_val ref = {.type = BP_VAL_REF, .u.ref = {num, 0}};
    const bp_val *x = bp_resolve(doc, &f.arena, &ref);
    size_t n = 0;
    uint8_t *datos = x && bp_mom_quiza(x) ? bp_decode_breve(doc, &f.arena, x, BP_FJ_LEER, &n) : NULL;
    const uint8_t *p = datos, *fin = datos ? datos + n : NULL;
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    char op[32];
    int colocan = 0;
    bool si = datos != NULL;
    while (si) {
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) continue;
        colocan += strcmp(op, "Do") == 0;
        si = strcmp(op, "q") == 0 || strcmp(op, "Q") == 0 || strcmp(op, "cm") == 0 || strcmp(op, "gs") == 0 || strcmp(op, "Do") == 0;
        bp_tok_buf_reset(&tb);
    }
    bp_tok_buf_free(&tb);
    free(datos);
    si = si && colocan >= 2 && bp_fj_fusiona(doc, &f.arena, bp_dict_get_resolved(doc, &f.arena, x->u.stream.dict, "Resources"));
    const bool cabe = bp_mom_cerrar(doc, &f);
    return si && cabe;
}

/* Un /BM: 0, su media es la fusión de las medias; 1, necesita la varianza; 2, no se sabe componer así. */
static uint8_t bp_mom_modo(const bp_val *bm) {
    static const char *const modos[] = {"Difference", "Darken", "Lighten", "Normal", "Compatible", "Multiply", "Screen", "Exclusion",
                                        "Luminosity", "Color"};
    for (size_t k = 0; k < sizeof(modos) / sizeof(modos[0]); k++) {
        if (bp_val_is_name(bm, modos[k])) return k < 3;
    }
    return 2;
}

/* El nodo del formulario num; −1 si no caben más. */
static int bp_mom_nodo_de(bp_mom *M, int num) {
    for (int i = 0; i < M->nn; i++) {
        if (M->nodos[i].num == num) return i;
    }
    if (num <= 0 || M->nn == BP_FJ_OBJETOS) return -1;
    M->nodos[M->nn] = (bp_mom_nodo){.num = num};
    return M->nn++;
}

/* Lo que coloca `nombre` (un Do o la /G de una máscara), con su /Matrix y con m. −1: no es un formulario que valga. */
static int bp_mom_colocar(bp_doc *doc, bp_mom *M, const bp_val *x, bp_mat m, bp_mat *sale) {
    if (!x || x->type != BP_VAL_STREAM || bp_dict_get(x->u.stream.dict, "OC")) return -1;
    bp_val *v = bp_dict_get_resolved(doc, &M->arena, x->u.stream.dict, "Matrix");
    bp_mat suya = bp_mat_identity();
    if (v) bp_read_matrix(doc, &M->arena, v, &suya);
    *sale = bp_mat_mul(suya, m);
    return bp_mom_nodo_de(M, x->u.stream.obj_num);
}

typedef struct bp_mom_estado {
    bp_mat m, mm;
    float ca, CA;
    bp_blend_mode bm;
    int mascara;
} bp_mom_estado;

/* Un gs. false: pone algo que aquí no se sabe componer. Las claves ya las ha mirado bp_fj_ficha_recurso. */
static bool bp_mom_gs(bp_doc *doc, bp_mom *M, const bp_val *g, bp_mom_estado *e) {
    bp_arena *a = &M->arena;
    const bp_val *v = bp_dict_get_resolved(doc, a, g, "ca");
    if (v) e->ca = bp_clampf((float)bp_val_num(v, 1.0), 0.0f, 1.0f);
    if ((v = bp_dict_get_resolved(doc, a, g, "CA"))) e->CA = bp_clampf((float)bp_val_num(v, 1.0), 0.0f, 1.0f);
    if ((v = bp_dict_get_resolved(doc, a, g, "BM"))) {
        if (bp_mom_modo(v) > 1) return false;
        e->bm = bp_parse_blend_mode(v);
    }
    if (!(v = bp_dict_get_resolved(doc, a, g, "SMask"))) return true;
    e->mascara = -1;
    if (v->type != BP_VAL_DICT) return bp_val_is_name(v, "None");
    const bp_val *tr = bp_dict_get_resolved(doc, a, v, "TR");
    if (!bp_val_is_name(bp_dict_get_resolved(doc, a, v, "S"), "Luminosity") || bp_dict_get(v, "BC") || (tr && !bp_val_is_name(tr, "Identity"))) return false;
    e->mascara = bp_mom_colocar(doc, M, bp_dict_get_resolved(doc, a, v, "G"), e->m, &e->mm);
    return e->mascara >= 0;
}

/* Las copias que coloca el nodo i, que solo tiene q, Q, cm, gs y Do. *difieren: alguna fusión necesita la varianza. */
static bool bp_mom_leer_copias(bp_doc *doc, bp_mom *M, int i, bool *difieren) {
    const bp_val *res = M->nodos[i].res;
    const bp_val *xd = bp_dict_get_resolved(doc, &M->arena, res, "XObject"), *gd = bp_dict_get_resolved(doc, &M->arena, res, "ExtGState");
    bp_mom_estado pila[64], e = {bp_mat_identity(), bp_mat_identity(), 1.0f, 1.0f, BP_BM_NORMAL, -1};
    bp_op_val ops[BP_MAX_OPS];
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    const uint8_t *p = M->nodos[i].datos, *fin = p + M->nodos[i].bytes;
    char op[32];
    int n_ops = 0, hondo = 0;
    bool si = true;
    M->nodos[i].desde = M->nc;
    while (si) {
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            si = n_ops < BP_MAX_OPS;
            if (si) ops[n_ops++] = tok;
            continue;
        }
        const char *nombre = n_ops == 1 && ops[0].kind == TOK_NAME ? bp_op_name(&tb, &ops[0]) : NULL;
        if (strcmp(op, "q") == 0) {
            if ((si = hondo < 64)) pila[hondo++] = e;
        } else if (strcmp(op, "Q") == 0) {
            if (hondo > 0) e = pila[--hondo];
        } else if (strcmp(op, "cm") == 0) {
            double v[6];
            si = n_ops == 6;
            for (int k = 0; si && k < 6; k++) {
                si = ops[k].kind == TOK_NUM && bp_finito(ops[k].u.num);
                v[k] = ops[k].u.num;
            }
            if (si) e.m = bp_mat_mul((bp_mat){v[0], v[1], v[2], v[3], v[4], v[5]}, e.m);
            si = si && bp_mat_razonable(e.m, 1e12);
        } else if (strcmp(op, "gs") == 0) {
            const bp_val *g = nombre && gd && gd->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, &M->arena, gd, nombre) : NULL;
            si = g && g->type == BP_VAL_DICT && bp_mom_gs(doc, M, g, &e);
        } else if (strcmp(op, "Do") == 0) {
            bp_mom_copia c = {.objeto = -1, .alfa = e.ca, .bm = e.bm, .mascara = e.mascara, .mm = e.mm};
            const bp_val *x = nombre && xd && xd->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, &M->arena, xd, nombre) : NULL;
            c.nodo = bp_mom_colocar(doc, M, x, e.m, &c.m);
            const bp_fj_ficha *f = c.nodo >= 0 ? bp_fj_ficha_de(doc, M->nodos[c.nodo].num) : NULL;
            si = f != NULL;
            if (!si) break;
            if (e.bm == BP_BM_DIFFERENCE || e.bm == BP_BM_DARKEN || e.bm == BP_BM_LIGHTEN) *difieren = true;
            if (bp_dict_get(x->u.stream.dict, "Group") || (e.ca == 1.0f && e.CA == 1.0f && e.bm == BP_BM_NORMAL && e.mascara < 0)) {
                if ((si = M->nc < BP_MOM_COPIAS)) M->copias[M->nc++] = c;
            } else { /* cada objeto se funde por su cuenta (11.6.6) */
                unsigned objetos = f->usa >> 16;
                for (si = objetos > 1u; si && objetos > 1u; objetos >>= 1) {
                    c.objeto++;
                    c.alfa = objetos & 1u ? e.CA : e.ca;
                    if ((si = M->nc < BP_MOM_COPIAS)) M->copias[M->nc++] = c;
                }
            }
        } else {
            si = false;
        }
        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    bp_tok_buf_free(&tb);
    M->nodos[i].n = M->nc - M->nodos[i].desde;
    return si && M->nodos[i].n > 0;
}

static bool bp_mom_leer_nodo(bp_doc *doc, bp_mom *M, int i, bool *difieren) {
    bp_mom_nodo *q = &M->nodos[i];
    const bp_fj_ficha *f = bp_fj_ficha_de(doc, q->num);
    bp_val ref = {.type = BP_VAL_REF, .u.ref = {q->num, 0}};
    const bp_val *x = bp_resolve(doc, &M->arena, &ref);
    if (!f || !f->sencillo || !x || x->type != BP_VAL_STREAM) return false;
    const bp_val *dic = x->u.stream.dict;
    bp_val *b = bp_dict_get_resolved(doc, &M->arena, dic, "BBox");
    double c[4] = {0.0, 0.0, 0.0, 0.0};
    if (b) bp_read_rect(doc, &M->arena, b, c);
    q->caja[0] = fmin(c[0], c[2]), q->caja[1] = fmin(c[1], c[3]);
    q->caja[2] = fmax(c[0], c[2]), q->caja[3] = fmax(c[1], c[3]);
    if (!(q->caja[2] - q->caja[0] > 1e-6 && q->caja[3] - q->caja[1] > 1e-6 && fabs(c[0]) + fabs(c[1]) + fabs(c[2]) + fabs(c[3]) < 1e9)) return false;
    q->res = bp_dict_get_resolved(doc, &M->arena, dic, "Resources");
    if (i == 0) {
        bp_val *v = bp_dict_get_resolved(doc, &M->arena, dic, "Matrix");
        M->matriz = bp_mat_identity();
        if (v) bp_read_matrix(doc, &M->arena, v, &M->matriz);
        if (!bp_fj_fusiona(doc, &M->arena, q->res)) return false;
    }
    q->datos = bp_decode_breve(doc, &M->arena, x, BP_FJ_LEER, &q->bytes);
    if (!q->datos || (!q->res && memchr(q->datos, '/', q->bytes))) return false; /* los recursos serían los de quien lo coloca */
    bool coloca = false;
    for (int k = 0; k < f->n; k++) coloca = coloca || f->hijos[k] > 0;
    return coloca ? bp_mom_leer_copias(doc, M, i, difieren) : !f->mascaras;
}

static bool bp_mom_de_dos(bp_blend_mode bm) { return bm == BP_BM_DIFFERENCE || bm == BP_BM_DARKEN || bm == BP_BM_LIGHTEN; }

/* Los niveles que hay bajo el nodo i: su hoja y los que funden así algo sobre otra copia. Envolver un formulario o partirlo en trozos no
 * añade ninguno; no se mira si esas copias se tocan. Más que nodos, si se contiene. */
static int bp_mom_altura(bp_mom *M, int i, int nivel) {
    bp_mom_nodo *q = &M->nodos[i];
    if (q->altura || nivel > BP_FJ_OBJETOS) return q->altura ? q->altura : BP_FJ_OBJETOS + 1;
    int a = 0;
    for (int k = q->desde; k < q->desde + q->n && a <= BP_FJ_OBJETOS; k++) {
        const int b = bp_mom_altura(M, M->copias[k].nodo, nivel + 1);
        if (b > a) a = b;
    }
    bool hay = false, funde = !q->n;
    for (int k = q->desde; k < q->desde + q->n; k++) {
        if (!(M->copias[k].alfa > 0.0f)) continue;
        funde = funde || (hay && bp_mom_de_dos(M->copias[k].bm));
        hay = true;
    }
    return q->altura = a + funde;
}

/* ---- Cuándo se pueden tomar por independientes ----
 *
 * La cuenta supone que, por debajo de un téxel, lo de una copia no sabe nada de lo de otra. No vale si las dos pintan lo mismo en el mismo
 * sitio, y eso cabe con cualquier colocación si son formularios distintos, porque el contenido puede deshacerla. Solo se da por posible
 * cuando cada formulario coloca uno solo, siempre más pequeño que él, y las copias que se funden y se tocan están giradas entre sí, con
 * otro centro y sin conservar una proyección ni un giro: entonces, en general, cada punto recibe sitios distintos del mismo dibujo. Es una
 * criba, no una demostración: solo mira las parejas en que la de encima funde con Difference, Darken o Lighten, «otro centro» es a más de
 * BP_MOM_IGUAL de una de las diagonales de la copia de debajo, y un dibujo con simetrías aún puede coincidir. Para eso está la prueba
 * (bp_mom_vale). Lo del documento va primero porque no hay que dibujar nada. */

#define BP_MOM_GIROS (512 * 512)  /* las parejas de copias que se miran, como mucho, en lo que coloca otra (bp_mom_gira_igual) */
#define BP_MOM_IGUAL (1.0 / 64.0) /* el seno del ángulo entre lados, y lo que distan los centros respecto a la diagonal (de la copia de debajo, la que sale de su origen) */

/* Las esquinas de la copia: el origen de su caja, los dos lados desde él y el centro. */
typedef struct bp_mom_marco { double x, y, lado[2][2], cx, cy, r[4]; } bp_mom_marco;

static bp_mom_marco bp_mom_marco_de(const bp_mom *M, const bp_mom_copia *c) {
    const double *b = M->nodos[c->nodo].caja, w = b[2] - b[0], h = b[3] - b[1];
    bp_mom_marco q = {.lado = {{c->m.a * w, c->m.b * w}, {c->m.c * h, c->m.d * h}}};
    bp_mat_apply(c->m, b[0], b[1], &q.x, &q.y);
    const double *u = q.lado[0], *v = q.lado[1];
    q.cx = q.x + 0.5 * (u[0] + v[0]);
    q.cy = q.y + 0.5 * (u[1] + v[1]);
    const double x = 0.5 * (fabs(u[0]) + fabs(v[0])), y = 0.5 * (fabs(u[1]) + fabs(v[1]));
    q.r[0] = q.cx - x, q.r[1] = q.cy - y, q.r[2] = q.cx + x, q.r[3] = q.cy + y;
    return q;
}

/* En (x, y), que cae en el mismo punto del nodo i desde dos copias suyas, ¿ponen también un mismo punto dos de las que él coloca? Una roseta
 * girada en torno a su centro conserva los sectores a cualquier tamaño, y así coincide consigo misma en los dos niveles. Un nodo con una
 * sola copia solo cambia de coordenadas. Con el trabajo agotado, sí. */
static bool bp_mom_gira_igual(const bp_mom *M, int i, double x, double y, int *resta) {
    const bp_mom_nodo *q = &M->nodos[i];
    bp_mat inv;
    for (; q->n == 1; q = &M->nodos[M->copias[q->desde].nodo]) {
        if (--*resta < 0 || !bp_mat_invert(M->copias[q->desde].m, &inv)) return true;
        bp_mat_apply(inv, x, y, &x, &y);
    }
    if ((*resta -= q->n * q->n) < 0) return true;
    const double cerca = hypot(q->caja[2] - q->caja[0], q->caja[3] - q->caja[1]) * BP_MOM_IGUAL;
    for (int j = q->desde + 1; j < q->desde + q->n; j++) {
        const bp_mom_copia *c = &M->copias[j];
        if (c->objeto > 0 || !bp_mom_de_dos(c->bm)) continue;
        if (!bp_mat_invert(c->m, &inv)) return true;
        const double *b = M->nodos[c->nodo].caja;
        double u, v;
        bp_mat_apply(inv, x, y, &u, &v);
        if (u < b[0] || u > b[2] || v < b[1] || v > b[3]) continue;
        for (int k = q->desde; k < j; k++) {
            double px, py;
            bp_mat_apply(M->copias[k].m, u, v, &px, &py);
            if (!(hypot(px - x, py - y) > cerca)) return true;
        }
    }
    return false;
}

/* Lo que no se ve en las cajas de dos copias del nodo i, colocadas con m y n. Si det(m − k·n) = 0 para algún k real, las dos conservan una
 * misma proyección, y unas franjas que solo dependan de ella coinciden aunque ningún lado sea paralelo. Y en el punto que las dos ponen en
 * el mismo sitio, puede coincidir lo que gira en torno a él. */
static bool bp_mom_conservan(const bp_mom *M, int i, bp_mat m, bp_mat n, int *resta) {
    const double dm = m.a * m.d - m.b * m.c, dn = n.a * n.d - n.b * n.c, medio = m.a * n.d + n.a * m.d - m.b * n.c - n.b * m.c;
    if (!(medio * medio < 4.0 * dm * dn * (1.0 - BP_MOM_IGUAL * BP_MOM_IGUAL))) return true;
    const double a = m.a - n.a, b = m.b - n.b, c = m.c - n.c, d = m.d - n.d, e = n.e - m.e, f = n.f - m.f, det = a * d - b * c;
    if (!(fabs(det) > 0.0)) return true;
    const double x = (e * d - f * c) / det, y = (f * a - e * b) / det, *q = M->nodos[i].caja;
    return x >= q[0] && x <= q[2] && y >= q[1] && y <= q[3] && bp_mom_gira_igual(M, i, x, y, resta);
}

static bool bp_mom_se_tocan(const bp_mom_marco *a, const bp_mom_marco *b) {
    return a->r[2] > b->r[0] && b->r[2] > a->r[0] && a->r[3] > b->r[1] && b->r[3] > a->r[1];
}

static bool bp_mom_pueden_coincidir(const bp_mom_marco *a, const bp_mom_marco *b) {
    const double diagonal = hypot(a->lado[0][0] + a->lado[1][0], a->lado[0][1] + a->lado[1][1]);
    if (!(hypot(a->cx - b->cx, a->cy - b->cy) > diagonal * BP_MOM_IGUAL)) return true;
    for (int i = 0; i < 4; i++) {
        const double *u = a->lado[i & 1], *v = b->lado[i >> 1];
        if (!(fabs(u[0] * v[1] - u[1] * v[0]) > hypot(u[0], u[1]) * hypot(v[0], v[1]) * BP_MOM_IGUAL)) return true;
    }
    return false;
}

static bool bp_mom_distintas(const bp_mom *M) {
    bp_mom_marco v[BP_MOM_JUNTAS];
    int de[BP_MOM_JUNTAS], resta = BP_MOM_GIROS;
    for (int i = 0; i < M->nn; i++) {
        const bp_mom_nodo *q = &M->nodos[i];
        const double largo = fmax(q->caja[2] - q->caja[0], q->caja[3] - q->caja[1]);
        int n = 0;
        if (q->n > BP_MOM_JUNTAS) return false;
        for (int k = 0; k < q->n; k++) {
            const bp_mom_copia *c = &M->copias[q->desde + k];
            if (c->objeto > 0) continue; /* la misma copia que el anterior: los objetos de una hoja sin /Group, uno a uno */
            v[n] = bp_mom_marco_de(M, c);
            de[n] = q->desde + k;
            if (c->nodo != M->copias[q->desde].nodo) return false;
            if (!(hypot(v[n].lado[0][0], v[n].lado[0][1]) < largo && hypot(v[n].lado[1][0], v[n].lado[1][1]) < largo)) return false;
            for (int j = 0; j < n && bp_mom_de_dos(c->bm); j++) {
                if (!bp_mom_se_tocan(&v[j], &v[n])) continue;
                if (bp_mom_pueden_coincidir(&v[j], &v[n]) || bp_mom_conservan(M, c->nodo, M->copias[de[j]].m, c->m, &resta)) return false;
            }
            n++;
        }
    }
    return true;
}

/* El grupo de la página num, si es de los que se componen así. Con cuenta propia y sin lo que el documento recuerda, como las fichas: lo que
 * salga solo depende del fichero. */
static bp_mom *bp_mom_leer(bp_doc *doc, int num) {
    bp_mom *M = (bp_mom *)calloc(1, sizeof(*M));
    if (!M) {
        bp_pintura_dudosa();
        return NULL;
    }
    bp_arena_init(&M->arena, 4096);
    bp_mom_frio f;
    bp_mom_abrir(doc, &f, BP_FJ_GASTO);
    bool difieren = false, si = bp_mom_nodo_de(M, num) == 0;
    for (int i = 0; si && i < M->nn; i++) si = bp_mom_leer_nodo(doc, M, i, &difieren);
    f.arena.falta = f.arena.falta || M->arena.falta;
    if (bp_mom_cerrar(doc, &f) && si && difieren && M->nodos[0].n >= 2) {
        const int a = bp_mom_altura(M, 0, 0);
        if (a >= BP_MOM_ALTURA && a <= BP_FJ_OBJETOS && bp_mom_distintas(M)) return M;
    }
    bp_mom_liberar(M);
    return NULL;
}

/* ---- El plan ---- */

/* Los texels de un lado que ocupa x puntos: entre BP_MOM_HOLGURA y el doble por punto. Con potencias de dos, y cada lado por su cuenta, las
 * comparten las copias a tamaños parecidos y las giradas. menor es menos en el lado corto de una alargada: si no, llevaría en ese muchos más
 * texels por punto que en el otro, y al reducirla se perdería el detalle del largo. */
static int bp_mom_lado(double x, double otro) {
    int l = BP_MOM_LADO;
    for (double r = otro / fmax(x, 1e-9); r > 2.0 && l > BP_MOM_ESTRECHA; r *= 0.5) l /= 2;
    while (l < x * BP_MOM_HOLGURA && l < BP_MOM_TOPE) l *= 2;
    return l;
}

/* Los puntos [x0, x1) × [y0, y1) de sup a los que llega caja con m. */
static bool bp_mom_llega(const double caja[4], bp_mat m, const int sup[4], bp_mom_op *o) {
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int k = 0; k < 4; k++) {
        double x, y;
        bp_mat_apply(m, caja[k & 1 ? 2 : 0], caja[k & 2 ? 3 : 1], &x, &y);
        x0 = fmin(x0, x), x1 = fmax(x1, x);
        y0 = fmin(y0, y), y1 = fmax(y1, y);
    }
    o->x0 = (int)bp_clampd(floor(x0) - 1.0, sup[0], sup[2]), o->x1 = (int)bp_clampd(ceil(x1) + 1.0, sup[0], sup[2]);
    o->y0 = (int)bp_clampd(floor(y0) - 1.0, sup[1], sup[3]), o->y1 = (int)bp_clampd(ceil(y1) + 1.0, sup[1], sup[3]);
    return o->x0 < o->x1 && o->y0 < o->y1;
}

static int bp_mom_poner_ops(bp_mom *M, int nodo, bp_mat m, const int sup[4], int nivel, int s);

/* En *inv, de los puntos en que el nodo q va con m a su textura, de [0, 1] × [0, 1] y con y hacia abajo. */
static bool bp_mom_inversa(const bp_mom_nodo *q, bp_mat m, bp_mat *inv) {
    const double *c = q->caja;
    return bp_mat_invert(bp_mat_mul((bp_mat){c[2] - c[0], 0.0, 0.0, c[1] - c[3], c[0], c[3]}, m), inv);
}

/* En *tex y *inv, la textura con que se compone el nodo colocado con m, que lleva al menos un texel cada `cada` puntos. */
static bool bp_mom_textura(bp_mom *M, int nodo, int objeto, bp_mat m, int cada, int *tex, bp_mat *inv) {
    const bp_mom_nodo *q = &M->nodos[nodo];
    const double *c = q->caja, w = c[2] - c[0], h = c[3] - c[1], ew = hypot(m.a * w, m.b * w), eh = hypot(m.c * h, m.d * h);
    if (!(ew <= BP_MOM_TOPE * cada && eh <= BP_MOM_TOPE * cada)) return false;
    if (!bp_mom_inversa(q, m, inv)) return false;
    const int tw = bp_mom_lado(ew, eh), th = bp_mom_lado(eh, ew);
    for (*tex = 0; *tex < M->ntex; ++*tex) {
        bp_mom_tex *t = &M->tex[*tex];
        if (t->nodo != nodo || t->objeto != objeto || t->w != tw || t->h != th) continue;
        t->usos++;
        return true;
    }
    if (M->ntex == BP_MOM_TEXTURAS) return false;
    bp_mom_tex *t = &M->tex[M->ntex++];
    *t = (bp_mom_tex){.nodo = nodo, .objeto = objeto, .w = tw, .h = th, .usos = 1, .fino = 1, .niveles = 1};
    size_t n = (size_t)tw * (size_t)th;
    for (int a = tw, b = th; tw <= BP_MOM_PIRAMIDE && th <= BP_MOM_PIRAMIDE && t->niveles < BP_MOM_REDUCCIONES && (a > 1 || b > 1); t->niveles++) {
        a = (a + 1) / 2;
        b = (b + 1) / 2;
        n += (size_t)a * (size_t)b;
    }
    t->bytes = n * 8u * sizeof(uint16_t);
    if (q->n) {
        const int sup[4] = {0, 0, tw, th};
        t->n = q->n;
        t->desde = bp_mom_poner_ops(M, nodo, (bp_mat){tw / w, 0.0, 0.0, -th / h, -c[0] * tw / w, c[3] * th / h}, sup, BP_MOM_DENTRO, 1);
        if (t->desde < 0) return false;
    } else {
        t->fino = BP_MOM_FINO;
        while (t->fino > 1 && (tw > th ? tw : th) * t->fino > BP_MOM_FINO_LADO) t->fino /= 2;
    }
    M->trabajo += (double)tw * th * t->fino * t->fino;
    M->orden[M->nt++] = *tex;
    return true;
}

/* Las composiciones de lo que coloca el nodo, que va con m en los puntos de sup, s por píxel. Los niveles de menos de BP_MOM_DENTRO, sin
 * textura. A una máscara le basta un texel por píxel: es lo que tiene siempre. La primera composición, o −1 si algo no cabe. */
static int bp_mom_poner_ops(bp_mom *M, int nodo, bp_mat m, const int sup[4], int nivel, int s) {
    const bp_mom_nodo *q = &M->nodos[nodo];
    const int desde = M->no;
    bp_mat r;
    double *const u = M->nodos[nodo].parche;
    if (!bp_mat_invert(m, &r)) return -1;
    if (fabs(r.a * r.d - r.b * r.c) > fabs(u[0] * u[3] - u[1] * u[2])) u[0] = r.a, u[1] = r.b, u[2] = r.c, u[3] = r.d;
    if (M->no + q->n > BP_MOM_OPS || !(M->trabajo < BP_MOM_TRABAJO)) return -1;
    M->no += q->n;
    for (int k = 0; k < q->n; k++) {
        const bp_mom_copia *c = &M->copias[q->desde + k];
        const bp_mom_nodo *h = &M->nodos[c->nodo];
        const bp_mat suya = bp_mat_mul(c->m, m);
        bp_mom_op *o = &M->ops[desde + k];
        *o = (bp_mom_op){.tex = -1, .lum = -1, .alfa = c->alfa, .bm = c->bm};
        if (!bp_mom_llega(h->caja, suya, sup, o) || !(c->alfa > 1e-7f)) {
            o->x1 = o->x0;
            continue;
        }
        const double area = fmin(fabs(suya.a * suya.d - suya.b * suya.c) * (h->caja[2] - h->caja[0]) * (h->caja[3] - h->caja[1]),
                                 (double)(o->x1 - o->x0) * (o->y1 - o->y0)) + 16.0 * (o->y1 - o->y0);
        M->trabajo += area * (c->mascara >= 0 ? 2.0 : 1.0);
        if (c->mascara >= 0 && !bp_mom_textura(M, c->mascara, -1, bp_mat_mul(c->mm, m), s, &o->lum, &o->lum_inv)) return -1;
        if (nivel < BP_MOM_DENTRO && h->n >= 2) {
            const int dentro[4] = {o->x0, o->y0, o->x1, o->y1};
            o->n = h->n;
            if (!bp_recorte_de(h->caja, suya, &o->recorte)) return -1;
            o->desde = bp_mom_poner_ops(M, c->nodo, suya, dentro, nivel + 1, s);
            if (o->desde < 0) return -1;
        } else if (!bp_mom_textura(M, c->nodo, c->objeto, suya, 1, &o->tex, &o->inv)) {
            return -1;
        }
    }
    return desde;
}

/* Las texturas que suelta una composición ya hecha: en el plan, bytes; al dibujar, de verdad. */
static void bp_mom_gastar(bp_mom *M, int desde, int n, double *hay) {
    for (int k = desde; k < desde + n; k++) {
        const bp_mom_op *o = &M->ops[k];
        if (o->x0 >= o->x1) continue;
        for (int j = 0; j < 2; j++) {
            const int i = j ? o->lum : o->tex;
            if (i < 0 || --M->tex[i].quedan > 0) continue;
            *hay -= (double)M->tex[i].bytes;
            free(M->tex[i].t[0]);
            M->tex[i].t[0] = NULL;
        }
    }
}

/* El grupo entero con la escala y el giro de m, en su propia caja y con s muestras por píxel y eje: el plan no sabe dónde va. false: no cabe. */
static bool bp_mom_planear_con(bp_mom *M, bp_mat m, int s) {
    const double *c = M->nodos[0].caja, w = c[2] - c[0], h = c[3] - c[1];
    M->s = s;
    bp_mat ms = {m.a * s, m.b * s, m.c * s, m.d * s, 0.0, 0.0};
    ms.e = -fmin(ms.a * c[0], ms.a * c[2]) - fmin(ms.c * c[1], ms.c * c[3]);
    ms.f = -fmin(ms.b * c[0], ms.b * c[2]) - fmin(ms.d * c[1], ms.d * c[3]);
    const int sup[4] = {0, 0, (int)ceil(fabs(ms.a) * w + fabs(ms.c) * h) + 1, (int)ceil(fabs(ms.b) * w + fabs(ms.d) * h) + 1};
    M->no = 1;
    M->nt = M->ntex = 0;
    M->trabajo = M->bytes = 0.0;
    for (int i = 0; i < M->nn; i++) memset(M->nodos[i].parche, 0, sizeof(M->nodos[i].parche));
    bp_mom_op *o = &M->ops[0]; /* el grupo */
    *o = (bp_mom_op){.tex = -1, .lum = -1, .alfa = 1.0f, .bm = BP_BM_NORMAL, .n = M->nodos[0].n};
    if (!bp_mom_llega(c, ms, sup, o) || !bp_recorte_de(c, ms, &o->recorte)) return false;
    M->trabajo = 2.0 * (o->x1 - o->x0) * (o->y1 - o->y0);
    o->desde = bp_mom_poner_ops(M, 0, ms, sup, 0, s);
    if (o->desde < 0 || !(M->trabajo <= BP_MOM_TRABAJO)) return false;
    double hay = 0.0;
    for (int i = 0; i < M->ntex; i++) M->tex[i].quedan = M->tex[i].usos;
    for (int i = 0; i < M->nt; i++) {
        const bp_mom_tex *t = &M->tex[M->orden[i]];
        hay += (double)t->bytes;
        M->bytes = fmax(M->bytes, hay + (t->n || t->fino == 1 ? 0.0 : 16.0 * t->w * t->h * t->fino * t->fino));
        bp_mom_gastar(M, t->desde, t->n, &hay);
    }
    /* Para probarlo, cada hoja con los puntos de su textura mayor. */
    double lados[BP_MOM_TEXTURAS] = {0.0}, px = 0.0, una = 0.0;
    for (int i = 0; i < M->ntex; i++) {
        const bp_mom_tex *t = &M->tex[i];
        if (t->n) continue;
        int k = 0;
        while (M->tex[k].nodo != t->nodo || M->tex[k].objeto != t->objeto) k++;
        lados[k] = fmax(lados[k], (double)t->w * t->h * t->fino * t->fino);
        una = fmax(una, lados[k]);
    }
    for (int i = 0; i < M->ntex; i++) px += lados[i];
    M->bytes = fmax(M->bytes, 4.0 * px + 16.0 * una);
    M->pasos = fmin(BP_MOM_PASOS, fmax(M->trabajo * BP_MOM_PARTE, BP_MOM_PASOS_POCO));
    M->probar = px + M->pasos;
    return M->bytes <= BP_MOM_BYTES;
}
/* El plan con más muestras que cabe, él y su prueba, en tope. */
static bool bp_mom_planear(bp_mom *M, bp_mat m, double tope) {
    const double *c = M->nodos[0].caja, w = c[2] - c[0], h = c[3] - c[1], mayor = fmax(hypot(m.a * w, m.b * w), hypot(m.c * h, m.d * h));
    const int todas = mayor * BP_MOM_SOBRE_MAX < BP_MOM_ANCHO ? BP_MOM_SOBRE_MAX : (int)(BP_MOM_ANCHO / mayor);
    for (int s = todas; s >= 2 && s >= todas / 2; s--) { /* con una sola muestra no hay más detalle que el de siempre */
        if (bp_mom_planear_con(M, m, s) && M->trabajo + M->probar <= tope) return true;
    }
    return false;
}

/* Las composiciones sin textura del nodo, desde `desde`, en su sitio de la página, y a qué texturas llegan. */
static bool bp_mom_situar_ops(bp_mom *M, int nodo, int desde, bp_mat m, const int sup[4]) {
    const bp_mom_nodo *q = &M->nodos[nodo];
    for (int k = 0; k < q->n; k++) {
        const bp_mom_copia *c = &M->copias[q->desde + k];
        const bp_mom_nodo *h = &M->nodos[c->nodo];
        const bp_mat suya = bp_mat_mul(c->m, m);
        bp_mom_op *o = &M->ops[desde + k];
        if (o->x0 >= o->x1) continue;
        if (!bp_mom_llega(h->caja, suya, sup, o)) {
            o->x1 = o->x0;
            continue;
        }
        if (o->lum >= 0) {
            M->tex[o->lum].usos++;
            if (!bp_mom_inversa(&M->nodos[c->mascara], bp_mat_mul(c->mm, m), &o->lum_inv)) return false;
        }
        if (o->tex >= 0) {
            M->tex[o->tex].usos++;
            if (!bp_mom_inversa(h, suya, &o->inv)) return false;
            continue;
        }
        const int dentro[4] = {o->x0, o->y0, o->x1, o->y1};
        if (!bp_recorte_de(h->caja, suya, &o->recorte) || !bp_mom_situar_ops(M, c->nodo, o->desde, suya, dentro)) return false;
    }
    return true;
}

/* El plan, donde va: m, del grupo a los píxeles de la página entera, que mide ancho × alto. No añade composiciones ni texturas, y la memoria no
 * pasa de la prevista. El trabajo sí puede, un poco: el plan lo estima en la caja del grupo, y con otra fracción de punto cada composición
 * puede coger una fila o una columna más por lado. false: no se ve. */
static bool bp_mom_situar(bp_mom *M, bp_mat m, int ancho, int alto) {
    const int s = M->s;
    if (ancho > (INT_MAX - BP_MOM_TROZO) / s || alto > (INT_MAX - BP_MOM_TROZO) / s) return false;
    const bp_mat ms = {m.a * s, m.b * s, m.c * s, m.d * s, m.e * s, m.f * s};
    const int sup[4] = {0, 0, ancho * s, alto * s};
    bp_mom_op *o = &M->ops[0];
    M->total = m;
    if (!bp_mom_llega(M->nodos[0].caja, ms, sup, o) || !bp_recorte_de(M->nodos[0].caja, ms, &o->recorte)) return false;
    for (int i = 0; i < M->ntex; i++) M->tex[i].usos = 0;
    const int dentro[4] = {o->x0, o->y0, o->x1, o->y1};
    if (!bp_mom_situar_ops(M, 0, o->desde, ms, dentro)) return false;
    for (int i = M->nt - 1; i >= 0; i--) { /* las que piden otras: cada una va antes que ellas en el orden */
        const bp_mom_tex *t = &M->tex[M->orden[i]];
        for (int k = t->desde; t->usos && k < t->desde + t->n; k++) {
            const bp_mom_op *p = &M->ops[k];
            if (p->x0 >= p->x1) continue;
            M->tex[p->tex].usos++;
            if (p->lum >= 0) M->tex[p->lum].usos++;
        }
    }
    return true;
}

typedef struct bp_mom_px {
    bp_mv4 p, q;
} bp_mom_px;

static inline bp_mv4 bp_mv(float x) { return (bp_mv4){x, x, x, x}; }
static inline bp_mv4 bp_mv_elige(__typeof__((bp_mv4){0} > (bp_mv4){0}) si, bp_mv4 a, bp_mv4 b) {
    typedef __typeof__(si) mascara;
    return (bp_mv4)((si & (mascara)a) | (~si & (mascara)b));
}
static inline bp_mv4 bp_mv_max(bp_mv4 a, bp_mv4 b) { return bp_mv_elige(a > b, a, b); }
static inline bp_mv4 bp_mv_min(bp_mv4 a, bp_mv4 b) { return bp_mv_elige(a < b, a, b); }
static inline bp_mv4 bp_mv_raiz(bp_mv4 x) {
    for (int i = 0; i < 4; i++) x[i] = sqrtf(x[i]);
    return x;
}
static inline float bp_mom_menor(float a, float b) { return a < b ? a : b; }
static inline float bp_mom_mayor(float a, float b) { return a > b ? a : b; }
static inline float bp_mv_luz(bp_mv4 c) { return BP_LUMF(c[0], c[1], c[2]); }

/* E|d| de una normal de media m y varianza v, y s = E[signo de d]. La función de error es la 7.1.28 de Abramowitz y Stegun. */
static inline bp_mv4 bp_mom_abs(bp_mv4 m, bp_mv4 v, bp_mv4 *s) {
    const bp_mv4 cero = bp_mv(0.0f), am = bp_mv_max(m, cero - m), d = bp_mv_raiz(v);
    const bp_mv4 z = bp_mv_min(am / (d + 1e-9f), bp_mv(6.0f)), x = z * 0.70710678f;
    bp_mv4 e = 0.0092705272f + x * (0.0001520143f + x * (0.0002765672f + x * 0.0000430638f));
    e = 1.0f + x * (0.0705230784f + x * (0.0422820123f + x * e));
    const bp_mv4 u = x * x * 0.0625f;
    bp_mv4 g = 1.0f + u * (1.0f + u * (0.5f + u * (0.16666667f + u * (0.041666667f + u * 0.0083333333f)))); /* e^(z²/2) = g^16 */
    e *= e; e *= e; e *= e; e *= e;
    g *= g; g *= g; g *= g; g *= g;
    const bp_mv4 f = 1.0f - 1.0f / e;
    *s = bp_mv_elige(m < cero, cero - f, f);
    return d * 0.79788456f / g + am * f;
}

/* SetLum recortado (11.3.5.3) de un color cuya luz ya es la que toca. */
static inline bp_mv4 bp_mom_recorta(bp_mv4 c) {
    const float n = bp_mom_menor(c[0], bp_mom_menor(c[1], c[2])), x = bp_mom_mayor(c[0], bp_mom_mayor(c[1], c[2]));
    if (n >= 0.0f && x <= 1.0f) return c;
    const float l = bp_clampf(bp_mv_luz(c), 0.0f, 1.0f);
    if (n < 0.0f) c = l + (c - l) * (l / (l - n));
    if (x > 1.0f) c = l + (c - l) * ((1.0f - l) / (x - l));
    return bp_mv_min(bp_mv_max(c, bp_mv(0.0f)), bp_mv(1.0f));
}

/* Lo que se resta a la varianza: el redondeo a 16 bits de lo guardado. Un color liso no tiene ninguna. */
#define BP_MOM_REDONDEO 4e-5f

static inline __attribute__((always_inline)) void bp_mom_componer_px(bp_mom_px *b, bp_mv4 sp, bp_mv4 sq, float op,
                                                                     const bp_blend_mode bm) {
    const float as = sp[3] * op;
    if (!(as > 1e-6f)) return;
    sp *= op;
    sq *= (bp_mv4){op, op, op, op * op};
    const float ab = b->p[3];
    if (!(ab > 1e-6f)) {
        b->p = sp;
        b->q = sq;
        return;
    }
    const float ib = 1.0f / ab, is = 1.0f / as;
    const float ob = bp_clampf(b->q[3] * ib, ab, 1.0f), os = bp_clampf(sq[3] * is, as, 1.0f); /* opacidad de lo cubierto */
    const float pb = ab / ob, ps = as / os;                                                   /* y cuánto cubre */
    const bp_mv4 cero = bp_mv(0.0f), cb = b->p * ib, cs = sp * is, cb2 = cb * cb, cs2 = cs * cs;
    const bp_mv4 vb = bp_mv_max(b->q * ib - cb2 - BP_MOM_REDONDEO * ib, cero);
    const bp_mv4 vs = bp_mv_max(sq * is - cs2 - BP_MOM_REDONDEO * is, cero);
    /* La fusión: su media, su varianza y sus covarianzas con el fondo y la fuente. */
    bp_mv4 m, v, kb, ks;
    if (bm == BP_BM_NORMAL) {
        m = cs; v = vs; kb = cero; ks = vs;
    } else if (bm == BP_BM_MULTIPLY) {
        m = cb * cs; kb = vb * cs; ks = vs * cb; v = kb * cs + ks * cb + vb * vs;
    } else if (bm == BP_BM_SCREEN || bm == BP_BM_EXCLUSION) {
        const float k = bm == BP_BM_SCREEN ? 1.0f : 2.0f;
        const bp_mv4 g = 1.0f - k * cs, h = 1.0f - k * cb;
        m = cb + cs - k * cb * cs; kb = vb * g; ks = vs * h; v = kb * g + ks * h + k * k * vb * vs;
    } else if (bm == BP_BM_LUMINOSITY || bm == BP_BM_COLOR) {
        const bool luz = bm == BP_BM_LUMINOSITY; /* el color de uno con la luz del otro */
        const bp_mv4 c = luz ? cb : cs, vc = luz ? vb : vs, vl = luz ? vs : vb, l = {0.30f, 0.59f, 0.11f, 0.0f}, l2 = l * l;
        const bp_mv4 sv = l2 * (vb + vs);
        m = bp_mom_recorta(c + (luz ? bp_mv_luz(cs) - bp_mv_luz(cb) : bp_mv_luz(cb) - bp_mv_luz(cs)));
        v = bp_mv_max(vc * (1.0f - 2.0f * l) + (sv[0] + sv[1] + sv[2]), cero);
        const bp_mv4 kc = vc * (1.0f - l), kl = vl * l;
        kb = luz ? kc : kl; ks = luz ? kl : kc;
    } else {
        const bp_mv4 d = cb - cs, w = vb + vs;
        bp_mv4 s;
        const bp_mv4 e = bp_mom_abs(d, w, &s);
        if (bm == BP_BM_DIFFERENCE) {
            m = e; v = bp_mv_max(w + d * d - e * e, cero); kb = vb * s; ks = cero - vs * s;
        } else { /* el mayor de dos normales (Clark); el menor es lo que falta hasta la suma */
            const bp_mv4 f = 0.5f + 0.5f * s, mb = cb2 + vb, ms = cs2 + vs;
            bp_mv4 m2 = mb * f + ms * (1.0f - f) + (cb + cs) * 0.5f * (e - d * s);
            m = 0.5f * (cb + cs + e);
            kb = vb * f; ks = vs * (1.0f - f);
            if (bm == BP_BM_DARKEN) {
                m = cb + cs - m; m2 = mb + ms - m2; kb = vb - kb; ks = vs - ks;
            }
            v = bp_mv_max(m2 - m * m, cero);
        }
    }
    m[3] = 1.0f;
    const float oo = ob + os - ob * os, t = os / oo, k1 = 1.0f - t, k2 = t * (1.0f - ob), k3 = t * ob;
    const float w1 = ab * (1.0f - ps), w2 = as * (1.0f - pb), w3 = pb * ps * oo;
    const bp_mv4 c = k1 * cb + k2 * cs + k3 * m;
    const bp_mv4 vc = bp_mv_max(k1 * k1 * vb + k2 * k2 * vs + k3 * (k3 * v + 2.0f * (k1 * kb + k2 * ks)), cero);
    b->p = w1 * cb + w2 * cs + w3 * c;
    b->q = w1 * (vb + cb2) + w2 * (vs + cs2) + w3 * (vc + c * c);
    b->q[3] = w1 * ob + w2 * os + w3 * oo;
}

/* ---- Al dibujar ---- */

typedef uint16_t bp_mu4 __attribute__((vector_size(8)));
static inline bp_mv4 bp_mom_leer4(const uint16_t *p) {
    bp_mu4 x;
    memcpy(&x, p, sizeof(x));
    return __builtin_convertvector(x, bp_mv4);
}
static inline void bp_mom_poner(uint16_t *d, const bp_mom_px *x) {
    for (int c = 0; c < 4; c++) {
        d[c] = (uint16_t)(bp_clampf(x->p[c], 0.0f, 1.0f) * 65535.0f + 0.5f);
        d[c + 4] = (uint16_t)(bp_clampf(x->q[c], 0.0f, 1.0f) * 65535.0f + 0.5f);
    }
}

/* Muestra bilineal en (u, v), con el centro del primer téxel en (0, 0) y u, v > −1. */
static inline void bp_mom_bilineal(const uint16_t *t, int w, int h, float u, float v, bp_mv4 *p, bp_mv4 *q) {
    const int iu = (int)(u + 1.0f) - 1, iv = (int)(v + 1.0f) - 1;
    const float fu = u - (float)iu, fv = v - (float)iv, n = 1.0f / 65535.0f;
    const float k[4] = {(1.0f - fu) * (1.0f - fv) * n, fu * (1.0f - fv) * n, (1.0f - fu) * fv * n, fu * fv * n};
    if (iu >= 0 && iv >= 0 && iu + 1 < w && iv + 1 < h) {
        const uint16_t *a = t + ((size_t)iv * (size_t)w + (size_t)iu) * 8u, *b = a + (size_t)w * 8u;
        *p = k[0] * bp_mom_leer4(a) + k[1] * bp_mom_leer4(a + 8) + k[2] * bp_mom_leer4(b) + k[3] * bp_mom_leer4(b + 8);
        *q = k[0] * bp_mom_leer4(a + 4) + k[1] * bp_mom_leer4(a + 12) + k[2] * bp_mom_leer4(b + 4) + k[3] * bp_mom_leer4(b + 12);
        return;
    }
    *p = *q = bp_mv(0.0f);
    for (int i = 0; i < 4; i++) {
        const int x = iu + (i & 1), y = iv + (i >> 1);
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        const uint16_t *a = t + ((size_t)y * (size_t)w + (size_t)x) * 8u;
        *p += k[i] * bp_mom_leer4(a);
        *q += k[i] * bp_mom_leer4(a + 4);
    }
}

/* Lo mismo con la media de cuatro muestras, a du y dv (hasta 0,5) del centro a cada lado: 3 × 3 texels, con enteros. false, todos
 * fuera. */
typedef uint32_t bp_mu4l __attribute__((vector_size(16)));
static inline bool bp_mom_leer9(const uint16_t *t, int w, int h, float u, float v, float du, float dv, bp_mv4 *p, bp_mv4 *q) {
    const int iu = (int)(u - du + 2.0f) - 2, iv = (int)(v - dv + 2.0f) - 2;
    if (iu < -2 || iv < -2 || iu >= w || iv >= h) return false;
    const float a0 = u - du - (float)iu, a1 = a0 + 2.0f * du, b0 = v - dv - (float)iv, b1 = b0 + 2.0f * dv;
    const float x2 = a1 > 1.0f ? a1 - 1.0f : 0.0f, y2 = b1 > 1.0f ? b1 - 1.0f : 0.0f;
    const float x0 = 1.0f - a0 + (a1 < 1.0f ? 1.0f - a1 : 0.0f), y0 = 1.0f - b0 + (b1 < 1.0f ? 1.0f - b1 : 0.0f);
    const float kx[3] = {x0, 2.0f - x0 - x2, x2}, ky[3] = {y0 * 16383.0f, (2.0f - y0 - y2) * 16383.0f, y2 * 16383.0f};
    bp_mu4l sp = {0, 0, 0, 0}, sq = {0, 0, 0, 0};
    const bool dentro = iu >= 0 && iv >= 0 && iu + 2 < w && iv + 2 < h;
    for (int j = 0; j < 3; j++) {
        if (!dentro && (iv + j < 0 || iv + j >= h)) continue;
        const uint16_t *f = t + (size_t)(iv + j) * (size_t)w * 8u;
        for (int i = 0; i < 3; i++) {
            if (!dentro && (iu + i < 0 || iu + i >= w)) continue;
            const uint32_t k = (uint32_t)(kx[i] * ky[j] + 0.5f);
            bp_mu4 a, b;
            memcpy(&a, f + (iu + i) * 8, sizeof(a));
            memcpy(&b, f + (iu + i) * 8 + 4, sizeof(b));
            sp += __builtin_convertvector(a, bp_mu4l) * k;
            sq += __builtin_convertvector(b, bp_mu4l) * k;
        }
    }
    const float n = 1.0f / (65532.0f * 65535.0f);
    *p = __builtin_convertvector(sp, bp_mv4) * n;
    *q = __builtin_convertvector(sq, bp_mv4) * n;
    return true;
}

/* Los x de [*x0, *x1) con a·x + b en (lo, hi), con uno de margen: el bucle lo vuelve a mirar. */
static void bp_mom_tramo(double a, double b, double lo, double hi, int *x0, int *x1) {
    if (fabs(a) < 1e-12) {
        if (!(b > lo && b < hi)) *x1 = *x0;
        return;
    }
    double p = (lo - b) / a, q = (hi - b) / a;
    if (p > q) { const double z = p; p = q; q = z; }
    if (p - 1.0 > (double)*x0) *x0 = p - 1.0 < (double)*x1 ? (int)(p - 1.0) : *x1;
    if (q + 2.0 < (double)*x1) *x1 = q + 2.0 > (double)*x0 ? (int)(q + 2.0) : *x0;
}

/* Cómo se lee una textura con inv, de los puntos a [0, 1] × [0, 1]: de qué nivel y con cuántas tomas. */
typedef struct bp_mom_lectura {
    const uint16_t *t;
    int w, h;
    double a, b, c, d, e, f; /* u = a·x + c·y + e, v = b·x + d·y + f, en los centros */
    bool ancha;
    float eu, ev;
} bp_mom_lectura;
static bp_mom_lectura bp_mom_como(const bp_mom_tex *t, bp_mat m) {
    bp_mom_lectura q = {.w = t->w, .h = t->h};
    double r = fmax(hypot(m.a * t->w, m.b * t->h), hypot(m.c * t->w, m.d * t->h)), e = 1.0;
    int l = 0;
    while (r > BP_MOM_NUEVE && l + 1 < t->niveles) {
        l++;
        q.w = (q.w + 1) / 2;
        q.h = (q.h + 1) / 2;
        r *= 0.5;
        e *= 0.5;
    }
    const double w = t->w * e, h = t->h * e;
    q.t = t->t[l];
    q.a = m.a * w, q.c = m.c * w, q.b = m.b * h, q.d = m.d * h;
    q.e = m.e * w + 0.5 * (q.a + q.c) - 0.5, q.f = m.f * h + 0.5 * (q.b + q.d) - 0.5;
    q.ancha = r > BP_MOM_TOMAS;
    q.eu = (float)fmin(0.25 * hypot(q.a, q.c), 0.5), q.ev = (float)fmin(0.25 * hypot(q.b, q.d), 0.5);
    return q;
}

static inline bool bp_mom_toma(const bp_mom_lectura *q, float u, float v, bp_mv4 *p, bp_mv4 *s) {
    if (!(u > -1.0f && v > -1.0f && u < (float)q->w && v < (float)q->h)) return false;
    if (q->ancha) return bp_mom_leer9(q->t, q->w, q->h, u, v, q->eu, q->ev, p, s);
    bp_mom_bilineal(q->t, q->w, q->h, u, v, p, s);
    return true;
}

/* Una fila se hace de BP_MOM_TROZO en BP_MOM_TROZO puntos, contados desde el borde de la página: dentro de un trozo la cuenta va en float, y así
 * cada punto sale igual empiece donde empiece la fila. */
typedef struct bp_mom_trozo {
    int x, hasta;
    float u, v, du, dv;
} bp_mom_trozo;
static inline bp_mom_trozo bp_mom_trozo_de(const bp_mom_lectura *q, int x, int y, int x1) {
    const int b = x & ~(BP_MOM_TROZO - 1);
    return (bp_mom_trozo){b, b + BP_MOM_TROZO < x1 ? b + BP_MOM_TROZO : x1, (float)(q->a * b + (q->c * y + q->e)),
                          (float)(q->b * b + (q->d * y + q->f)), (float)q->a, (float)q->b};
}
static bool bp_mom_ve(const bp_mom_lectura *q, int y, int *x0, int *x1) {
    bp_mom_tramo(q->a, q->c * y + q->e, -1.0, (double)q->w, x0, x1);
    bp_mom_tramo(q->b, q->d * y + q->f, -1.0, (double)q->h, x0, x1);
    return *x0 < *x1;
}

/* Lo que deja pasar una máscara suave de luminosidad en los puntos [x0, x1) de la fila y, sobre negro (11.6.5.2). */
static void bp_mom_mascara(const bp_mom_lectura *q, float *lum, int y, int x0, int x1) {
    for (int x = x0; x < x1;) {
        const bp_mom_trozo z = bp_mom_trozo_de(q, x, y, x1);
        for (; x < z.hasta; x++) {
            bp_mv4 p, s;
            lum[x - x0] = bp_mom_toma(q, z.u + z.du * (float)(x - z.x), z.v + z.dv * (float)(x - z.x), &p, &s) ? bp_clampf(bp_mv_luz(p), 0.0f, 1.0f) : 0.0f;
        }
    }
}

/* Los puntos [x0, x1) de la fila y, que en f empieza en x0: con la textura q o, si es NULL, con los ya compuestos de s. */
static inline __attribute__((always_inline)) void bp_mom_fila(bp_mom_px *f, const bp_mom_lectura *q, const bp_mom_px *s, const float *lum, float alfa,
                                                            int y, int x0, int x1, const bp_blend_mode bm) {
    if (!q) {
        for (int i = 0; i < x1 - x0; i++) bp_mom_componer_px(&f[i], s[i].p, s[i].q, lum ? alfa * lum[i] : alfa, bm);
        return;
    }
    for (int x = x0; x < x1;) {
        const bp_mom_trozo z = bp_mom_trozo_de(q, x, y, x1);
        for (; x < z.hasta; x++) {
            bp_mv4 p, r;
            if (bp_mom_toma(q, z.u + z.du * (float)(x - z.x), z.v + z.dv * (float)(x - z.x), &p, &r))
                bp_mom_componer_px(&f[x - x0], p, r, lum ? alfa * lum[x - x0] : alfa, bm);
        }
    }
}
static void bp_mom_fila_modo(bp_mom_px *f, const bp_mom_lectura *q, const bp_mom_px *s, const float *lum, const bp_mom_op *o, int y, int x0, int x1) {
#define BP_MOM_CASO(modo) case modo: bp_mom_fila(f, q, s, lum, o->alfa, y, x0, x1, modo); break
    switch (o->bm) {
        BP_MOM_CASO(BP_BM_MULTIPLY);
        BP_MOM_CASO(BP_BM_SCREEN);
        BP_MOM_CASO(BP_BM_DIFFERENCE);
        BP_MOM_CASO(BP_BM_EXCLUSION);
        BP_MOM_CASO(BP_BM_DARKEN);
        BP_MOM_CASO(BP_BM_LIGHTEN);
        BP_MOM_CASO(BP_BM_LUMINOSITY);
        BP_MOM_CASO(BP_BM_COLOR);
    default: bp_mom_fila(f, q, s, lum, o->alfa, y, x0, x1, BP_BM_NORMAL);
    }
#undef BP_MOM_CASO
}

/* Multiplica por lo que r cubre de cada uno los puntos [x0, x1) de la fila y, que en f empieza en x0. r es convexo: desde cada lado,
 * hasta el primero que está dentro entero. */
static void bp_mom_recorte_fila(const bp_recorte *r, bp_mom_px *f, int y, int x0, int x1) {
    const int o = x0;
    for (int lado = 0; lado < 2; lado++) {
        while (x0 < x1) {
            const int x = lado ? x1 - 1 : x0;
            double cob = 1.0;
            for (int k = 0; k < 4; k++) cob *= bp_clampd(r->nx[k] * (x + 0.5) + r->ny[k] * (y + 0.5) + r->d[k] + 0.5, 0.0, 1.0);
            if (cob >= 1.0) break;
            f[x - o].p *= (float)cob;
            f[x - o].q *= (float)cob;
            if (lado) x1--;
            else x0++;
        }
    }
}

/* Las filas [y0, y1) × [x0, x1) que se componen a la vez; est tiene ancho puntos por fila, desde la columna ox. */
typedef struct bp_mom_zona { int x0, y0, x1, y1; } bp_mom_zona;
static void bp_mom_componer(const bp_mom *M, int desde, int n, bp_mom_px *est, int ox, size_t ancho, float *lum, bp_mom_zona z) {
    for (int k = desde; k < desde + n; k++) {
        const bp_mom_op *o = &M->ops[k];
        const bp_mom_zona c = {o->x0 > z.x0 ? o->x0 : z.x0, o->y0 > z.y0 ? o->y0 : z.y0, o->x1 < z.x1 ? o->x1 : z.x1, o->y1 < z.y1 ? o->y1 : z.y1};
        if (c.x0 >= c.x1 || c.y0 >= c.y1) continue;
        bp_mom_lectura q = {0}, m = {0};
        if (o->tex >= 0) q = bp_mom_como(&M->tex[o->tex], o->inv);
        if (o->lum >= 0) m = bp_mom_como(&M->tex[o->lum], o->lum_inv);
        bp_mom_px *suyo = est + (size_t)(z.y1 - z.y0) * ancho; /* sin textura, en lo que sigue */
        if (o->tex < 0) {
            for (int y = c.y0; y < c.y1; y++) memset(suyo + (size_t)(y - c.y0) * ancho + (size_t)(c.x0 - ox), 0, (size_t)(c.x1 - c.x0) * sizeof(*suyo));
            bp_mom_componer(M, o->desde, o->n, suyo, ox, ancho, lum, c);
        }
        for (int y = c.y0; y < c.y1; y++) {
            int x0 = c.x0, x1 = c.x1;
            bp_mom_px *s = NULL;
            if (o->tex >= 0) {
                if (!bp_mom_ve(&q, y, &x0, &x1)) continue;
            } else {
                bp_recorte_columnas(&o->recorte, y, y + 1, &x0, &x1);
                if (x0 >= x1) continue;
                s = suyo + (size_t)(y - c.y0) * ancho + (size_t)(x0 - ox);
                bp_mom_recorte_fila(&o->recorte, s, y, x0, x1);
            }
            if (o->lum >= 0) bp_mom_mascara(&m, lum, y, x0, x1);
            bp_mom_fila_modo(est + (size_t)(y - z.y0) * ancho + (size_t)(x0 - ox), s ? NULL : &q, s, o->lum >= 0 ? lum : NULL, o, y, x0, x1);
        }
    }
}

/* ---- Las texturas ---- */

/* Los niveles; como en bp_tex_piramide, lo de fuera es transparente. */
static void bp_mom_piramide(bp_mom_tex *t) {
    int w = t->w, h = t->h;
    for (int l = 1; l < t->niveles; l++) {
        const int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
        const uint16_t *s = t->t[l - 1];
        for (int y = 0; y < h2; y++) {
            for (int x = 0; x < w2; x++) {
                uint32_t a[8] = {2, 2, 2, 2, 2, 2, 2, 2};
                for (int k = 0; k < 4; k++) {
                    const int u = 2 * x + (k & 1), v = 2 * y + (k >> 1);
                    if (u >= w || v >= h) continue;
                    for (int c = 0; c < 8; c++) a[c] += s[((size_t)v * (size_t)w + (size_t)u) * 8u + (size_t)c];
                }
                for (int c = 0; c < 8; c++) t->t[l][((size_t)y * (size_t)w2 + (size_t)x) * 8u + (size_t)c] = (uint16_t)(a[c] >> 2);
            }
        }
        w = w2;
        h = h2;
    }
}

typedef struct bp_mom_tarea_datos {
    const bp_mom *M;
    const bp_mom_tex *t;  /* la que se hace, o NULL: la página */
    const float *fina;    /* una hoja, con t->fino² muestras por téxel sin premultiplicar */
    bp_surface *surf;
    const float *smask;
    float alfa;
    bp_blend_mode bm;
    int e[4], x0, x1;     /* la página en surf, y las columnas de la página que se ven */
    int sig, hasta, tareas;
    float *mem;
    size_t por_tarea;
} bp_mom_tarea_datos;

static void bp_mom_reducir_fila(const bp_mom_tarea_datos *d, int y) {
    const bp_mom_tex *t = d->t;
    const int k = t->fino;
    const size_t w = (size_t)t->w;
    const float peso = 1.0f / (float)(k * k);
    for (int x = 0; x < t->w; x++) {
        bp_mom_px s = {bp_mv(0.0f), bp_mv(0.0f)};
        float opaco = 0.0f; /* lo que cubre el téxel tiene la opacidad de su punto más opaco; lo demás es borde */
        for (int j = 0; j < k; j++) {
            const size_t donde = (((size_t)y * (size_t)k + (size_t)j) * w + (size_t)x) * (size_t)k * 4u;
            for (int i = 0; i < k; i++) {
                float f[4]; /* con memcpy: puede ser el mismo sitio donde se escribe */
                memcpy(f, d->fina + donde + (size_t)i * 4u, sizeof(f));
                const float a = bp_clampf(f[3], 0.0f, 1.0f);
                const bp_mv4 c = bp_mv_min(bp_mv_max((bp_mv4){f[0], f[1], f[2], 1.0f}, bp_mv(0.0f)), bp_mv(1.0f));
                s.p += c * a;
                s.q += c * c * a;
                opaco = bp_mom_mayor(opaco, a);
            }
        }
        s.p *= peso;
        s.q *= peso;
        s.q[3] = s.p[3] * opaco;
        bp_mom_poner(t->t[0] + ((size_t)y * w + (size_t)x) * 8u, &s);
    }
}

/* Una fila de píxeles de la página: sus muestras, y su media sobre lo que hay. */
static void bp_mom_pagina_fila(const bp_mom_tarea_datos *d, bp_mom_px *est, float *lum, int y) {
    const bp_mom *M = d->M;
    const bp_mom_op *o = &M->ops[0];
    const int s = M->s, ox = d->x0 * s;
    const size_t ancho = (size_t)(d->x1 - d->x0) * (size_t)s;
    memset(est, 0, ancho * (size_t)s * sizeof(*est));
    const bp_mom_zona z = {ox > o->x0 ? ox : o->x0, y * s, d->x1 * s < o->x1 ? d->x1 * s : o->x1, (y + 1) * s};
    bp_mom_componer(M, o->desde, o->n, est, ox, ancho, lum, z);
    float *g = (float *)(void *)est; /* aquí mismo: cada punto ocupa ahora la mitad */
    for (int j = 0; j < s; j++) {
        int x0 = z.x0, x1 = z.x1;
        bp_mom_px *f = est + (size_t)j * ancho;
        bp_recorte_columnas(&o->recorte, y * s + j, y * s + j + 1, &x0, &x1);
        if (x0 < x1) bp_mom_recorte_fila(&o->recorte, f + (x0 - ox), y * s + j, x0, x1);
        for (int x = 0; x < (int)ancho; x++, g += 4) {
            const bp_mv4 p = f[x].p;
            const float a = x + ox >= x0 && x + ox < x1 && p[3] > 1e-6f ? p[3] : 0.0f, i = a > 0.0f ? 1.0f / a : 0.0f;
            for (int c = 0; c < 3; c++) g[c] = bp_clampf(p[c] * i, 0.0f, 1.0f);
            g[3] = bp_mom_menor(a, 1.0f);
        }
    }
    bp_componer_media(d->surf, (const float *)(const void *)est, (int)ancho, s, d->x0 + d->e[0], y + d->e[1], 0, d->x1 - d->x0, d->smask, d->alfa, d->bm);
}

static void *bp_mom_tarea(void *arg) {
    bp_mom_tarea_datos *d = *(bp_mom_tarea_datos **)arg;
    const bp_mom_tex *t = d->t;
    const int paso = t ? BP_MOM_FILAS : 1;
    float *lum = d->mem ? d->mem + (size_t)__atomic_fetch_add(&d->tareas, 1, __ATOMIC_RELAXED) * d->por_tarea : NULL;
    for (;;) {
        const int y0 = __atomic_fetch_add(&d->sig, paso, __ATOMIC_RELAXED);
        if (y0 >= d->hasta) return NULL;
        const int y1 = y0 + paso < d->hasta ? y0 + paso : d->hasta;
        if (d->fina) {
            for (int y = y0; y < y1; y++) bp_mom_reducir_fila(d, y);
            continue;
        }
        if (!t) {
            bp_mom_pagina_fila(d, (bp_mom_px *)(void *)(lum + (((size_t)(d->x1 - d->x0) * (size_t)d->M->s + 3u) & ~(size_t)3u)), lum, y0);
            continue;
        }
        const size_t w = (size_t)t->w, n = (size_t)(y1 - y0) * w;
        bp_mom_px *est = (bp_mom_px *)(void *)(lum + w);
        memset(est, 0, n * sizeof(*est));
        bp_mom_componer(d->M, t->desde, t->n, est, 0, w, lum, (bp_mom_zona){0, y0, t->w, y1});
        for (size_t i = 0; i < n; i++) bp_mom_poner(t->t[0] + ((size_t)y0 * w + i) * 8u, &est[i]);
    }
}

static bool bp_mom_lanzar(bp_mom_tarea_datos *d, int num_threads) {
    const int paso = d->t ? BP_MOM_FILAS : 1;
    int nt = (d->hasta - d->sig + paso - 1) / paso;
    if (nt > num_threads) nt = num_threads;
    if (nt > BP_MOM_TAREAS) nt = BP_MOM_TAREAS;
    if (nt < 1) nt = 1;
    if (!d->fina) {
        const size_t w = d->t ? (size_t)d->t->w : (size_t)(d->x1 - d->x0) * (size_t)d->M->s;
        const size_t filas = d->t ? BP_MOM_FILAS : (size_t)d->M->s * (BP_MOM_DENTRO + 1u);
        d->por_tarea = ((w + 3u) & ~(size_t)3u) + w * filas * 8u;
        d->mem = (float *)bp_malloc_grande((size_t)nt * d->por_tarea * sizeof(float));
        if (!d->mem) return false;
    }
    bp_mom_tarea_datos *v[BP_MOM_TAREAS];
    for (int i = 0; i < nt; i++) v[i] = d;
    bp_v4_lanzar(bp_mom_tarea, v, sizeof(v[0]), nt);
    free(d->mem);
    return true;
}

/* ¿Depende esta hoja solo del fichero? De las mallas ya dibujadas y de los perfiles ICC se acuerda el documento, y lo que cuesta leerlos y lo
 * que sale cambian de una vez a otra: solo valen sombreados de función, de eje y radiales, y los colores de dispositivo. */
static bool bp_mom_colores(const bp_val *cs) {
    return bp_val_is_name(cs, "DeviceRGB") || bp_val_is_name(cs, "DeviceGray") || bp_val_is_name(cs, "DeviceCMYK");
}
static bool bp_mom_sin_guardar(bp_doc *doc, bp_arena *arena, const bp_val *res) {
    const bp_val *d = res ? bp_dict_get_resolved(doc, arena, res, "ColorSpace") : NULL;
    for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len; i++) {
        if (!bp_mom_colores(bp_resolve(doc, arena, d->u.dict.kvs[i].val))) return false;
    }
    d = res ? bp_dict_get_resolved(doc, arena, res, "Shading") : NULL;
    for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len; i++) {
        const bp_val *x = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
        if (!x || x->type != BP_VAL_DICT || !bp_mom_colores(bp_dict_get_resolved(doc, arena, x, "ColorSpace"))) return false;
    }
    return true;
}

/* La hoja q, o solo su objeto, en fw × fh puntos sin premultiplicar, o NULL: sin memoria o, si *leida queda en false, porque no vale. Cada vez
 * lo lee todo de nuevo, con su cuenta, su arena y sin nada de lo que el documento o la página recuerdan: así lee lo mismo al probarla que al
 * pintarla, la primera vez que la segunda, y no gasta de lo de la página, que una ventana que no ve el grupo no gastaría. */
static float *bp_mom_dibujar_hoja(bp_doc *doc, const bp_mom_nodo *q, int objeto, int fw, int fh, int num_threads, bool *leida) {
    float *fina = (float *)bp_calloc_grande((size_t)fw * (size_t)fh * 4u, sizeof(float));
    *leida = true;
    if (!fina) return NULL;
    const double ex = fw / (q->caja[2] - q->caja[0]), ey = fh / (q->caja[3] - q->caja[1]);
    bp_surface fs = {fw, fh, fina, false, NULL, (float)BP_FORM_MUESTRAS};
    bp_herencia her;
    if (objeto >= 0) { /* solo ese, opaco: la opacidad y la fusión, al componerlo */
        memset(&her, 0, sizeof(her));
        bp_gstate_init_default(&her.gs, bp_mat_identity());
        her.patron = her.patron_trz = bp_mat_identity();
        her.capa = objeto + 1;
    }
    bp_mom_frio f;
    bp_mom_abrir(doc, &f, BP_MOM_GASTO);
    *leida = bp_mom_sin_guardar(doc, &f.arena, q->res);
    if (*leida) {
        const bp_vt_cajas cajas = bp_vt_aparte(&fs);
        const bp_vt_medidas ventana = bp_vt_entrar(NULL); /* sus matrices no son de la ventana, aunque alguna sea igual */
        bp_her_semilla = objeto >= 0 ? &her : NULL;
        bp_exec_content_stream(doc, &f.arena, q->datos, q->bytes, q->res, (bp_mat){ex, 0.0, 0.0, -ey, -q->caja[0] * ex, q->caja[3] * ey}, &fs, num_threads, 1);
        bp_her_semilla = NULL;
        bp_vt = ventana;
        bp_vt_volver(&cajas);
    }
    const bool cabe = bp_mom_cerrar(doc, &f);
    *leida = *leida && cabe;
    if (*leida) return fina;
    free(fina);
    return NULL;
}

static bool bp_mom_dibujar_textura(bp_doc *doc, bp_mom *M, bp_mom_tex *t, int num_threads) {
    bp_mom_tarea_datos d = {.M = M, .t = t, .hasta = t->h};
    float *fina = NULL;
    bool leida; /* si no, como sin memoria: al probarla se leyó lo mismo */
    if (!t->n && !(fina = bp_mom_dibujar_hoja(doc, &M->nodos[t->nodo], t->objeto, t->w * t->fino, t->h * t->fino, num_threads, &leida))) return false;
    /* Con una muestra por texel ocupan lo mismo, y cada texel se escribe donde estaba su muestra. */
    const bool ahi = fina && t->fino == 1 && t->bytes == (size_t)t->w * (size_t)t->h * 4u * sizeof(float);
    t->t[0] = ahi ? (uint16_t *)(void *)fina : (uint16_t *)bp_malloc_grande(t->bytes);
    d.fina = fina;
    bool si = t->t[0] != NULL;
    for (int l = 1, a = t->w, b = t->h; si && l < t->niveles; l++, a = (a + 1) / 2, b = (b + 1) / 2) t->t[l] = t->t[l - 1] + (size_t)a * (size_t)b * 8u;
    si = si && bp_mom_lanzar(&d, num_threads);
    if (!ahi) free(fina);
    if (si) bp_mom_piramide(t);
    return si;
}

/* ---- ¿Vale la cuenta en este grupo? ----
 *
 * La cuenta supone que, por debajo de cada punto donde se compone, el fondo no sabe nada de la fuente. Si son el mismo dibujo, aunque sea en
 * otro objeto, en espejo, corrido o varios niveles más abajo, lo saben todo: |a − a| es 0 y no lo que varía a. Mirar objetos y matrices no
 * basta, así que se prueba: en cada formulario que coloca otros se toman puntos repartidos, y en cada uno se compone de verdad, bajando hasta
 * las hojas. Con los mismos puntos se hace la cuenta con media y varianza y la de solo medias, que es la de siempre. Si la
 * primera acierta bastante menos en algún sitio, o algo menos en el conjunto de un formulario, o no gana
 * nada en el del grupo, este se dibuja como siempre.
 *
 * Los puntos salen del documento y del plan, no del reloj ni de lo dibujado. */
#define BP_MOM_MUCHO (8.0f / 255.0f) /* cuánto menos acierta la cuenta en un sitio: con esto no vale, */
#define BP_MOM_PEOR (3.0f / 255.0f)  /* y con esto tampoco, si además en todo el formulario */
#define BP_MOM_MEDIA (0.5f / 255.0f) /* acierta esto menos, de media */
#define BP_MOM_MENUDO 0.5 /* entre puntos vecinos de una hoja, de media en una zona, respecto a lo que varía en ella: rayas de cuatro puntos */

typedef struct bp_mom_hoja {
    int nodo, objeto, w, h;
    uint8_t *px;
} bp_mom_hoja;
/* Dónde se mira: unas cuantas partes del formulario, en su espacio. */
typedef struct bp_mom_sitio {
    int nodo;
    double r[4];
    bool rejilla;
    float con, sin; /* lo que se equivocan en él la cuenta con varianza y la de solo medias */
} bp_mom_sitio;
/* Lo que hay bajo un formulario, y de qué copia suya viene. */
typedef struct bp_mom_cruce {
    int nodo, copia, nivel;
    double r[4];
    bp_mat m;
} bp_mom_cruce;
typedef struct bp_mom_prueba {
    const bp_mom *M;
    bp_mom_hoja *hojas;
    int n, sig, mal, sitios;
    int64_t pasos; /* las copias que se han mirado, y mientras se mira las que ha tomado cada hilo: si pasan de M->pasos, no vale */
    int peor[BP_FJ_OBJETOS]; /* si en algún sitio del formulario acierta menos */
    bp_mom_sitio sitio[BP_FJ_OBJETOS * (BP_MOM_ZONAS * BP_MOM_ZONAS + BP_MOM_SOLAPES)];
    bp_mom_cruce cruce[BP_MOM_CRUCES];
    int hoja[BP_MOM_COPIAS];   /* la de cada copia */
    int mascara[BP_MOM_COPIAS]; /* y la de su máscara, si es una hoja; si no, −1 */
    bp_mat inv[BP_MOM_COPIAS], minv[BP_MOM_COPIAS];
} bp_mom_prueba;

/* Un punto: todo él del mismo color y opacidad. */
static inline bp_mv4 bp_mom_liso(bp_mv4 p) { return p[3] > 1e-6f ? p * p * (bp_mv4){1.0f / p[3], 1.0f / p[3], 1.0f / p[3], 1.0f} : bp_mv(0.0f); }

static bp_mv4 bp_mom_punto_hoja(const bp_mom *M, const bp_mom_hoja *h, double x, double y) {
    const double *c = M->nodos[h->nodo].caja, u = (x - c[0]) / (c[2] - c[0]) * h->w, v = (c[3] - y) / (c[3] - c[1]) * h->h;
    if (!(u >= 0.0 && v >= 0.0 && u < h->w && v < h->h)) return bp_mv(0.0f);
    const uint8_t *p = h->px + ((size_t)v * (size_t)h->w + (size_t)u) * 4u;
    return (bp_mv4){p[0], p[1], p[2], p[3]} * (1.0f / 255.0f);
}
/* Otra copia que se mira, si no se han agotado; *pasos, las que le quedan a este hilo del último tramo. Lo que tienen a medio usar no llega a
 * BP_MOM_TAREAS tramos: aquí solo se corta si ya se ha pasado, y el recuento justo se hace al acabar, haya los hilos que haya. */
static __attribute__((noinline)) bool bp_mom_otro_tramo(bp_mom_prueba *t, int *pasos) {
    *pasos = -1;
    if (__atomic_load_n(&t->mal, __ATOMIC_RELAXED)) return false;
    if ((double)__atomic_fetch_add(&t->pasos, BP_MOM_TRAMO, __ATOMIC_RELAXED) > t->M->pasos + (double)BP_MOM_TAREAS * BP_MOM_TRAMO) {
        __atomic_store_n(&t->mal, 1, __ATOMIC_RELAXED);
        return false;
    }
    *pasos = BP_MOM_TRAMO - 1;
    return true;
}
static inline bool bp_mom_paso(bp_mom_prueba *t, int *pasos) { return --*pasos >= 0 || bp_mom_otro_tramo(t, pasos); }
static bp_mv4 bp_mom_punto(bp_mom_prueba *t, int nodo, double x, double y, int *pasos);
/* El nodo, o la hoja que ya está dibujada, en el punto (x, y) de quien lo coloca, que va a su espacio con inv. */
static bp_mv4 bp_mom_punto_en(bp_mom_prueba *t, int nodo, int hoja, bp_mat inv, double x, double y, int *pasos) {
    const double *b = t->M->nodos[nodo].caja;
    double u, v;
    bp_mat_apply(inv, x, y, &u, &v);
    if (!bp_mom_paso(t, pasos) || !(u >= b[0] && u < b[2] && v > b[1] && v <= b[3])) return bp_mv(0.0f);
    return hoja >= 0 ? bp_mom_punto_hoja(t->M, &t->hojas[hoja], u, v) : bp_mom_punto(t, nodo, u, v, pasos);
}
/* La copia k, y en *lum lo que deja pasar ahí su máscara, haya copia o no: es lo que se promedia al dibujar. */
static bp_mv4 bp_mom_punto_copia(bp_mom_prueba *t, int k, double x, double y, float *lum, int *pasos) {
    const bp_mom_copia *c = &t->M->copias[k];
    *lum = c->mascara < 0 ? 1.0f : bp_clampf(bp_mv_luz(bp_mom_punto_en(t, c->mascara, t->mascara[k], t->minv[k], x, y, pasos)), 0.0f, 1.0f);
    return bp_mom_punto_en(t, c->nodo, t->hoja[k], t->inv[k], x, y, pasos);
}
static bp_mv4 bp_mom_punto(bp_mom_prueba *t, int nodo, double x, double y, int *pasos) {
    const bp_mom_nodo *q = &t->M->nodos[nodo];
    bp_mom_px b = {bp_mv(0.0f), bp_mv(0.0f)};
    for (int k = q->desde; k < q->desde + q->n && *pasos >= 0; k++) {
        float lum;
        const bp_mv4 p = bp_mom_punto_copia(t, k, x, y, &lum, pasos);
        if (!(p[3] > 0.0f)) continue;
        bp_mom_componer_px(&b, p, bp_mom_liso(p), t->M->copias[k].alfa * lum, t->M->copias[k].bm);
        b.q = bp_mom_liso(b.p);
    }
    return b.p;
}

static inline uint32_t bp_mom_mezcla(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

/* Los sitios del nodo i: una rejilla, y los solapes que por pequeños podrían quedar entre los puntos de la rejilla. Un solape es de dos cosas
 * que vienen de copias distintas; con más de BP_MOM_SOLAPES, algunos repartidos. */
static void bp_mom_sitios(bp_mom_prueba *t, int i) {
    const bp_mom *M = t->M;
    const double *c = M->nodos[i].caja, *u = M->nodos[i].parche, w = c[2] - c[0], h = c[3] - c[1];
    for (int k = 0; k < BP_MOM_ZONAS * BP_MOM_ZONAS; k++) {
        const int x = k % BP_MOM_ZONAS, y = k / BP_MOM_ZONAS;
        t->sitio[t->sitios++] = (bp_mom_sitio){i, {c[0] + w * x / BP_MOM_ZONAS, c[1] + h * y / BP_MOM_ZONAS, c[0] + w * (x + 1) / BP_MOM_ZONAS, c[1] + h * (y + 1) / BP_MOM_ZONAS}, true, 0.0f, 0.0f};
    }
    int n = 0;
    bp_mom_cruce *v = t->cruce;
    for (int j = -1; j < n; j++) { /* primero las de arriba: v es también la cola */
        if (j >= 0 && (v[j].nivel == BP_MOM_NIVELES || n + M->nodos[v[j].nodo].n > BP_MOM_CRUCES)) continue;
        const bp_mom_nodo *q = &M->nodos[j < 0 ? i : v[j].nodo];
        const int nivel = j < 0 ? 1 : v[j].nivel + 1;
        for (int k = q->desde; k < q->desde + q->n && n < BP_MOM_CRUCES; k++) {
            const bp_mom_copia *o = &M->copias[k];
            const double *b = M->nodos[o->nodo].caja, *de = j < 0 ? c : v[j].r;
            bp_mom_cruce z = {o->nodo, j < 0 ? k : v[j].copia, nivel, {1e30, 1e30, -1e30, -1e30}, j < 0 ? o->m : bp_mat_mul(o->m, v[j].m)};
            if (o->objeto > 0) continue; /* con el primero basta */
            for (int e = 0; e < 4; e++) {
                double x, y;
                bp_mat_apply(z.m, b[e & 1 ? 2 : 0], b[e & 2 ? 3 : 1], &x, &y);
                z.r[0] = fmin(z.r[0], x), z.r[1] = fmin(z.r[1], y), z.r[2] = fmax(z.r[2], x), z.r[3] = fmax(z.r[3], y);
            }
            for (int e = 0; e < 4; e++) z.r[e] = e < 2 ? fmax(z.r[e], de[e]) : fmin(z.r[e], de[e]);
            if (z.r[0] < z.r[2] && z.r[1] < z.r[3]) v[n++] = z;
        }
    }
    const double poco = 16.0 * fabs(u[0] * u[3] - u[1] * u[2]), mucho = 4.0 * w * h / (BP_MOM_ZONAS * BP_MOM_ZONAS);
    int hay = 0, paso = 1;
    for (int vez = 0; vez < 2; vez++) {
        int k = 0;
        for (int a = 0; a < n; a++) {
            for (int b = a + 1; b < n; b++) {
                if (v[a].copia == v[b].copia) continue;
                const bp_mom_sitio z = {i, {fmax(v[a].r[0], v[b].r[0]), fmax(v[a].r[1], v[b].r[1]), fmin(v[a].r[2], v[b].r[2]), fmin(v[a].r[3], v[b].r[3])}, false, 0.0f, 0.0f};
                const double x = z.r[2] - z.r[0], y = z.r[3] - z.r[1];
                if (!(x > 0.0 && y > 0.0 && x * y >= poco && x * y <= mucho)) continue;
                if (vez && k % paso == 0) t->sitio[t->sitios++] = z;
                k++;
            }
        }
        hay = k;
        paso = (hay + BP_MOM_SOLAPES - 1) / BP_MOM_SOLAPES;
        if (!hay) return;
    }
}

/* Uno de esos sitios, con tantos parches y puntos: cuánto más se equivoca la cuenta que la de siempre. */
static float bp_mom_probar_sitio(bp_mom_prueba *t, int sitio, int parches, int puntos) {
    const int nodo = t->sitio[sitio].nodo;
    const double *z0 = t->sitio[sitio].r;
    const bp_mom *M = t->M;
    const bp_mom_nodo *q = &M->nodos[nodo];
    const double *u = q->parche;
    const float peso = 1.0f / (float)puntos;
    bp_mv4 dm = bp_mv(0.0f), ds = bp_mv(0.0f);
    int pasos = 0;
    for (int i = 0; i < parches; i++) {
        const uint32_t a = bp_mom_mezcla((uint32_t)((sitio * BP_MOM_PARCHES_BIEN + i) * 4 + 1)), b = bp_mom_mezcla(a), g = bp_mom_mezcla(b);
        const double x = z0[0] + (z0[2] - z0[0]) * (a * 0x1p-32), y = z0[1] + (z0[3] - z0[1]) * (b * 0x1p-32);
        double px[BP_MOM_PUNTOS_BIEN], py[BP_MOM_PUNTOS_BIEN];
        bp_mom_px v[BP_MOM_PUNTOS_BIEN] = {0}, m = {bp_mv(0.0f), bp_mv(0.0f)}, s = m;
        for (int k = 0; k < puntos; k++) { /* repartidos por la sucesión del número plástico, desde un sitio cualquiera */
            const double e = (uint32_t)(g + (uint32_t)k * 3242174889u) * 0x1p-32 - 0.5, f = (uint32_t)(a + (uint32_t)k * 2447445414u) * 0x1p-32 - 0.5;
            px[k] = x + u[0] * e + u[2] * f;
            py[k] = y + u[1] * e + u[3] * f;
        }
        for (int k = q->desde; k < q->desde + q->n; k++) {
            const bp_mom_copia *o = &M->copias[k];
            bp_mom_px r = {bp_mv(0.0f), bp_mv(0.0f)};
            float lum = 0.0f;
            for (int j = 0; j < puntos; j++) {
                float l;
                const bp_mv4 p = bp_mom_punto_copia(t, k, px[j], py[j], &l, &pasos), z = bp_mom_liso(p);
                r.p += p;
                r.q += z;
                lum += l;
                if (!(p[3] > 0.0f)) continue;
                bp_mom_componer_px(&v[j], p, z, o->alfa * l, o->bm);
                v[j].q = bp_mom_liso(v[j].p);
            }
            if (pasos < 0) return 0.0f; /* ya no vale */
            if (!(r.p[3] > 0.0f)) continue;
            r.p *= peso;
            r.q *= peso;
            lum *= o->alfa * peso;
            bp_mom_componer_px(&m, r.p, r.q, lum, o->bm);
            bp_mom_componer_px(&s, r.p, bp_mom_liso(r.p), lum, o->bm);
            s.q = bp_mom_liso(s.p);
        }
        bp_mv4 z = bp_mv(0.0f);
        for (int j = 0; j < puntos; j++) z += v[j].p;
        z *= peso;
        dm += m.p - z;
        ds += s.p - z;
    }
    __atomic_fetch_sub(&t->pasos, pasos, __ATOMIC_RELAXED);
    float peor = 0.0f, antes = 0.0f;
    for (int k = 0; k < 4; k++) {
        peor = bp_mom_mayor(peor, fabsf(dm[k]) / (float)parches);
        antes = bp_mom_mayor(antes, fabsf(ds[k]) / (float)parches);
    }
    t->sitio[sitio].con = peor;
    t->sitio[sitio].sin = antes;
    return peor - antes;
}

static void *bp_mom_probar_zonas(void *arg) {
    bp_mom_prueba *t = *(bp_mom_prueba **)arg;
    for (;;) {
        const int i = __atomic_fetch_add(&t->sig, 1, __ATOMIC_RELAXED);
        if (i >= t->sitios || __atomic_load_n(&t->mal, __ATOMIC_RELAXED)) return NULL;
        float d = bp_mom_probar_sitio(t, i, BP_MOM_PARCHES, BP_MOM_PUNTOS);
        if (d > BP_MOM_PEOR) d = bp_mom_probar_sitio(t, i, BP_MOM_PARCHES_BIEN, BP_MOM_PUNTOS_BIEN);
        if (d > BP_MOM_PEOR) __atomic_store_n(&t->peor[t->sitio[i].nodo], 1, __ATOMIC_RELAXED);
        if (d > BP_MOM_MUCHO) __atomic_store_n(&t->mal, 1, __ATOMIC_RELAXED);
    }
}

/* ¿Tiene la hoja detalle del tamaño de sus puntos? Entonces, corrida menos de un punto parece otra, y los puntos no dicen si es la misma. */
static bool bp_mom_menuda(const bp_mom_hoja *h) {
    const int zw = (h->w + BP_MOM_ZONAS - 1) / BP_MOM_ZONAS, zh = (h->h + BP_MOM_ZONAS - 1) / BP_MOM_ZONAS;
    const size_t fila = (size_t)h->w * 4u;
    for (int z = 0; z < BP_MOM_ZONAS * BP_MOM_ZONAS; z++) {
        const int x0 = z % BP_MOM_ZONAS * zw, y0 = z / BP_MOM_ZONAS * zh, x1 = x0 + zw < h->w ? x0 + zw : h->w, y1 = y0 + zh < h->h ? y0 + zh : h->h;
        uint64_t a[4] = {0}, b[4] = {0}, m[4] = {0}, v[4] = {0}; /* al de la derecha y al de abajo, en cada canal */
        for (int y = y0; y < y1; y++) {
            uint32_t c[4] = {0}, d[4] = {0}, e[4] = {0}, f[4] = {0};
            const uint8_t *p = h->px + (size_t)y * fila;
            for (int x = x0; x < x1; x++) {
                const uint8_t *q = p + (size_t)x * 4u, *r = x + 1 < h->w ? q + 4 : q, *s = y + 1 < h->h ? q + fila : q;
                for (int k = 0; k < 4; k++) {
                    c[k] += (uint32_t)abs(q[k] - r[k]);
                    d[k] += (uint32_t)abs(q[k] - s[k]);
                    e[k] += q[k];
                    f[k] += (uint32_t)q[k] * q[k];
                }
            }
            for (int k = 0; k < 4; k++) a[k] += c[k], b[k] += d[k], m[k] += e[k], v[k] += f[k];
        }
        const double n = x1 > x0 && y1 > y0 ? (double)(x1 - x0) * (y1 - y0) : 1.0;
        for (int k = 0; k < 4; k++) {
            const double salto = (double)(a[k] > b[k] ? a[k] : b[k]) / n, var = (double)v[k] / n - (double)m[k] / n * ((double)m[k] / n);
            if (salto > 1.0 && salto * salto > BP_MOM_MENUDO * BP_MOM_MENUDO * var) return true;
        }
    }
    return false;
}

/* La hoja, con los puntos con que se va a dibujar en su textura mayor, o −1 si no se puede. */
static int bp_mom_prueba_hoja(bp_doc *doc, bp_mom_prueba *t, int nodo, int objeto, int num_threads) {
    const bp_mom *M = t->M;
    if (M->nodos[nodo].n) return -1;
    for (int i = 0; i < t->n; i++) {
        if (t->hojas[i].nodo == nodo && t->hojas[i].objeto == objeto) return i;
    }
    bp_mom_hoja h = {nodo, objeto, 0, 0, NULL};
    for (int i = 0; i < M->ntex; i++) {
        const bp_mom_tex *x = &M->tex[i];
        if (x->nodo == nodo && x->objeto == objeto && x->w * x->fino * x->h * x->fino > h.w * h.h) h.w = x->w * x->fino, h.h = x->h * x->fino;
    }
    if (!h.w) h.w = h.h = BP_MOM_LADO; /* de las que no se ven en la página */
    const size_t n = (size_t)h.w * (size_t)h.h;
    bool leida = false;
    float *f = t->n < BP_MOM_TEXTURAS ? bp_mom_dibujar_hoja(doc, &M->nodos[nodo], objeto, h.w, h.h, num_threads, &leida) : NULL;
    if (f && (h.px = (uint8_t *)bp_malloc_grande(n * 4u))) {
        for (size_t i = 0; i < n; i++) {
            const float a = bp_clampf(f[i * 4u + 3u], 0.0f, 1.0f);
            for (int k = 0; k < 4; k++) h.px[i * 4u + (size_t)k] = (uint8_t)(255.0f * a * (k < 3 ? bp_clampf(f[i * 4u + (size_t)k], 0.0f, 1.0f) : 1.0f) + 0.5f);
        }
    }
    free(f);
    if (!h.px) {
        if (leida) bp_pintura_dudosa();
        t->mal = 1;
        return -1;
    }
    if (bp_mom_menuda(&h)) t->mal = 1;
    t->hojas[t->n] = h;
    return t->n++;
}

static bool bp_mom_vale(bp_doc *doc, const bp_mom *M, int num_threads) {
    bp_mom_prueba *t = (bp_mom_prueba *)calloc(1, sizeof(*t));
    bp_mom_hoja *hojas = (bp_mom_hoja *)calloc(BP_MOM_TEXTURAS, sizeof(*hojas));
    bool si = t && hojas;
    if (!si) bp_pintura_dudosa();
    if (si) {
        t->M = M;
        t->hojas = hojas;
        for (int k = 0; k < M->nc && !t->mal; k++) {
            const bp_mom_copia *c = &M->copias[k];
            t->hoja[k] = bp_mom_prueba_hoja(doc, t, c->nodo, c->objeto, num_threads);
            t->mascara[k] = c->mascara >= 0 ? bp_mom_prueba_hoja(doc, t, c->mascara, -1, num_threads) : -1;
            if (!bp_mat_invert(c->m, &t->inv[k]) || (c->mascara >= 0 && !bp_mat_invert(c->mm, &t->minv[k]))) t->mal = 1; /* no ocupa nada */
        }
        for (int i = 0; i < M->nn; i++) {
            if (M->nodos[i].n > 1 && M->nodos[i].parche[0] * M->nodos[i].parche[3] != M->nodos[i].parche[1] * M->nodos[i].parche[2]) bp_mom_sitios(t, i);
        }
        bp_mom_prueba *v[BP_MOM_TAREAS];
        int nt = num_threads < 1 ? 1 : num_threads > BP_MOM_TAREAS ? BP_MOM_TAREAS : num_threads;
        for (int i = 0; i < nt; i++) v[i] = t;
        if (!t->mal) bp_v4_lanzar(bp_mom_probar_zonas, v, sizeof(v[0]), nt);
        float d[BP_FJ_OBJETOS] = {0.0f}, todo = 0.0f; /* y en el conjunto ha de ganar: si ya salía bien, como siempre */
        for (int i = 0; i < t->sitios; i++) {
            const float a = t->sitio[i].con, b = t->sitio[i].sin;
            todo += b * b - a * a;
            if (t->sitio[i].rejilla) d[t->sitio[i].nodo] += a - b;
        }
        si = !t->mal && (double)t->pasos <= M->pasos && todo > 0.0f;
        for (int i = 0; i < M->nn; i++) si = si && !(t->peor[i] && d[i] > BP_MOM_MEDIA * BP_MOM_ZONAS * BP_MOM_ZONAS);
        for (int i = 0; i < t->n; i++) free(hojas[i].px);
    }
    free(hojas);
    free(t);
    return si;
}

/* Pinta en surf el grupo del plan M. */
static void bp_mom_pintar(bp_doc *doc, bp_mom *M, const float *smask_lum, const uint8_t *clip_mask, float alpha, bp_blend_mode bm, bp_surface *surf,
                          int num_threads) {
    bp_mom_tarea_datos d = {.M = M, .surf = surf, .smask = smask_lum, .alfa = alpha, .bm = bm};
    bp_vt_entera(surf, d.e);
    const bp_mom_op *o = &M->ops[0];
    const int s = M->s, x0 = o->x0 / s, y0 = o->y0 / s, x1 = (o->x1 + s - 1) / s, y1 = (o->y1 + s - 1) / s;
    d.x0 = x0 > -d.e[0] ? x0 : -d.e[0];
    d.x1 = x1 < surf->w - d.e[0] ? x1 : surf->w - d.e[0];
    d.sig = y0 > -d.e[1] ? y0 : -d.e[1];
    d.hasta = y1 < surf->h - d.e[1] ? y1 : surf->h - d.e[1];
    if (d.x0 >= d.x1 || d.sig >= d.hasta || !(alpha > 1e-7f)) return;
    float *lum = NULL;
    if (clip_mask) {
        lum = bp_form_lum_caja(smask_lum, clip_mask, surf->w, surf->h, d.x0 + d.e[0], d.sig + d.e[1], d.x1 + d.e[0], d.hasta + d.e[1], num_threads);
        if (!lum) return;
        d.smask = lum;
    }
    bool si = true;
    double hay = 0.0;
    for (int i = 0; i < M->ntex; i++) M->tex[i].quedan = M->tex[i].usos;
    for (int i = 0; si && i < M->nt; i++) {
        bp_mom_tex *t = &M->tex[M->orden[i]];
        if (!t->usos) continue;
        si = bp_mom_dibujar_textura(doc, M, t, num_threads);
        bp_mom_gastar(M, t->desde, t->n, &hay);
    }
    si = si && bp_mom_lanzar(&d, num_threads);
    free(lum);
    for (int i = 0; i < M->ntex; i++) {
        free(M->tex[i].t[0]);
        M->tex[i].t[0] = NULL;
    }
    if (!si) bp_pintura_perdida(); /* la página se repite sin esto (bp_pagina_hacer) */
}

/* Del grupo a los píxeles de la página. En una ventana la matriz trae otro redondeo: hasta aquí llega el de las dos. */
static bp_mat bp_mom_total(bp_mat matriz, bp_mat ctm, const int e[4]) {
    bp_mat m = bp_vt_producto(matriz, ctm, false);
    double *const c[6] = {&m.a, &m.b, &m.c, &m.d, &m.e, &m.f};
    m.e -= e[0];
    m.f -= e[1];
    for (int k = 0; k < 6; k++) *c[k] = rint(*c[k] * (k < 4 ? 0x1p32 : 0x1p16)) * (k < 4 ? 0x1p-32 : 0x1p-16);
    return m;
}

/* Del grupo de /Matrix matriz a los píxeles de la página entera, con sus medidas y no con las de lo que se pinta: con esta se decide. cm: lo que
 * lleva puesto el contenido de la página, en sus puntos. De cada escala se dejan 30 bits, para que las copias iguales lo sean aunque se haya
 * llegado a ellas por otras cuentas; contados desde un poco más que el mayor, y una potencia de dos no cambia cuáles. */
static bp_mat bp_mom_decide(bp_mat matriz, bp_mat cm) {
    bp_mat m = bp_mat_mul(matriz, cm);
    if (!bp_mat_razonable(m, 1e15)) return (bp_mat){0}; /* no vale: no ocupa nada */
    double *const c[4] = {&m.a, &m.b, &m.c, &m.d};
    int n = 0;
    frexp(1.07 * fmax(fmax(fabs(m.a), fabs(m.b)), fmax(fabs(m.c), fabs(m.d))), &n);
    for (int k = 0; k < 4; k++) *c[k] = ldexp(rint(ldexp(*c[k], 30 - n)), n - 30);
    return bp_mat_mul(m, bp_mom_pagina.entera);
}

/* ¿No hay en los recursos res nada que dibuje formularios por su cuenta? Ni patrones de mosaico, ni máscaras suaves, ni fuentes Type 3.
 * Tampoco /AIS, que cambia lo que es la opacidad de los que vienen. */
static bool bp_mom_sin_mas(bp_doc *doc, bp_arena *arena, const bp_val *res) {
    static const char *const clases[] = {"Pattern", "ExtGState", "Font"};
    bool si = res && res->type == BP_VAL_DICT;
    for (int k = 0; si && k < 3; k++) {
        const bp_val *d = bp_dict_get_resolved(doc, arena, res, clases[k]);
        for (int i = 0; si && d && d->type == BP_VAL_DICT && i < d->u.dict.len; i++) {
            const bp_val *x = bp_resolve(doc, arena, d->u.dict.kvs[i].val), *m = NULL;
            if (k == 0) si = x && x->type != BP_VAL_STREAM;
            else if (k == 1) si = !x || ((!(m = bp_dict_get_resolved(doc, arena, x, "SMask")) || m->type == BP_VAL_NAME) && !bp_dict_get(x, "AIS"));
            else si = !bp_val_is_name(bp_dict_get_resolved(doc, arena, x, "Subtype"), "Type3");
        }
    }
    return si;
}

/* ¿Es seguro que ni el formulario num ni los que lleva dentro son grupos de los que gastan (bp_fj_fusiona, y otros formularios)? */
static bool bp_mom_ajeno(bp_doc *doc, int num) {
    bp_mom_frio f;
    bp_mom_abrir(doc, &f, BP_FJ_GASTO);
    int cola[BP_FJ_OBJETOS] = {num}, n = 1;
    bool si = true;
    for (int i = 0; si && i < n; i++) {
        bp_val ref = {.type = BP_VAL_REF, .u.ref = {cola[i], 0}};
        const bp_val *x = bp_resolve(doc, &f.arena, &ref), *res = x && x->type == BP_VAL_STREAM ? bp_dict_get_resolved(doc, &f.arena, x->u.stream.dict, "Resources") : NULL;
        si = bp_mom_sin_mas(doc, &f.arena, res);
        const bp_val *d = si ? bp_dict_get_resolved(doc, &f.arena, res, "XObject") : NULL;
        int funde = -1; /* sin mirar: si solo lleva imágenes, da igual */
        for (int k = 0; si && d && d->type == BP_VAL_DICT && k < d->u.dict.len; k++) {
            x = bp_resolve(doc, &f.arena, d->u.dict.kvs[k].val);
            if (x && x->type == BP_VAL_STREAM && bp_val_is_name(bp_dict_get_resolved(doc, &f.arena, x->u.stream.dict, "Subtype"), "Image")) continue;
            int j = 0;
            while (j < n && x && x->type == BP_VAL_STREAM && cola[j] != x->u.stream.obj_num) j++;
            if (funde < 0) funde = bp_fj_fusiona(doc, &f.arena, res);
            si = !funde && x && x->type == BP_VAL_STREAM && x->u.stream.obj_num > 0 && (j < n || n < BP_FJ_OBJETOS);
            if (si && j == n) cola[n++] = x->u.stream.obj_num;
        }
    }
    const bool cabe = bp_mom_cerrar(doc, &f);
    return si && cabe;
}

/* Lo que puede cambiar la orden op, o un ExtGState con la entrada op, de lo que hereda un formulario (kripta_herencia.inc). */
static unsigned bp_mom_cambia(const char *op) {
    static const struct { char op[5]; unsigned que; } t[] = {
        {"w", BP_HER_GROSOR}, {"J", BP_HER_REMATE}, {"j", BP_HER_UNION}, {"M", BP_HER_INGLETE}, {"d", BP_HER_GUIONES},
        {"LW", BP_HER_GROSOR}, {"LC", BP_HER_REMATE}, {"LJ", BP_HER_UNION}, {"ML", BP_HER_INGLETE}, {"D", BP_HER_GUIONES}, {"Font", BP_HER_FUENTE},
        {"g", BP_HER_REL | BP_HER_REL_CS}, {"rg", BP_HER_REL | BP_HER_REL_CS}, {"k", BP_HER_REL | BP_HER_REL_CS}, {"cs", BP_HER_REL | BP_HER_REL_CS},
        {"sc", BP_HER_REL | BP_HER_REL_CS}, {"scn", BP_HER_REL | BP_HER_REL_CS}, {"G", BP_HER_TRZ | BP_HER_TRZ_CS}, {"RG", BP_HER_TRZ | BP_HER_TRZ_CS},
        {"K", BP_HER_TRZ | BP_HER_TRZ_CS}, {"CS", BP_HER_TRZ | BP_HER_TRZ_CS}, {"SC", BP_HER_TRZ | BP_HER_TRZ_CS}, {"SCN", BP_HER_TRZ | BP_HER_TRZ_CS},
        {"Tf", BP_HER_FUENTE}, {"Tc", BP_HER_TC}, {"Tw", BP_HER_TW}, {"\"", BP_HER_TC | BP_HER_TW}, {"Tz", BP_HER_TZ}, {"TL", BP_HER_TL}, {"TD", BP_HER_TL},
        {"Ts", BP_HER_TS}, {"Tr", BP_HER_TR}};
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if (strcmp(op, t[i].op) == 0) return t[i].que;
    }
    return 0u;
}

/* Los formularios que coloca el contenido de la página, en orden. */
typedef struct bp_mom_do {
    int num;
    unsigned cambiado; /* lo que ha puesto antes la página, aunque sea lo mismo que había */
    bp_mat cm;
} bp_mom_do;

/* Los lee, con las mismas órdenes que el intérprete y sin dibujar. false si no se sabe seguro cuáles son y dónde van: imágenes en línea, órdenes a
 * medias, capas, anotaciones, o si de otra parte de la página pueden salir grupos. */
static bool bp_mom_recorrer(bp_doc *doc, const bp_val *pagina, const bp_val *resources, bp_mom_do **sitios, int *son) {
    bp_mom_frio f;
    bp_mom_abrir(doc, &f, BP_MOM_GASTO);
    const bp_val *d = bp_dict_get_resolved(doc, &f.arena, resources, "XObject"), *an = bp_dict_get_resolved(doc, &f.arena, pagina, "Annots");
    const bp_val *gd = bp_dict_get_resolved(doc, &f.arena, resources, "ExtGState");
    const bp_val *g = bp_dict_get_resolved(doc, &f.arena, pagina, "Group");
    bool si = d && d->type == BP_VAL_DICT && !doc->oc_hay && !(an && (an->type != BP_VAL_ARRAY || an->u.arr.len > 0)) && !(g && bp_dict_get(g, "K")) &&
              bp_mom_sin_mas(doc, &f.arena, resources);
    size_t n = 0;
    /* Lo que ocupa escrito, antes de cargar nada: una página grande no se lee dos veces. */
    const bp_val *c = si ? bp_dict_get_resolved(doc, &f.arena, pagina, "Contents") : NULL;
    const int nc = c && c->type == BP_VAL_ARRAY ? c->u.arr.len : c ? 1 : 0;
    double crudo = nc > BP_MOM_TROZOS ? INFINITY : 0.0;
    for (int i = 0; i < nc && crudo <= BP_MOM_ESCRITO; i++) {
        const bp_val *x = c->type == BP_VAL_ARRAY ? bp_resolve(doc, &f.arena, c->u.arr.items[i]) : c;
        if (x && x->type == BP_VAL_STREAM) crudo += (double)x->u.stream.data_len;
    }
    si = nc > 0 && crudo <= BP_MOM_ESCRITO;
    uint8_t *datos = si ? bp_load_page_contents(doc, &f.arena, pagina, &n) : NULL;
    const uint8_t *p = datos, *fin = datos ? datos + n : NULL;
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    bp_op_val ops[6];
    bp_mom_do pila[64], e = {0, 0u, bp_mat_identity()};
    struct { int num; bool forma; } vistos[BP_MOM_VISTOS];
    char op[32];
    int n_ops = 0, hondo = 0, nv = 0, cap = 0;
    si = si && datos;
    while (si) {
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < 6) ops[n_ops] = tok;
            n_ops++;
            continue;
        }
        if (strcmp(op, "q") == 0) {
            si = hondo < 64 && n_ops == 0;
            if (si) pila[hondo++] = e;
        } else if (strcmp(op, "Q") == 0) {
            si = hondo > 0 && n_ops == 0;
            if (si) e = pila[--hondo];
        } else if (strcmp(op, "cm") == 0) {
            si = n_ops == 6;
            for (int k = 0; si && k < 6; k++) si = ops[k].kind == TOK_NUM;
            if (si) e.cm = bp_mat_mul((bp_mat){ops[0].u.num, ops[1].u.num, ops[2].u.num, ops[3].u.num, ops[4].u.num, ops[5].u.num}, e.cm);
            si = si && bp_mat_razonable(e.cm, 1e12);
        } else if (strcmp(op, "BI") == 0) {
            si = false;
        } else if (strcmp(op, "gs") == 0) {
            const bp_val *x = n_ops == 1 && ops[0].kind == TOK_NAME && gd ? bp_dict_get_resolved(doc, &f.arena, gd, bp_op_name(&tb, &ops[0])) : NULL;
            si = x && x->type == BP_VAL_DICT;
            for (int k = 0; si && k < x->u.dict.len; k++) e.cambiado |= bp_mom_cambia(x->u.dict.kvs[k].key);
        } else if (strcmp(op, "Do") == 0) {
            const bp_val *x = n_ops == 1 && ops[0].kind == TOK_NAME ? bp_dict_get(d, bp_op_name(&tb, &ops[0])) : NULL;
            const int num = x && x->type == BP_VAL_REF ? x->u.ref.num : 0;
            int i = 0;
            while (i < nv && vistos[i].num != num) i++;
            si = num > 0 && i < BP_MOM_VISTOS;
            if (si && i == nv) {
                bp_val ref = {.type = BP_VAL_REF, .u.ref = {num, 0}};
                x = bp_resolve(doc, &f.arena, &ref);
                const bp_val *s = x && x->type == BP_VAL_STREAM ? bp_dict_get_resolved(doc, &f.arena, x->u.stream.dict, "Subtype") : NULL;
                vistos[nv].num = num;
                vistos[nv++].forma = bp_val_is_name(s, "Form");
                si = vistos[i].forma ? x->u.stream.obj_num == num : bp_val_is_name(s, "Image");
            }
            if (si && vistos[i].forma) {
                if (*son == cap) {
                    cap = cap ? 4 * cap : 64;
                    bp_mom_do *mas = cap <= BP_MOM_SITIOS ? (bp_mom_do *)realloc(*sitios, (size_t)cap * sizeof(*mas)) : NULL;
                    if (!mas && cap <= BP_MOM_SITIOS) bp_pintura_dudosa();
                    si = mas != NULL;
                    if (mas) *sitios = mas;
                }
                if (si) (*sitios)[(*son)++] = (bp_mom_do){num, e.cambiado, e.cm};
            }
        } else {
            e.cambiado |= bp_mom_cambia(op);
        }
        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    si = si && n_ops == 0 && hondo == 0;
    bp_tok_buf_free(&tb);
    free(datos);
    const bool cabe = bp_mom_cerrar(doc, &f);
    return si && cabe;
}

/* El sitio en el libro del formulario num con cm, o −1: no se compone así. */
static int bp_mom_apuntar(bp_doc *doc, int num, bp_mat cm, bp_mat *m) {
    int i = 0;
    for (; i < bp_mom_pagina.n; i++) {
        if (bp_mom_pagina.libro[i].num != num) continue;
        const bp_mat q = bp_mom_pagina.libro[i].m;
        *m = bp_mom_decide(bp_mom_pagina.libro[i].matriz, cm);
        if (q.a == m->a && q.b == m->b && q.c == m->c && q.d == m->d) return i;
    }
    bp_mom *M = i < BP_MOM_VISTOS ? bp_mom_leer(doc, num) : NULL;
    if (!M) return -1;
    *m = bp_mom_decide(M->matriz, cm);
    const bool cabe = fabs(m->a * m->d - m->b * m->c) > 1e-12 && bp_mom_planear(M, *m, bp_mom_pagina.tope);
    if (cabe) {
        bp_mom_pagina.libro[i].num = num;
        bp_mom_pagina.libro[i].se_ve = false;
        bp_mom_pagina.libro[i].m = *m;
        bp_mom_pagina.libro[i].matriz = M->matriz;
        memcpy(bp_mom_pagina.libro[i].caja, M->nodos[0].caja, sizeof(M->nodos[0].caja));
        bp_mom_pagina.libro[i].trabajo = M->trabajo;
        bp_mom_pagina.libro[i].probar = M->probar;
        bp_mom_pagina.n++;
    }
    bp_mom_liberar(M);
    return cabe ? i : -1;
}

/* ¿Se componen así los grupos de la página? Todos o ninguno, y se sabe antes de pintar el primero: lo que gastan los de siempre (bp_form_trabajo)
 * decide cómo van los de detrás, y con unos sí y otros no dejaría de ser lo de siempre, y no lo mismo en una ventana. Cuenta la página entera, se
 * vea lo que se vea: cada Do paga el plan del grupo, y el primero a cada escala también la prueba, que solo se hace si alguno se ve en ella.
 * Tampoco puede haber otros de los que gastan dentro de los demás formularios. */
static bool bp_mom_decidir(bp_doc *doc, const bp_val *resources, int num_threads) {
    /* Lo que mide la página entera, también por ventanas y por bandas, y sin redondear el lado corto: con una fila más o menos es la misma escala. */
    const double w = bp_page_lados[0], h = bp_page_lados[1];
    if (!(w > 0.0 && h > 0.0) || resources != bp_patron_usos.res ||
        !(doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 192u * 1024u * 1024u)) return false;
    const double largo = fmax(w, h), corto = fmin(w, h);
    const double tope = bp_mom_pagina.tope = fmin(fmax(BP_MOM_TRABAJO_PIXEL * largo * fmin(largo, 2.0 * corto), BP_MOM_TRABAJO_POCO), BP_MOM_TRABAJO_PAGINA);
    const int sup[4] = {0, 0, (int)ceil(w), (int)ceil(h)};
    bp_mom_do *sitios = NULL;
    int son = 0, nv = 0;
    struct { int num; unsigned usa; bool grupo; } vistos[BP_MOM_VISTOS];
    bool si = bp_mom_recorrer(doc, bp_patron_usos.dicc, resources, &sitios, &son) && son > 0;
    uint8_t *orden = si ? (uint8_t *)malloc((size_t)son) : NULL;
    if (si && !orden) bp_pintura_dudosa();
    si = si && orden;
    double trabajo = 0.0;
    for (int k = 0; si && k < son; k++) {
        const int num = sitios[k].num;
        int v = 0;
        while (v < nv && vistos[v].num != num) v++;
        if (v == nv) {
            const bp_val stm = {.type = BP_VAL_STREAM, .u.stream = {.obj_num = num}};
            vistos[nv].num = num;
            vistos[nv].usa = 0u;
            vistos[nv].grupo = bp_mom_puede(doc, num);
            si = vistos[nv].grupo ? bp_fj_sencillo(doc, &stm, &vistos[nv].usa) : bp_mom_ajeno(doc, num);
            nv++;
        }
        orden[k] = BP_MOM_VISTOS;
        si = si && !(vistos[v].usa & sitios[k].cambiado); /* si hereda algo de la página, no */
        if (!si || !vistos[v].grupo) continue;
        bp_mat m;
        bp_mom_op o;
        const int antes = bp_mom_pagina.n, i = bp_mom_apuntar(doc, num, sitios[k].cm, &m);
        si = i >= 0 && (trabajo += bp_mom_pagina.libro[i].trabajo + (i == antes ? bp_mom_pagina.libro[i].probar : 0.0)) <= tope;
        if (!si) break;
        orden[k] = (uint8_t)i;
        if (bp_mom_llega(bp_mom_pagina.libro[i].caja, m, sup, &o)) bp_mom_pagina.libro[i].se_ve = true;
        else orden[k] = BP_MOM_VISTOS; /* ni este: no pinta nada */
    }
    free(sitios);
    for (int i = 0; si && i < bp_mom_pagina.n; i++) {
        if (!bp_mom_pagina.libro[i].se_ve) continue;
        bp_mom *M = bp_mom_leer(doc, bp_mom_pagina.libro[i].num);
        si = M && bp_mom_planear(M, bp_mom_pagina.libro[i].m, tope) && bp_mom_vale(doc, M, num_threads);
        bp_mom_liberar(M);
    }
    bp_mom_pagina.orden = orden;
    bp_mom_pagina.son = son;
    return si;
}

/* En cada Do de un formulario, antes de mirar si se ve. Si es un grupo de estos y se ve, queda en bp_mom_pagina.toca. Con el primero que puede
 * serlo se decide para toda la página; los de antes, que no pueden, van como siempre en los dos casos. */
static void bp_mom_ver(bp_doc *doc, const bp_val *stm, const bp_val *resources, const bp_gstate *gs, const bp_surface *surf, int num_threads, int depth) {
    if (depth > 0 || surf->muestras > 0.0f) return; /* dentro de otro, lo que diga él */
    bp_mom_olvidar();
    bp_cuenta *const cuenta = bp_cuenta_hilo;
    if (!cuenta || cuenta->sin_momentos || bp_smask_n || bp_t3_nivel || bp_patron_pila || bp_mom_pagina.sigue) return;
    const int k = bp_mom_pagina.van++, num = stm->u.stream.obj_num;
    if (!bp_mom_pagina.orden) {
        if (!bp_mom_quiza(stm)) return;
        for (int i = 0; i < bp_mom_pagina.no; i++) {
            if (bp_mom_pagina.otros[i] == num) return; /* una página puede colocarlo miles de veces */
        }
        const bool puede = bp_mom_puede(doc, num);
        if (!puede && bp_mom_pagina.no < BP_MOM_VISTOS) {
            bp_mom_pagina.otros[bp_mom_pagina.no++] = num;
            return;
        }
        cuenta->sin_momentos = !puede || !bp_mom_decidir(doc, resources, num_threads);
        if (cuenta->sin_momentos) return;
    }
    const int i = k < bp_mom_pagina.son ? bp_mom_pagina.orden[k] : -1;
    if (i == BP_MOM_VISTOS) return;
    int e[4];
    bp_vt_entera(surf, e);
    bp_mom *M = i >= 0 && bp_mom_pagina.libro[i].num == num && !bp_ko_solo_forma() ? bp_mom_leer(doc, num) : NULL;
    if (!M || !bp_mom_planear(M, bp_mom_pagina.libro[i].m, bp_mom_pagina.tope)) {
        bp_pintura_dudosa(); /* no es lo que se leyó: ha faltado algo, y se repite sin esto (bp_pagina_hacer) */
        bp_mom_liberar(M);
    } else if (bp_mom_situar(M, bp_mom_total(M->matriz, gs->ctm, e), (int)ceil(bp_page_pedida[0]), (int)ceil(bp_page_pedida[1]))) { /* la última fila, aunque sea media */
        bp_mom_pagina.toca = M;
        bp_mom_pagina.num = num;
        cuenta->con_momentos = true;
    } else {
        bp_mom_liberar(M);
    }
}
