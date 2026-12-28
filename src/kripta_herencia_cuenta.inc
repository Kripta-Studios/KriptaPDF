/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que gasta una página en formularios que heredan el estado de quien los llama (Kripta Studios, 2026-12-26). Incluido por bp_render.c
 * antes de la caché de texturas.
 *
 * Dibujar esos formularios tiene dos topes por página, uno de lectura y otro de píxeles: pasado uno, no heredan. Qué formularios quedan a cada lado no puede
 * depender de si una textura estaba guardada, se había expulsado o se ha vuelto a dibujar: eso cambia con los hilos y con lo que se
 * haya dibujado antes. Así que cada textura se paga una vez, la primera que la página la usa, esté guardada o no:
 *  - la página lleva la tabla de las que ya ha pagado, con lo que costó cada una sin contar las de dentro;
 *  - cada textura guardada lleva la lista (bp_her_lista) de las que se usaron al dibujarla, con ella misma al final. Al usarla se pagan
 *    las que falten en la tabla. Si con eso se llega al tope no vale: dibujada ahora, alguna de dentro podría no heredar;
 *  - la misma textura con todo heredado y con el tope ya pasado son dos (bp_form_cache_entry.agotada), y la que lo pasa a la mitad no se
 *    guarda: la siguiente copia ya sale entera sin heredar.
 * Lo que se dibuja sin textura se cobra a la que lo lleva dentro, o a la página. Las cuentas son enteras: el orden de las sumas no
 * cambia el resultado.
 *
 * Lo que cuesta la propia cuenta: de una textura cuya fila está en la tabla se sabe que está pagado todo lo de dentro, y volver a usarla
 * es una búsqueda, lleve dentro una o diez mil. Mientras se dibuja una textura solo se apuntan las que usa ella; la lista entera se
 * escribe una vez, al acabar la primera, y desde ahí se comparte. Escribirlas gasta del mismo tope, y las de una página no pasan de
 * BP_HC_SUMA: también esto sale del orden del documento, y no de los hilos. */

/* Lo que cuestan los formularios de una página dibujados con estado heredado: leerlos, en ns aproximados (uno cualquiera y por byte de
 * contenido), y los píxeles de sus texturas. Pasado cualquiera de los dos topes se dibujan sin heredar, que no depende de quién los llama
 * y vuelve a salir de la caché.
 *
 * El de los píxeles se cuenta en páginas: con uno fijo, los mismos formularios perdían el color al dibujar la página más grande. Y crece con
 * lo que la página trae escrito (bp_her_medida): cien llamadas de cien colores son cien veces el trabajo de una, como cien rellenos, pero un
 * árbol de formularios que se llaman unos a otros lo multiplica con cada nivel sin escribir casi nada. Ahí, además, las texturas no caben
 * en la caché, y rehacer una es rehacer las que lleva dentro: eso no se cobra, que depende de la caché, así que lo que costaría una vez sale
 * de lo que crece (bp_hc_rehacer). Al mínimo no le quita nada. */
#define BP_HER_COSTE(bytes) (5e4 + 64.0 * (double)(bytes))
#define BP_HER_TRABAJO 1000000000
#define BP_HER_PAGINAS 1024       /* como mucho; una por byte escrito */
#define BP_HER_PX_MAX 9.5e8       /* y los píxeles de todas: unos segundos en el peor caso, por grande que sea la página */
#define BP_HER_PX_MIN 62500000    /* además: en una página pequeña también caben */
#define BP_HER_DENTRO 3           /* texturas en una lista, con ella: las que pasen de ahí también se cuentan en píxeles (bp_hc_rehacer) */
#define BP_HER_NS_PIXEL 16        /* lo leído, si no cabe en la ampliación, también cuenta en ese tope: sin ella es el de siempre */
#define BP_HER_FORMULARIOS 8      /* los que se miran de los que llama la página, que puede llevarlo todo dentro de uno */
enum {
    BP_HC_FILAS = 65536,  /* con la tabla llena también se deja de heredar */
    BP_HC_SUMA = 524288,  /* y con tantas en las listas de todas las filas */
    BP_HC_ANOTAR = 100,   /* lo que se cobra por cada una que se escribe en una lista */
    BP_HC_CUBOS = 8192,
    BP_HC_MARCOS = 64
};

typedef struct bp_hc_fila {
    bp_her_pago p;
    bp_her_lista *lista;  /* la suya, desde que se usa suelta */
    int sig, sig_igual;   /* las siguientes de sus dos cubos, o -1 */
    int ultimo;           /* su último sitio en usos, o -1 */
    unsigned vista;       /* la última lista en la que se ha escrito */
} bp_hc_fila;

/* Una textura que se está dibujando. */
typedef struct bp_hc_marco {
    bp_her_pago clave; /* su coste, el suyo hasta ahora */
    int desde;         /* en usos */
    bool pagada;       /* la página ya la había pagado: vuelve a dibujarse gratis */
    bool agotada;      /* ha empezado con el tope pasado */
    bool cuenta;       /* dentro se ha heredado, o se ha querido */
    bool negada;       /* dentro algo no ha heredado por el tope */
} bp_hc_marco;

typedef struct { int fila, antes; } bp_hc_uso; /* antes: el ultimo que tenía la fila */

static _Thread_local struct {
    bp_hc_fila *f;    /* las pagadas, en orden: las de dentro de una textura, antes que ella */
    int *cubo;        /* BP_HC_CUBOS por la textura, y otros tantos por la textura y su lista */
    bp_hc_uso *usos;  /* las que usan las texturas abiertas: las de cada una, desde su marco y sin repetir */
    int n, cabe, n_usos, caben, abiertos;
    int suma;         /* de las listas de todas las filas */
    int64_t gastado, px;
    int64_t rehacer;  /* de todas las filas */
    unsigned listas;
    unsigned veces;   /* cuántos de bp_cupo.usos son de aquí */
    bp_hc_marco m[BP_HC_MARCOS];
} bp_hc;

/* Para volver a un momento de la página. */
typedef struct bp_hc_estado {
    int64_t gastado, px;
    int n, n_usos, abiertos;
    bp_hc_marco m;
} bp_hc_estado;

/* Una textura acabada de dibujar: lo que hay que guardar con ella. */
typedef struct bp_hc_cierre {
    bp_her_lista *lista; /* o NULL */
    int8_t agotada;      /* como bp_form_cache_entry.agotada */
    bool guardar;
} bp_hc_cierre;

static inline uint64_t bp_hc_mezcla(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15u;
    return h ^ (h >> 29);
}

static uint64_t bp_hc_resumen(const uint8_t *p, int n) {
    uint64_t h = 1469598103934665603u;
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211u;
    return h;
}

/* De qué textura es p, sin recursos ni bbox, que se comparan de otra forma. */
static uint64_t bp_hc_cual(const bp_her_pago *p) {
    uint32_t m;
    memcpy(&m, &p->muestras, sizeof(m));
    uint64_t h = bp_hc_mezcla(p->clave, (uint64_t)(uint32_t)p->num << 32 | m);
    h = bp_hc_mezcla(h, (uint64_t)(uint32_t)p->w << 32 | (uint32_t)p->h);
    return bp_hc_mezcla(h, (uint32_t)p->contexto);
}

static int *bp_hc_cubo(const bp_her_pago *p, bool igual) {
    const uint64_t h = bp_hc_cual(p);
    return igual ? &bp_hc.cubo[BP_HC_CUBOS + (bp_hc_mezcla(h, p->lista) >> 32) % BP_HC_CUBOS] : &bp_hc.cubo[(h >> 32) % BP_HC_CUBOS];
}

/* Los píxeles que costaría rehacer la textura p por las que lleva dentro, como si fueran de su tamaño. */
static int64_t bp_hc_rehacer(const bp_her_pago *p) { return p->n > BP_HER_DENTRO ? (int64_t)(p->n - BP_HER_DENTRO) * p->w * p->h : 0; }

/* La última fila se quita. */
static void bp_hc_quitar(void) {
    bp_hc_fila *f = &bp_hc.f[--bp_hc.n];
    *bp_hc_cubo(&f->p, false) = f->sig;
    *bp_hc_cubo(&f->p, true) = f->sig_igual;
    bp_hc.suma -= f->p.n;
    bp_hc.rehacer -= bp_hc_rehacer(&f->p);
    bp_her_lista_soltar(f->lista);
}

static void bp_hc_pagina(void) {
    while (bp_hc.n > 0) bp_hc_quitar();
    bp_hc.n_usos = bp_hc.abiertos = bp_hc.suma = 0;
    bp_hc.gastado = bp_hc.px = bp_hc.rehacer = 0;
}

static void bp_hc_soltar(void) {
    bp_hc_pagina();
    free(bp_hc.f);
    free(bp_hc.cubo);
    free(bp_hc.usos);
    bp_hc.f = NULL;
    bp_hc.cubo = NULL;
    bp_hc.usos = NULL;
    bp_hc.cabe = bp_hc.caben = 0;
}

/* Los bytes que trae escritos la página, sin descomprimir: su contenido y, si es corto, el de los formularios de sus /Resources. No hacen
 * falta más de BP_HER_PAGINAS. */
static double bp_her_escrito(bp_doc *doc, bp_arena *arena, const bp_page_resolved *pg) {
    const bp_val *c = bp_dict_get_resolved(doc, arena, pg->page_dict, "Contents");
    const bool varios = c && c->type == BP_VAL_ARRAY;
    double n = c && c->type == BP_VAL_STREAM ? (double)c->u.stream.data_len : 0.0;
    for (int i = 0; varios && i < c->u.arr.len && n < BP_HER_PAGINAS; i++) {
        const bp_val *s = bp_resolve(doc, arena, c->u.arr.items[i]);
        n += s && s->type == BP_VAL_STREAM ? (double)s->u.stream.data_len : 0.0;
    }
    const bp_val *x = n < BP_HER_PAGINAS && pg->resources ? bp_dict_get_resolved(doc, arena, pg->resources, "XObject") : NULL;
    for (int i = 0; x && x->type == BP_VAL_DICT && i < x->u.dict.len && i < BP_HER_FORMULARIOS; i++) {
        const bp_val *s = bp_resolve(doc, arena, x->u.dict.kvs[i].val);
        const bool es = s && s->type == BP_VAL_STREAM && bp_val_is_name(bp_dict_get_resolved(doc, arena, s->u.stream.dict, "Subtype"), "Form");
        n += es ? (double)s->u.stream.data_len : 0.0;
    }
    return n;
}

/* Va a dibujarse la página pg, de w x h píxeles, o la ventana de ella que diga opts, que gasta como la página entera. */
static void bp_her_medida(bp_doc *doc, bp_arena *arena, const bp_page_resolved *pg, const bp_render_opts *opts, int w, int h) {
    const bool hay = opts && opts->use_viewport && opts->vx1 > opts->vx0 && opts->vy1 > opts->vy0;
    const double parte = hay ? fmin((opts->vx1 - opts->vx0) * (opts->vy1 - opts->vy0), 1.0) : 1.0;
    const double paginas = fmin(bp_her_escrito(doc, arena, pg), BP_HER_PAGINAS);
    bp_cupo.her_px = (int64_t)fmin(paginas * w * h / parte, BP_HER_PX_MAX);
}

static bool bp_hc_pasado(int64_t gastado, int64_t px, int64_t rehacer, int n, int suma) {
    const int64_t crece = rehacer < bp_cupo.her_px ? bp_cupo.her_px - rehacer : 0;
    const int64_t leido = gastado / BP_HER_NS_PIXEL > crece ? gastado / BP_HER_NS_PIXEL - crece : 0;
    return gastado >= BP_HER_TRABAJO || px + leido >= crece + BP_HER_PX_MIN || n >= BP_HC_FILAS || suma >= BP_HC_SUMA;
}

static bool bp_her_agotado(void) { return bp_hc_pasado(bp_hc.gastado, bp_hc.px, bp_hc.rehacer, bp_hc.n, bp_hc.suma); }

static bp_hc_marco *bp_hc_dentro(void) { return bp_hc.abiertos > 0 ? &bp_hc.m[bp_hc.abiertos - 1] : NULL; }

/* Lo que se hace ahora depende de lo gastado, también en lo que se guarda aparte de los formularios (bp_cupo.usos). */
static bp_hc_marco *bp_hc_depende(void) {
    bp_hc_marco *m = bp_hc_dentro();
    bp_cupo.usos++;
    bp_hc.veces++;
    if (m) m->cuenta = true;
    return m;
}

/* Algo quiere heredar: ¿puede? */
static bool bp_her_queda(void) {
    bp_hc_marco *m = bp_hc_depende();
    if (!bp_her_agotado()) return true;
    if (m) m->negada = true;
    return false;
}

static void bp_hc_gastar(int64_t c, int64_t px) {
    if (bp_hc.gastado < BP_HER_TRABAJO) bp_hc.gastado += c;
    if (bp_hc.px < bp_cupo.her_px + BP_HER_PX_MIN) bp_hc.px += px;
}

static void bp_her_cobrar(double coste, double pixeles) {
    bp_hc_marco *m = bp_hc_depende();
    const int64_t c = coste < 2.0 * BP_HER_TRABAJO ? (int64_t)ceil(coste) : 2 * (int64_t)BP_HER_TRABAJO;
    const int64_t px = (int64_t)ceil(fmin(pixeles, 1e15));
    if (m && m->clave.coste < BP_HER_TRABAJO) m->clave.coste += c;
    if (m && m->clave.px < bp_cupo.her_px + BP_HER_PX_MIN) m->clave.px += px;
    if (!(m && m->pagada)) bp_hc_gastar(c, px);
}

/* La fila de la textura p; con igual, además con la misma lista. -1: no la hay. */
static int bp_hc_buscar(const bp_her_pago *p, bool igual) {
    if (!bp_hc.cubo) return -1;
    for (int i = *bp_hc_cubo(p, igual); i >= 0; i = igual ? bp_hc.f[i].sig_igual : bp_hc.f[i].sig) {
        const bp_her_pago *q = &bp_hc.f[i].p;
        if (q->num == p->num && q->w == p->w && q->h == p->h && q->muestras == p->muestras && q->contexto == p->contexto && q->clave == p->clave &&
            (!igual || q->lista == p->lista) && (q->recursos == 0 || q->recursos == p->recursos) && bp_form_misma_region(q->bbox, p->bbox)) return i;
    }
    return -1;
}

/* No hay memoria: lo que se está dibujando no se guarda. */
static void bp_hc_falla(void) {
    for (int i = 0; i < bp_hc.abiertos; i++) bp_hc.m[i].cuenta = bp_hc.m[i].negada = true;
}

static int bp_hc_nueva(const bp_her_pago *p) {
    if (!bp_hc.cubo) {
        bp_hc.cubo = (int *)malloc(2u * BP_HC_CUBOS * sizeof(int));
        if (bp_hc.cubo) memset(bp_hc.cubo, 0xff, 2u * BP_HC_CUBOS * sizeof(int)); /* -1 */
    }
    if (bp_hc.cubo && bp_hc.n == bp_hc.cabe) {
        const int cabe = bp_hc.cabe ? 2 * bp_hc.cabe : 64;
        bp_hc_fila *f = (bp_hc_fila *)realloc(bp_hc.f, (size_t)cabe * sizeof(*f));
        if (f) {
            bp_hc.f = f;
            bp_hc.cabe = cabe;
        }
    }
    if (!bp_hc.cubo || bp_hc.n == bp_hc.cabe) {
        bp_hc_falla();
        return -1;
    }
    int *cubo = bp_hc_cubo(p, false), *igual = bp_hc_cubo(p, true);
    bp_hc.f[bp_hc.n] = (bp_hc_fila){*p, NULL, *cubo, *igual, -1, 0u};
    bp_hc.suma += p->n;
    bp_hc.rehacer += bp_hc_rehacer(p);
    *cubo = *igual = bp_hc.n;
    return bp_hc.n++;
}

/* La textura en curso usa la de esa fila. */
static void bp_hc_usar(int fila) {
    const bp_hc_marco *m = bp_hc_dentro();
    if (!m || fila < 0 || bp_hc.f[fila].ultimo >= m->desde) return;
    if (bp_hc.n_usos == bp_hc.caben) {
        const int caben = bp_hc.caben ? 2 * bp_hc.caben : 64;
        bp_hc_uso *u = (bp_hc_uso *)realloc(bp_hc.usos, (size_t)caben * sizeof(*u));
        if (!u) {
            bp_hc_falla();
            return;
        }
        bp_hc.usos = u;
        bp_hc.caben = caben;
    }
    bp_hc.usos[bp_hc.n_usos] = (bp_hc_uso){fila, bp_hc.f[fila].ultimo};
    bp_hc.f[fila].ultimo = bp_hc.n_usos++;
}

static void bp_hc_olvidar_usos(int desde) {
    while (bp_hc.n_usos > desde) {
        const bp_hc_uso *u = &bp_hc.usos[--bp_hc.n_usos];
        bp_hc.f[u->fila].ultimo = u->antes;
    }
}

/* Se va a dibujar la textura p. false: no hace falta cerrarla. */
static bool bp_hc_abrir(const bp_her_pago *p) {
    if (p->num <= 0 || p->recursos == BP_FORM_AJENOS || bp_hc.abiertos == BP_HC_MARCOS) return false;
    bp_hc.m[bp_hc.abiertos++] = (bp_hc_marco){*p, bp_hc.n_usos, bp_hc_buscar(p, false) >= 0, bp_her_agotado(), false, false};
    return true;
}

/* La lista de la textura p, que ha usado las de usos desde ahí: las de las suyas, sin repetir, y ella. NULL sin memoria. */
static bp_her_lista *bp_hc_escribir(bp_her_pago *p, int desde) {
    size_t n = 1;
    for (int i = desde; i < bp_hc.n_usos; i++) n += (size_t)bp_hc.f[bp_hc.usos[i].fila].lista->n;
    bp_her_lista *l = (bp_her_lista *)malloc(sizeof(*l) + n * sizeof(l->p[0]));
    if (!l) return NULL;
    l->usos = 1;
    l->n = 0;
    const unsigned yo = ++bp_hc.listas;
    for (int i = desde; i < bp_hc.n_usos; i++) {
        const bp_her_lista *de = bp_hc.f[bp_hc.usos[i].fila].lista;
        for (int k = 0; k < de->n; k++) {
            const int fila = bp_hc_buscar(&de->p[k], true);
            if (fila < 0 || bp_hc.f[fila].vista == yo) continue;
            bp_hc.f[fila].vista = yo;
            l->p[l->n++] = de->p[k];
        }
    }
    p->n = l->n + 1;
    p->coste += (int64_t)BP_HC_ANOTAR * p->n;
    l->p[l->n++] = *p;
    bp_her_lista *justa = (bp_her_lista *)realloc(l, sizeof(*l) + (size_t)l->n * sizeof(l->p[0]));
    return justa ? justa : l;
}

/* Ya está dibujada, y al final depende de los /Resources recursos. */
static bp_hc_cierre bp_hc_cerrar(int recursos) {
    bp_hc_marco m = bp_hc.m[--bp_hc.abiertos];
    bp_hc_marco *padre = bp_hc_dentro();
    bp_hc_cierre c = {NULL, (int8_t)(m.cuenta ? m.agotada : -1), m.agotada || !m.negada};
    int fila = -1;
    if (c.agotada == 0 && c.guardar && (m.clave.coste > 0 || bp_hc.n_usos > m.desde)) {
        uint64_t s = 0;
        for (int i = m.desde; i < bp_hc.n_usos; i++) {
            const bp_her_pago *q = &bp_hc.f[bp_hc.usos[i].fila].p;
            s += bp_hc_mezcla(bp_hc_cual(q), q->lista);
        }
        m.clave.recursos = recursos;
        m.clave.lista = bp_hc_mezcla(bp_hc_mezcla(s, (uint64_t)m.clave.coste), (uint64_t)m.clave.px);
        fila = bp_hc_buscar(&m.clave, true);
        if (fila < 0 || !bp_hc.f[fila].lista) {
            bp_her_lista *l = bp_hc_escribir(&m.clave, m.desde);
            if (l && fila < 0) {
                if (!m.pagada) bp_hc_gastar((int64_t)BP_HC_ANOTAR * m.clave.n, 0);
                fila = bp_hc_nueva(&m.clave);
            }
            if (fila >= 0) bp_hc.f[fila].lista = l;
            else bp_her_lista_soltar(l);
        }
        c.lista = fila >= 0 ? bp_her_lista_coger(bp_hc.f[fila].lista) : NULL;
        if (!c.lista) {
            bp_hc_falla();
            c.guardar = false;
        }
    }
    bp_hc_olvidar_usos(m.desde);
    if (c.lista) bp_hc_usar(fila);
    if (padre) {
        padre->cuenta |= m.cuenta;
        padre->negada |= m.negada;
    }
    return c;
}

/* La lista de una textura que no usa otras y ha costado eso, y sus píxeles: la que saldría de cerrarla. */
static bp_her_lista *bp_hc_suelta(bp_her_pago p, double coste) {
    p.coste = (int64_t)ceil(coste);
    p.px = (int64_t)p.w * p.h;
    p.lista = bp_hc_mezcla(bp_hc_mezcla(0, (uint64_t)p.coste), (uint64_t)p.px);
    return bp_hc_escribir(&p, bp_hc.n_usos);
}

static size_t bp_hc_bytes(const bp_her_lista *l) { return l ? sizeof(*l) + (size_t)l->n * sizeof(l->p[0]) : 0u; }

static void bp_hc_tirar(bp_hc_cierre *c) {
    bp_her_lista_soltar(c->lista);
    c->lista = NULL;
}

/* ¿Es e la de ahora, con el tope pasado o sin pasar? */
static bool bp_hc_toca(const bp_form_cache_entry *e) { return e->agotada < 0 || e->agotada == (bp_her_agotado() ? 1 : 0); }

/* ¿Saldría e igual si se dibujara ahora? */
static bool bp_hc_vale(const bp_form_cache_entry *e) {
    const bp_her_lista *l = e->lista;
    if (!l || bp_hc_buscar(&l->p[l->n - 1], true) >= 0) return true;
    int64_t gastado = bp_hc.gastado, px = bp_hc.px, rehacer = bp_hc.rehacer;
    int n = bp_hc.n, suma = bp_hc.suma;
    for (int i = 0; i < l->n; i++) {
        if (bp_hc_buscar(&l->p[i], true) >= 0) continue;
        if (bp_hc_buscar(&l->p[i], false) < 0) {
            gastado += l->p[i].coste;
            px += l->p[i].px;
        }
        suma += l->p[i].n;
        rehacer += bp_hc_rehacer(&l->p[i]);
        if (bp_hc_pasado(gastado, px, rehacer, ++n, suma)) return false;
    }
    return true;
}

/* Se usa e: la página paga lo que no hubiera pagado. */
static void bp_hc_pagar(const bp_form_cache_entry *e) {
    if (e->agotada < 0) return;
    bp_hc_marco *m = bp_hc_depende();
    if (m && e->agotada) m->negada = true;
    bp_her_lista *l = e->lista;
    if (!l) return;
    int fila = bp_hc_buscar(&l->p[l->n - 1], true);
    for (int i = 0; fila < 0 && i < l->n; i++) {
        int f = bp_hc_buscar(&l->p[i], true);
        if (f < 0) {
            if (bp_hc_buscar(&l->p[i], false) < 0) bp_hc_gastar(l->p[i].coste, l->p[i].px);
            f = bp_hc_nueva(&l->p[i]);
            if (f < 0) return;
        }
        if (i == l->n - 1) fila = f;
    }
    if (!bp_hc.f[fila].lista) bp_hc.f[fila].lista = bp_her_lista_coger(l);
    bp_hc_usar(fila);
}

static bp_hc_estado bp_hc_ahora(void) {
    const bp_hc_marco *m = bp_hc_dentro();
    return (bp_hc_estado){bp_hc.gastado, bp_hc.px, bp_hc.n, bp_hc.n_usos, bp_hc.abiertos, m ? *m : (bp_hc_marco){.desde = 0}};
}

/* Lo dibujado desde e se descarta. */
static void bp_hc_volver(const bp_hc_estado *e) {
    bp_hc_olvidar_usos(e->n_usos);
    while (bp_hc.n > e->n) bp_hc_quitar();
    bp_hc.gastado = e->gastado;
    bp_hc.px = e->px;
    bp_hc.abiertos = e->abiertos;
    if (e->abiertos > 0) bp_hc.m[e->abiertos - 1] = e->m;
}
