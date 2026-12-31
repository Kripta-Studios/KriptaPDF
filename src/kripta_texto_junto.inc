/* SPDX-License-Identifier: AGPL-3.0-only */
/* /TK, letras translúcidas que se pisan dentro de un objeto de texto (Kripta Studios, 2026-12-30). Incluido por bp_render.c delante de
 * kripta_texto.inc.
 *
 * ISO 32000-1, 9.3.8: con /TK true, que es lo que vale si nadie dice nada, lo que hay entre BT y ET se compone como un grupo knockout no
 * aislado y cada letra es uno de sus elementos: donde se pisan solo queda la última, sobre lo que había antes del BT. Con B ese fondo, fs la
 * forma de la letra y K la letra, con su opacidad, su fusión y su máscara, sobre B:
 *     R = (1 - fs) * R_antes + fs * K     (en premultiplicado).
 *
 * No hace falta un grupo. De B se guardan solo las teselas que tocan las letras. Una cadena que pisa a otra de su objeto se pinta como
 * siempre, pero donde el objeto ya había cambiado algo antes se devuelve B, y lo que da sobre él, P = (1 - fs) * B + fs * K, se corrige:
 * R = P + (1 - fs) * (R_antes - B). fs sale de pintarla otra vez aparte con alfa 1. Se decide píxel a píxel: no depende de la ventana.
 *
 * Casi ninguna pisa a otra. Mientras sus cajas no se cortan van a la lista del lienzo como siempre, con los mismos bytes, y B se queda por
 * guardar: si la lista se pinta con el objeto abierto, antes se pinta hasta la primera de sus cadenas, y eso es B (bp_tk_rescatar).
 *
 * Con todo opaco no se hace nada: lo último tapa lo de antes. Dentro de un grupo knockout tampoco: cada letra ya quita lo que tapa.
 * Lo que pinta sin ser texto, q y Q (9.4.1 no los deja) acaban el objeto, y lo que sigue es otro: bp_tk_orden, que los tres intérpretes
 * llaman con la orden como viene escrita, antes de quitar lo oculto. Igual las letras Type3, lo que llevan dentro y las
 * que se pintan con un patrón: van como si /TK no estuviera. Una letra opaca delante de la primera
 * translúcida del objeto también se quita, y su fondo hay que guardarlo antes de pintarla: BT mira si dentro del objeto algo puede volver
 * translúcida la letra (bp_tk_vendra). Casi nunca lo hay, y entonces no se guarda nada. Si no se alcanza a ver el ET se guarda igual: con lo
 * que se ve, que depende de los hilos y del búfer, solo cambia lo que cuesta. */

enum { BP_TK_TESELA = 32 };

typedef struct bp_tk {
    bool abierto;     /* entre BT y ET, con /TK true y sin otro knockout */
    bool empezado;    /* cuentan todas: ha venido una cadena translúcida, se vea o no en esta superficie, o puede venir */
    bool vivo;        /* ya se ha pintado algo que puede haber que quitar */
    bool sola;        /* la cadena que se va a pintar es la única del objeto */
    uint32_t objeto;  /* el número del que está abierto */
    int w, h, tw;     /* de la superficie; teselas por fila */
    const bp_surface *surf;
    float *fondo;     /* B, del tamaño de la superficie: solo vale en las teselas guardadas de este objeto */
    float *forma;     /* del mismo tamaño, para la fs de la cadena que se pinta: solo vale, y se pone a ceros, donde la cadena toca */
    uint32_t *tesela; /* de cada una: 2 * objeto, si tiene algo suyo y falta guardarla; 2 * objeto + 1, si ya está */
    uint32_t *vista;  /* la última cadena que la tocó */
    int *lista;       /* las que toca la que se pinta: primero las `malas`, donde el objeto ya había cambiado algo */
    uint8_t (*parte)[4]; /* y hasta dónde llega dentro de cada una: x0, y0, x1, y1 */
    uint32_t cadena;
    uint64_t *toca;   /* un bit por píxel: las cajas de lo que lleva pintado el objeto */
    uint32_t *fila;   /* el objeto del que son los bits de cada fila */
    struct bp_bg1_lienzo *en; /* con cadenas del objeto en su lista y su fondo por guardar, o NULL; lo de antes son las primeras n */
    int n, ty0, ty1;  /* filas de teselas en las que falta */
} bp_tk;
static _Thread_local bp_tk bp_tk_tls;

static void bp_tk_soltar(bp_tk *t) {
    free(t->fondo);
    free(t->forma);
    free(t->tesela);
    free(t->toca);
    t->fondo = t->forma = NULL;
    t->tesela = t->vista = t->fila = NULL;
    t->lista = NULL;
    t->parte = NULL;
    t->toca = NULL;
}

/* Guarda el fondo de la tesela i. */
static void bp_tk_guardar(bp_tk *t, int i) {
    const size_t w = (size_t)t->w, a = (size_t)(i % t->tw) * BP_TK_TESELA, n = w - a < BP_TK_TESELA ? w - a : BP_TK_TESELA;
    const int y0 = i / t->tw * BP_TK_TESELA;
    for (int y = y0; y < t->h && y < y0 + BP_TK_TESELA; y++) {
        const size_t p = ((size_t)y * w + a) * 4u;
        memcpy(t->fondo + p, t->surf->rgba + p, n * 4u * sizeof(float));
    }
    t->tesela[i] = 2u * t->objeto + 1u;
}

/* Lo que toca la cadena en la tesela i: h filas de n valores desde p, una cada salto. */
typedef struct bp_tk_trozo {
    size_t p, n, salto;
    int h;
} bp_tk_trozo;
static inline bp_tk_trozo bp_tk_trozo_de(const bp_tk *t, int i) {
    const uint8_t *const v = t->parte[i];
    const size_t x = (size_t)(i % t->tw) * BP_TK_TESELA + v[0], y = (size_t)(i / t->tw) * BP_TK_TESELA + v[1], salto = (size_t)t->w * 4u;
    return (bp_tk_trozo){y * salto + x * 4u, (size_t)(v[2] - v[0]) * 4u, salto, v[3] - v[1]};
}

/* Se va a pintar algo de la lista de ld: si lleva cadenas del objeto, antes se guarda lo que hay debajo. */
static void bp_tk_rescatar(const struct bp_bg1_lienzo *ld) {
    bp_tk *const t = &bp_tk_tls;
    if (!t->vivo || !t->en || t->en != ld) return;
    struct bp_bg1_lienzo *const en = t->en;
    t->en = NULL;
    if (!bp_ld_hasta(en, t->n, t->ty0 * BP_TK_TESELA, t->ty1 * BP_TK_TESELA)) bp_pintura_dudosa();
    for (int i = t->ty0 * t->tw; i < t->ty1 * t->tw; i++) if (t->tesela[i] == 2u * t->objeto) bp_tk_guardar(t, i);
}

/* Otro contenido empieza dentro de este: tiene los suyos. */
static bp_tk bp_tk_apartar(void) {
    bp_tk_rescatar(bp_tk_tls.en);
    if (!bp_tk_tls.vivo) bp_tk_soltar(&bp_tk_tls);
    const bp_tk fuera = bp_tk_tls;
    memset(&bp_tk_tls, 0, sizeof(bp_tk_tls));
    return fuera;
}
static void bp_tk_volver(bp_tk fuera) {
    bp_tk_soltar(&bp_tk_tls);
    bp_tk_tls = fuera;
}

/* BT, y ET con abre en false. */
static inline void bp_tk_objeto(bp_tk *t, bool abre) {
    t->abierto = abre && bp_t3_nivel == 0;
    t->empezado = t->vivo = t->sola = false;
}

/* Llega op: si no puede ir en un objeto de texto, y pinta o guarda el estado, lo de después es otro objeto. */
static inline void bp_tk_orden(bp_tk *t, uint32_t op) {
    if (op == BP_OP1('Q')) { /* trae otra opacidad: cuentan todas las que vengan */
        t->vivo = false;
        t->empezado = t->abierto;
    }
    if (!t->vivo) return;
    switch (op) {
    case BP_OP1('q'):
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
    case BP_OP2('s', 'h'): case BP_OP2('D', 'o'): case BP_OP2('B', 'I'):
        t->vivo = false;
    }
}

/* ¿Se ve lo que hay debajo de lo que pinta gs? Con /AIS y Normal, la opacidad es forma: componer una letra tras otra ya da la cuenta de arriba. */
static inline bool bp_tk_translucido(const bp_gstate *gs, bool rellena, bool traza) {
    if (gs->alfa_forma && gs->bm == BP_BM_NORMAL) return false;
    return gs->bm != BP_BM_NORMAL || gs->smask_dict || (rellena && gs->fill_alpha < 0.9999f) || (traza && gs->stroke_alpha < 0.9999f);
}

/* ¿Quita lo de debajo una letra de gs aunque su opacidad sea 0? Sin mirar si hay algo: lo que falta en una ventana puede estar en la página. */
static inline bool bp_tk_quita(const bp_tk *t, const bp_gstate *gs) {
    return t->abierto && bp_t3_nivel == 0 && !gs->alfa_forma;
}

/* ¿Puede hacer falta el fondo de lo que va a pintar gs? */
static inline bool bp_tk_mira(const bp_tk *t, const bp_gstate *gs, bool rellena, bool traza) {
    return t->abierto && (rellena || traza) && (t->empezado || bp_tk_translucido(gs, rellena, traza));
}

/* ¿Puede dejar translúcida una letra opaca g, un ExtGState? /AIS solo si ya había opacidad (bp_tk_dudas). */
static bool bp_tk_gs_puede(bp_doc *doc, bp_arena *arena, const bp_val *g) {
    const bp_val *v;
    if (!g || g->type != BP_VAL_DICT) return false;
    if ((v = bp_dict_get_resolved(doc, arena, g, "ca")) != NULL && bp_val_num(v, 1.0) < 0.9999) return true;
    if ((v = bp_dict_get_resolved(doc, arena, g, "CA")) != NULL && bp_val_num(v, 1.0) < 0.9999) return true;
    if ((v = bp_dict_get_resolved(doc, arena, g, "BM")) != NULL && !bp_val_is_name(v, "Normal") && !bp_val_is_name(v, "Compatible")) return true;
    return (v = bp_dict_get_resolved(doc, arena, g, "SMask")) != NULL && !bp_val_is_name(v, "None");
}
/* Lo mismo con el de ese nombre. */
static bool bp_tk_gs(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, const char *nombre) {
    const bp_val *const g = bp_res_lookup(rc, doc, arena, resources, "ExtGState", nombre);
    if (g && g == rc->tk_gs) return false;
    if (bp_tk_gs_puede(doc, arena, g)) return true;
    rc->tk_gs = g;
    return false;
}

/* ¿Se sabe que ninguno de los de resources puede? Se miran todos, si son pocos, cuando ya se ha buscado en unos cuantos objetos de texto,
 * o ya. */
static bool bp_tk_ninguno(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, bool ya) {
    enum { VECES = 8, POCOS = 64 };
    if (rc->tk_de != resources) {
        rc->tk_de = resources;
        rc->tk_veces = 0;
        rc->tk_nada = false;
    }
    if (rc->tk_nada || rc->tk_veces > VECES) return rc->tk_nada;
    const bp_val *const e = resources && resources->type == BP_VAL_DICT ? bp_res_tipo(rc, doc, arena, resources, "ExtGState") : NULL;
    const int n = e && e->type == BP_VAL_DICT ? e->u.dict.len : 0;
    if (n > 0 && ((rc->tk_veces++ < VECES && !ya) || n > POCOS)) return false;
    rc->tk_veces = VECES + 1;
    int k = 0;
    while (k < n && !bp_tk_gs_puede(doc, arena, bp_dict_get_resolved(doc, arena, e, e->u.dict.kvs[k].key))) k++;
    return rc->tk_nada = k == n;
}

/* Lo que queda del objeto, en [p, end): 1, algo puede dejar translúcida una letra; 0, acaba sin nada; -1, no se ve dónde acaba. Con modo,
 * cambiar de Tr también puede. */
static int bp_tk_buscar(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, bool modo, const uint8_t *p, const uint8_t *end) {
    const uint8_t *nombre = NULL; /* el del último token, si es un nombre */
    const uint8_t *lejos = end - p > 4096 ? p + 4096 : end; /* desde ahí sale más barato mirar todos los ExtGState */
    size_t largo = 0;
    bool lista = false;
    while (p < end) {
        const uint8_t c = *p, *const t = p++;
        const uint8_t clase = bp_cc[c];
        if (clase & BP_CC_WS) continue;
        if (c == '%') {
            while (p < end && *p != '\n' && *p != '\r') p++;
            continue;
        }
        if (clase & BP_CC_DELIM) {
            nombre = NULL;
            if (c == '/') {
                nombre = p;
                while (p < end && !(bp_cc[*p] & BP_CC_STOP)) p++;
                largo = (size_t)(p - nombre);
            } else if (c == '(') {
                for (int n = 1; n > 0 && p < end; p++) {
                    if (*p == '\\' && p + 1 < end) p++;
                    else if (*p == '(') n++;
                    else if (*p == ')') n--;
                }
            } else if (c == '<' && p < end && *p == '<') {
                p++;
                bp_saltar_dict_cr(&p, &end, NULL);
            } else if (c == '<') {
                while (p < end && *p++ != '>') {}
            } else if (c == '[' || c == ']') {
                if (c == '[' && lista) return 1;
                lista = c == '[';
            }
            continue;
        }
        bool numero = true;
        for (p = t; p < end && !(bp_cc[*p] & BP_CC_STOP); p++) numero &= (bp_cc[*p] & BP_CC_NUM0) != 0;
        if (numero) {
            nombre = NULL;
            continue;
        }
        if (p == end) return -1; /* puede seguir */
        if (p > lejos) {
            if (!modo && bp_tk_ninguno(doc, arena, rc, resources, true)) return 0;
            lejos = end;
        }
        const size_t n = (size_t)(p - t);
        if (lista) return 1; /* ahí dentro no es una orden */
        if (n == 1) {
            if (c == 'Q') return 0;
        } else if (n == 2) {
            const uint32_t op = BP_OP2(c, t[1]);
            if (op == BP_OP2('E', 'T') || op == BP_OP2('B', 'T')) return 0;
            if (op == BP_OP2('B', 'I') || (modo && op == BP_OP2('T', 'r'))) return 1;
            if (op == BP_OP2('g', 's')) {
                char s[KF_NOMBRE_MAX + 1];
                if (!nombre || largo > KF_NOMBRE_MAX || memchr(nombre, '#', largo)) return 1;
                memcpy(s, nombre, largo);
                s[largo] = '\0';
                if (bp_tk_gs(doc, arena, rc, resources, s)) return 1;
            }
        }
        nombre = NULL;
    }
    return -1;
}

/* ¿Hay que mirar si en el objeto que se abre con gs puede venir una letra translúcida? 0: no; 1: sí, y con *modo también cuenta Tr; -1: ya lo son.
 * ya: se ha mirado y no se ve dónde acaba. */
static int bp_tk_dudas(bool ya, const bp_tk *t, const bp_gstate *gs, bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, bool *modo) {
    if (!t->abierto) return 0;
    const bool r = bp_tk_translucido(gs, true, false), s = bp_tk_translucido(gs, false, true);
    if ((r && s) || (gs->alfa_forma && (gs->fill_alpha < 0.9999f || gs->stroke_alpha < 0.9999f))) return -1; /* basta un /AIS false */
    *modo = r || s;
    return *modo || !bp_tk_ninguno(doc, arena, rc, resources, ya);
}

/* BT, con lo que le sigue en [p, end): si puede venir una letra translúcida cuentan todas desde la primera. */
static void bp_tk_vendra(bp_tk *t, const bp_gstate *gs, bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources,
                         const uint8_t *p, const uint8_t *end) {
    bool modo = false;
    int d = bp_tk_dudas(false, t, gs, doc, arena, rc, resources, &modo);
    if (d > 0 && (d = bp_tk_buscar(doc, arena, rc, resources, modo, p, end)) < 0) d = bp_tk_dudas(true, t, gs, doc, arena, rc, resources, &modo);
    if (d != 0) t->empezado = true;
}

/* La memoria del objeto que pinta en surf, y uno nuevo si aún no había nada suyo. false: no la hay. */
static bool bp_tk_sitio(bp_tk *t, const bp_surface *surf) {
    const size_t w = (size_t)surf->w, h = (size_t)surf->h;
    if (t->fondo && (t->w != surf->w || t->h != surf->h)) bp_tk_soltar(t);
    if (!t->fondo) {
        t->w = surf->w;
        t->h = surf->h;
        t->tw = (surf->w + BP_TK_TESELA - 1) / BP_TK_TESELA;
        t->objeto = t->cadena = 0;
        t->vivo = false;
        const size_t nt = (size_t)t->tw * ((h + BP_TK_TESELA - 1u) / BP_TK_TESELA);
        t->fondo = (float *)malloc(w * h * 4u * sizeof(float)); /* casi siempre, solo reservada */
        t->tesela = (uint32_t *)calloc(4u * nt + h, sizeof(uint32_t));
        t->toca = (uint64_t *)malloc((w + 63u) / 64u * h * sizeof(uint64_t));
        if (!t->fondo || !t->tesela || !t->toca) {
            bp_tk_soltar(t);
            bp_pintura_dudosa();
            return false;
        }
        t->vista = t->tesela + nt;
        t->lista = (int *)(t->vista + nt);
        t->parte = (uint8_t (*)[4])(t->lista + nt);
        t->fila = t->vista + 3u * nt;
    }
    t->surf = surf;
    if (!t->vivo) {
        t->objeto++;
        t->en = NULL;
    }
    return true;
}

/* ¿Hay algo del objeto en la caja k? Con apunta, la apunta. */
static bool bp_tk_caja(bp_tk *t, const int k[4], bool apunta) {
    if (k[0] >= k[2]) return false;
    const size_t pal = ((size_t)t->w + 63u) / 64u;
    const int p0 = k[0] / 64, p1 = (k[2] - 1) / 64;
    const uint64_t b0 = ~(uint64_t)0 << (k[0] % 64), b1 = ~(uint64_t)0 >> (63 - (k[2] - 1) % 64);
    for (int y = k[1]; y < k[3]; y++) {
        uint64_t *const f = t->toca + (size_t)y * pal;
        if (t->fila[y] != t->objeto) {
            if (!apunta) continue;
            memset(f, 0, pal * sizeof(*f));
            t->fila[y] = t->objeto;
        }
        for (int p = p0; p <= p1; p++) {
            const uint64_t b = (p == p0 ? b0 : ~(uint64_t)0) & (p == p1 ? b1 : ~(uint64_t)0);
            if (apunta) f[p] |= b;
            else if (f[p] & b) return true;
        }
    }
    return false;
}

/* La caja de los n puntos de p, con margen: c, fuera de la cual no se pinta, y m, sin los dos píxeles que bp_caja_ruta deja alrededor. */
static void bp_tk_cajas(const bp_gstate *gs, bp_pt *p, int n, double margen, const bp_surface *surf, int c[4], int m[4]) {
    const bp_path ruta = {.pts = p, .pt_len = n};
    bp_caja_ruta_margen(&ruta, gs->ctm, margen, surf->w, surf->h, c);
    for (int i = 0; i < 4; i++) {
        m[i] = i < 2 ? (c[i] > 0 ? c[i] + 2 : 0) : (c[i] < (i == 2 ? surf->w : surf->h) ? c[i] - 2 : c[i]);
        if (!gs->clip_mask || gs->clip_caja_de != gs->clip_mask) continue;
        const int q = gs->clip_caja[i];
        if (i < 2 ? c[i] < q : c[i] > q) c[i] = q;
        if (i < 2 ? m[i] < q : m[i] > q) m[i] = q;
    }
}

/* Una cadena que pisa a otra, a medio pintar. */
typedef struct bp_tk_obra {
    int malas;    /* teselas de la lista que hay que corregir; 0: ninguna */
    int todas;
    float *antes; /* lo que había en las malas, una detrás de otra */
    void *bandas; /* bp_bandas_apartar */
} bp_tk_obra;

/* Antes de pintar en surf la cadena de contorno ruta, que sale hasta margen píxeles de él. false: se pinta sin más. Si no, después va, con
 * o->malas, su forma (bp_tk_forma), y siempre bp_tk_acabar. */
static bool bp_tk_empezar(bp_tk_obra *o, const bp_gstate *gs, const bp_path *ruta, double margen, const bp_surface *surf, int depth, bool translucida) {
    bp_tk *const t = &bp_tk_tls;
    memset(o, 0, sizeof(*o));
    if (!surf->rgba || surf->premul || !bp_tk_sitio(t, surf)) return false;
    /* Las cajas van trazo a trazo: la de una cadena girada, o de letras muy separadas, puede ser la página. Con muchos y grandes, los bits de una
     * sola para todos: solo hace creer que pisa. */
    int c[4], m[4], toda[4], todam[4], ty0 = INT_MAX, ty1 = 0;
    int64_t filas = 0;
    bool pisa = false;
    bp_tk_cajas(gs, ruta->pts, ruta->pt_len, margen, surf, toda, todam);
    if (toda[0] >= toda[2] || toda[1] >= toda[3]) return false;
    t->cadena++;
    for (int k = 0; k < ruta->sub_len; k++) {
        bp_tk_cajas(gs, ruta->pts + ruta->subs[k].start, BP_SUB_COUNT(&ruta->subs[k]), margen, surf, c, m);
        if (c[0] >= c[2] || c[1] >= c[3]) continue;
        filas += c[3] - c[1];
        if (!pisa && translucida && t->vivo && filas <= 8 * (int64_t)surf->h) pisa = bp_tk_caja(t, c, false);
        for (int ty = c[1] / BP_TK_TESELA; ty * BP_TK_TESELA < c[3]; ty++) {
            if (ty < ty0) ty0 = ty;
            if (ty >= ty1) ty1 = ty + 1;
            for (int tx = c[0] / BP_TK_TESELA; tx * BP_TK_TESELA < c[2]; tx++) {
                const int i = ty * t->tw + tx, x = tx * BP_TK_TESELA, y = ty * BP_TK_TESELA;
                const int q[4] = {c[0] > x ? c[0] - x : 0, c[1] > y ? c[1] - y : 0, c[2] - x < BP_TK_TESELA ? c[2] - x : BP_TK_TESELA,
                                  c[3] - y < BP_TK_TESELA ? c[3] - y : BP_TK_TESELA};
                uint8_t *const v = t->parte[i];
                const bool otra = t->vista[i] != t->cadena;
                for (int j = 0; j < 4; j++) if (otra || (j < 2 ? q[j] < v[j] : q[j] > v[j])) v[j] = (uint8_t)q[j];
                if (!otra) continue;
                t->vista[i] = t->cadena;
                t->lista[o->todas++] = i;
            }
        }
    }
    const bool muchas = filas > 8 * (int64_t)surf->h, nuevo = !t->vivo;
    if (muchas && !pisa && translucida && t->vivo) pisa = bp_tk_caja(t, toda, false);
    if (muchas) (void)bp_tk_caja(t, todam, true);
    for (int k = 0; k < ruta->sub_len && !muchas; k++) {
        bp_tk_cajas(gs, ruta->pts + ruta->subs[k].start, BP_SUB_COUNT(&ruta->subs[k]), margen, surf, c, m);
        (void)bp_tk_caja(t, m, true);
    }
    if (o->todas == 0) return false;
    t->vivo = true;
    if (!pisa) {
        int n = 0;
        struct bp_bg1_lienzo *ld = NULL;
        if (!bp_bandas_hay()) {
            ld = bp_ld_para_texto(gs, surf, depth, &n);
        } else if (nuevo) { /* se pinta lo de antes del objeto; lo suyo que quede en las franjas solo llega a teselas guardadas */
            bp_bandas_volver(bp_bandas_apartar());
            bp_ld_sin_aplazar(gs, surf, depth);
            bp_ld_leer(surf, depth);
        }
        if (ld && !t->en) {
            t->en = ld;
            t->n = n;
            t->ty0 = ty0;
            t->ty1 = ty1;
        }
        if (ld && ty0 < t->ty0) t->ty0 = ty0;
        if (ld && ty1 > t->ty1) t->ty1 = ty1;
        for (int k = 0; k < o->todas; k++) {
            const int i = t->lista[k];
            if (t->tesela[i] == 2u * t->objeto + 1u) continue;
            if (ld) t->tesela[i] = 2u * t->objeto;
            else bp_tk_guardar(t, i);
        }
        return false;
    }
    o->bandas = bp_bandas_apartar();
    bp_ld_sin_aplazar(gs, surf, depth);
    bp_ld_leer(surf, depth);
    bp_tk_pinta = true;
    for (int k = 0; k < o->todas; k++) {
        const int i = t->lista[k];
        if (t->tesela[i] != 2u * t->objeto + 1u) {
            bp_tk_guardar(t, i);
            continue;
        }
        const bp_tk_trozo z = bp_tk_trozo_de(t, i);
        int y = 0;
        while (y < z.h && memcmp(t->fondo + z.p + (size_t)y * z.salto, surf->rgba + z.p + (size_t)y * z.salto, z.n * sizeof(float)) == 0) y++;
        if (y == z.h) continue;
        t->lista[k] = t->lista[o->malas];
        t->lista[o->malas++] = i;
    }
    if (o->malas == 0) return true;
    if (!t->forma) t->forma = (float *)malloc((size_t)surf->w * (size_t)surf->h * 4u * sizeof(float));
    if (t->forma) o->antes = (float *)malloc((size_t)o->malas * BP_TK_TESELA * BP_TK_TESELA * 4u * sizeof(float));
    if (!o->antes) {
        o->malas = 0;
        bp_pintura_dudosa();
        return true;
    }
    for (int k = 0; k < o->todas; k++) {
        const bp_tk_trozo z = bp_tk_trozo_de(t, t->lista[k]);
        for (size_t y = 0; y < (size_t)z.h; y++) memset(t->forma + z.p + y * z.salto, 0, z.n * sizeof(float));
    }
    for (int k = 0; k < o->malas; k++) {
        const bp_tk_trozo z = bp_tk_trozo_de(t, t->lista[k]);
        float *a = o->antes + (size_t)k * BP_TK_TESELA * BP_TK_TESELA * 4u;
        for (size_t y = 0, p = z.p; y < (size_t)z.h; y++, p += z.salto, a += z.n) {
            memcpy(a, surf->rgba + p, z.n * sizeof(float));
            memcpy(surf->rgba + p, t->fondo + p, z.n * sizeof(float));
        }
    }
    return true;
}

/* El estado y la superficie con los que se pinta la forma de lo de gs: alfa 1, Normal y sin máscara, salvo con /AIS, donde son forma (11.6.4.3). */
static bp_surface bp_tk_forma(const bp_surface *surf, bp_gstate *g) {
    if (!g->alfa_forma) {
        g->fill_alpha = g->stroke_alpha = 1.0f;
        g->smask_dict = NULL;
    }
    g->bm = BP_BM_NORMAL;
    g->aplazado = NULL;
    return (bp_surface){surf->w, surf->h, bp_tk_tls.forma, false, NULL, surf->muestras};
}

static void bp_tk_acabar(bp_tk_obra *o, bp_surface *surf) {
    bp_tk *const t = &bp_tk_tls;
    for (int k = 0; k < o->malas; k++) {
        const bp_tk_trozo z = bp_tk_trozo_de(t, t->lista[k]);
        const float *r = o->antes + (size_t)k * BP_TK_TESELA * BP_TK_TESELA * 4u;
        for (size_t y = 0; y < (size_t)z.h; y++) {
            const size_t i = z.p + y * z.salto;
            float *p = surf->rgba + i;
            const float *b = t->fondo + i, *f = t->forma + i;
            for (size_t x = 0; x < z.n; x += 4, p += 4, b += 4, r += 4, f += 4) {
                if (f[3] >= 0.9999f || memcmp(r, b, 4u * sizeof(float)) == 0) continue;
                if (f[3] <= 0.0f) {
                    memcpy(p, r, 4u * sizeof(float));
                    continue;
                }
                const float q = 1.0f - f[3];
                if (p[3] >= 0.9999f && r[3] >= 0.9999f && b[3] >= 0.9999f) {
                    for (int c = 0; c < 3; c++) p[c] = bp_clampf(p[c] + q * (r[c] - b[c]), 0.0f, 1.0f);
                    continue;
                }
                const float a = bp_clampf(p[3] + q * (r[3] - b[3]), 0.0f, 1.0f);
                if (a <= 1e-7f) {
                    p[0] = p[1] = p[2] = p[3] = 0.0f;
                    continue;
                }
                for (int c = 0; c < 3; c++) p[c] = bp_clampf((p[c] * p[3] + q * (r[c] * r[3] - b[c] * b[3])) / a, 0.0f, 1.0f);
                p[3] = a;
            }
        }
    }
    free(o->antes);
    bp_tk_pinta = false;
    bp_bandas_volver(o->bandas);
}
