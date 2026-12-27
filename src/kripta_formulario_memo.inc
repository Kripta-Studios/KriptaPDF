/* Un formulario grande va directo la primera vez que sale en la página y después por su textura (bp_form_ya_directo). La textura que lo
 * lleva dentro sale de una forma u otra según lo que ya haya salido, y al dibujarla se apunta lo que lleva. Aquí queda lo que se ha
 * mirado y apuntado mientras se dibujaba cada textura, y qué otras ha usado: en otra página vale si allí se miraría lo mismo, y entonces apunta lo mismo.
 * Así reutilizarla es igual que volver a dibujarla. En la página en que se dibujó, o en que ya valió, vale siempre, y las que lleva dentro
 * también. */
enum { BP_MEMO_NADA, BP_MEMO_VALE, BP_MEMO_LIBRE, BP_MEMO_YA, BP_MEMO_APUNTA, BP_MEMO_REPITE, BP_MEMO_TOPE, BP_MEMO_USA, BP_MEMO_LLENO };
#define BP_MEMO_SUCESOS 4096
#define BP_MEMO_SUCESOS_MAX 65536 /* los que pasen de BP_MEMO_SUCESOS, en memoria aparte: 512 KB */
#define BP_MEMO_REPETIR 4096 /* texturas que se rehacen por página; vaciando las cachés sin parar, unas 500 en los casos de la prueba */
#define BP_MEMO_VALIDAS 512
#define BP_MEMO_VALIDAS_MAX 16384 /* igual, con su tabla: 352 KB */
#define BP_MEMO_DENTRO 4096 /* las que se apuntan de una textura, si la página pasa de BP_MEMO_VALIDAS */
typedef struct { int tipo, dato; } bp_memo_paso;
typedef struct { unsigned id, orden, huella; uint16_t sig; bool fuera, usa; } bp_memo_textura;
/* Las que no caben en bp_memo.v: cabe, potencia de dos, y detrás sus tablas: 2 · cabe sitios con el índice más uno por el id, y cabe con el de
 * la primera de cada huella; las demás, por sig. */
typedef struct bp_memo_tabla { int cabe; bp_memo_textura v[]; } bp_memo_tabla;
static _Thread_local struct {
    bp_memo_paso s[BP_MEMO_SUCESOS], *mas_s; /* mas_s, si no es NULL, en vez de s; caben_s */
    int caben_s;
    int n;
    unsigned ini;  /* el número de orden de s[0]; los de antes se han olvidado */
    unsigned usos; /* cuántos de bp_cupo.usos son de aquí */
    bp_memo_textura v[BP_MEMO_VALIDAS]; /* las texturas que ya valen en esta página, y desde cuándo; fuera: aquello se descartó */
    bp_memo_tabla *mas_v;               /* si no es NULL, en vez de v */
    int nv;
    bool perdida; /* alguna no ha cabido */
    int rehechas;
} bp_memo;

static inline unsigned bp_memo_orden(void) { return bp_memo.ini + (unsigned)bp_memo.n; }

/* Lo de antes ya no hace falta: no se está dibujando ninguna textura. */
static inline void bp_memo_olvidar(void) {
    bp_memo.ini += (unsigned)bp_memo.n;
    bp_memo.n = 0;
}

static inline bp_memo_paso *bp_memo_pasos(void) { return bp_memo.mas_s ? bp_memo.mas_s : bp_memo.s; }
static inline bp_memo_textura *bp_memo_texturas(void) { return bp_memo.mas_v ? bp_memo.mas_v->v : bp_memo.v; }

/* Empieza una página, o este hilo puede no volver a dibujar. */
static void bp_memo_pagina(void) {
    bp_memo_olvidar();
    free(bp_memo.mas_s);
    free(bp_memo.mas_v);
    bp_memo.mas_s = NULL;
    bp_memo.mas_v = NULL;
    bp_memo.nv = bp_memo.rehechas = 0;
    bp_memo.perdida = false;
}

static bool bp_memo_mas_pasos(void) {
    const int caben = 4 * (bp_memo.mas_s ? bp_memo.caben_s : BP_MEMO_SUCESOS);
    bp_memo_paso *s = caben <= BP_MEMO_SUCESOS_MAX ? (bp_memo_paso *)realloc(bp_memo.mas_s, (size_t)caben * sizeof(*s)) : NULL;
    if (!s) return false;
    if (!bp_memo.mas_s) memcpy(s, bp_memo.s, sizeof(bp_memo.s));
    bp_memo.mas_s = s;
    bp_memo.caben_s = caben;
    return true;
}

static void bp_memo_suceso(int tipo, int dato) {
    if (bp_memo.n == (bp_memo.mas_s ? bp_memo.caben_s : BP_MEMO_SUCESOS) && !bp_memo_mas_pasos())
        bp_memo_olvidar(); /* las que se están dibujando quedan solo para esta página */
    bp_memo_pasos()[bp_memo.n++] = (bp_memo_paso){tipo, dato};
    if (tipo <= BP_MEMO_VALE) return;
    bp_memo.usos++;
    bp_cupo.usos++;
}

/* El sitio de id en la tabla: el suyo o el primero libre. */
static uint16_t *bp_memo_hueco(bp_memo_tabla *t, unsigned id) {
    uint16_t *const sitios = (uint16_t *)(void *)(t->v + t->cabe);
    unsigned h = id * 2654435761u >> 16;
    while (sitios[h &= 2u * (unsigned)t->cabe - 1u] != 0 && t->v[sitios[h] - 1].id != id) h++;
    return &sitios[h];
}

/* Dónde está id, valga o no; -1, si no está. */
static int bp_memo_donde(unsigned id) {
    if (bp_memo.mas_v) return (int)*bp_memo_hueco(bp_memo.mas_v, id) - 1;
    for (int i = 0; i < bp_memo.nv; i++) if (bp_memo.v[i].id == id) return i;
    return -1;
}

static int bp_memo_valida(unsigned id) {
    const int i = bp_memo_donde(id);
    return i >= 0 && !bp_memo_texturas()[i].fuera ? i : -1;
}

/* La primera de ese cubo de huellas. */
static uint16_t *bp_memo_cubo(bp_memo_tabla *t, unsigned huella) {
    return (uint16_t *)(void *)(t->v + t->cabe) + 2 * t->cabe + (huella * 2654435761u >> 16 & ((unsigned)t->cabe - 1u));
}

/* De una textura puede haber varias versiones, cada una con su id. La que se usaría en esta página es la que valió antes; -1, si no vale ninguna. */
static int bp_memo_version(unsigned huella) {
    const bp_memo_textura *const v = bp_memo_texturas();
    int mejor = -1;
    for (int i = bp_memo.mas_v ? (int)*bp_memo_cubo(bp_memo.mas_v, huella) - 1 : bp_memo.nv - 1; i >= 0; i = bp_memo.mas_v ? (int)v[i].sig - 1 : i - 1) {
        if (v[i].huella == huella && !v[i].fuera && (mejor < 0 || (int)(v[i].orden - v[mejor].orden) < 0)) mejor = i;
    }
    return mejor;
}

/* Pone v[i] en las tablas. */
static void bp_memo_colocar(bp_memo_tabla *t, int i) {
    uint16_t *const cubo = bp_memo_cubo(t, t->v[i].huella);
    *bp_memo_hueco(t, t->v[i].id) = (uint16_t)(i + 1);
    t->v[i].sig = *cubo;
    *cubo = (uint16_t)(i + 1);
}

static bool bp_memo_mas_texturas(void) {
    const int cabe = bp_memo.mas_v ? 2 * bp_memo.mas_v->cabe : 4 * BP_MEMO_VALIDAS;
    if (cabe > BP_MEMO_VALIDAS_MAX) return false;
    bp_memo_tabla *t = (bp_memo_tabla *)calloc(1, sizeof(*t) + (size_t)cabe * (sizeof(t->v[0]) + 3u * sizeof(uint16_t)));
    if (!t) return false;
    t->cabe = cabe;
    memcpy(t->v, bp_memo_texturas(), (size_t)bp_memo.nv * sizeof(t->v[0]));
    for (int i = 0; i < bp_memo.nv; i++) bp_memo_colocar(t, i);
    free(bp_memo.mas_v);
    bp_memo.mas_v = t;
    return true;
}

/* apunta: ha apuntado algo, y volver a mirarla daría otra cosa. */
static void bp_memo_validar(unsigned id, unsigned huella, bool apunta) {
    int i = bp_memo_donde(id);
    if (i >= 0 && !bp_memo_texturas()[i].fuera) return;
    if (i < 0) {
        if (bp_memo.nv == (bp_memo.mas_v ? bp_memo.mas_v->cabe : BP_MEMO_VALIDAS) && !bp_memo_mas_texturas()) {
            bp_memo.perdida = true; /* se mirará cada vez */
            return;
        }
        i = bp_memo.nv++;
        bp_memo_texturas()[i] = (bp_memo_textura){.id = id, .huella = huella};
        if (bp_memo.mas_v) bp_memo_colocar(bp_memo.mas_v, i);
    }
    bp_memo_texturas()[i].orden = bp_memo_orden();
    bp_memo_texturas()[i].fuera = false;
    bp_memo_suceso(apunta ? BP_MEMO_VALE : BP_MEMO_NADA, (int)id);
}

/* Las que lleva dentro la textura de m. */
static void bp_memo_validar_dentro(const bp_form_memo *m) {
    if (m->nd == 0) return; /* lista puede ser NULL */
    const int *const id = m->lista + m->n, *const huella = id + m->nd + m->nu;
    for (int k = 0; k < m->nd; k++) bp_memo_validar((unsigned)id[k], (unsigned)huella[k], true);
}

/* Lo dibujado desde el orden desde no queda, o se va a dibujar otra vez: lo que valió entonces se mirará de nuevo. */
static void bp_memo_volver(unsigned desde) {
    bp_memo_textura *const v = bp_memo_texturas();
    for (int i = 0; i < bp_memo.nv; i++) if ((int)(v[i].orden - desde) >= 0) v[i].fuera = true;
}

/* Se usa una textura de m, que vale solo en esta página, se dibujó en algo que se descartó y ahora paga lo suyo: las de dentro también valen. */
static void bp_memo_recuperar(const bp_form_memo *m) {
    for (int i = 0; i < bp_memo.nv; i++) {
        const bp_memo_textura v = bp_memo_texturas()[i];
        if (v.fuera && (int)(v.orden - m->desde) >= 0 && (int)(m->hasta - v.orden) > 0) bp_memo_validar(v.id, v.huella, true);
    }
}

/* Dentro de una textura (en_textura), se ha decidido según si el formulario obj ya ha salido. */
static inline bool bp_memo_mirar(int obj, bool en_textura) {
    const bool ya = bp_form_ya_directo(obj);
    if (en_textura) bp_memo_suceso(ya ? BP_MEMO_YA : BP_MEMO_LIBRE, obj);
    return ya;
}
static inline bool bp_memo_repetidos(bool en_textura) { /* ¿ha llegado la página a BP_FORM_REPETICIONES? */
    if (en_textura) bp_memo_suceso(BP_MEMO_TOPE, 0);
    return bp_form_n_repetidos >= BP_FORM_REPETICIONES;
}
static void bp_memo_marcar(int obj, bool en_textura) {
    if (en_textura) {
        if (bp_form_ya_directo(obj)) {
            bp_memo_suceso(BP_MEMO_YA, obj);
            bp_memo_suceso(BP_MEMO_REPITE, 1);
        } else {
            bp_memo_suceso(BP_MEMO_APUNTA, obj);
        }
    }
    bp_form_marcar_directo(obj);
}

/* Lo que ha pasado desde el orden desde, cuando había habia formularios apuntados, en m, con sitio para BP_FORM_DIRECTOS en obj, caben en dentro y BP_MEMO_VALIDAS en usa.
 * false si no se puede resumir. */
static bool bp_memo_leer(unsigned desde, int habia, bp_form_memo *m, int *obj, int *dentro, int caben, int *usa) {
    if ((int)(desde - bp_memo.ini) < 0 || bp_memo.perdida) return false;
    const bp_memo_paso *const s = bp_memo_pasos();
    bool tope = false;
    int hay = habia;
    for (int i = (int)(desde - bp_memo.ini); i < bp_memo.n; i++) {
        const int tipo = s[i].tipo, dato = s[i].dato;
        if (tipo == BP_MEMO_NADA) continue;
        if (tipo == BP_MEMO_VALE) {
            if (m->nd == caben) return false;
            dentro[m->nd++] = dato;
        } else if (tipo == BP_MEMO_USA) { /* una textura de antes, que ahora saldría de otra forma */
            const int v = bp_memo_valida((unsigned)dato);
            if (v < 0) return false;
            int k = 0;
            while (k < m->nu && usa[k] != dato) k++;
            if (k == m->nu && (int)(bp_memo_texturas()[v].orden - desde) < 0) {
                if (k == BP_MEMO_VALIDAS) return false;
                usa[m->nu++] = dato;
            }
        } else if (tipo == BP_MEMO_REPITE) {
            m->rep += dato;
        } else if (tipo == BP_MEMO_TOPE) {
            tope = true;
        } else if (tipo == BP_MEMO_LLENO) { /* una de dentro, ya hecha, que se llena: solo si empieza igual */
            m->lleno = habia + 1;
        } else {
            int k = 0;
            while (k < m->n && obj[k] >> 3 != dato) k++;
            if (hay == BP_FORM_DIRECTOS && tipo == BP_MEMO_YA && (k == m->n || !(obj[k] & 6))) { /* lleno: cuentan todos, hayan salido o no */
                m->lleno = habia + 1;
                continue;
            }
            hay += tipo == BP_MEMO_APUNTA;
            if (k == m->n) {
                if (k == BP_FORM_DIRECTOS || dato <= 0 || dato > INT_MAX / 8) return false;
                obj[m->n++] = dato * 8 + (tipo == BP_MEMO_YA ? 2 : 1);
            } else if (tipo == BP_MEMO_YA && !(obj[k] & 6)) {
                return false; /* no había salido y ahora consta que sí: se ha llenado la lista */
            }
            if (tipo == BP_MEMO_APUNTA) obj[k] |= 4;
        }
    }
    if (m->lleno && hay != bp_form_n_directos) return false; /* algo de esto se descartó y se ha dibujado otra vez: no se sabe cuándo se llenó */
    m->tenia = bp_form_n_repetidos - m->rep;
    if (tope) {
        if (bp_form_n_repetidos < BP_FORM_REPETICIONES) m->tope = 1;
        else if (bp_form_n_repetidos - m->rep >= BP_FORM_REPETICIONES) m->tope = 2;
        else m->tope = 3;
    }
    return true;
}

/* Lo mismo, en m. false: la textura vale solo en esta página. */
static bool bp_memo_resumir(unsigned desde, int habia, bp_form_memo *m) {
    memset(m, 0, sizeof(*m));
    if (desde == bp_memo_orden()) return true;
    int obj[BP_FORM_DIRECTOS], pocas[BP_MEMO_VALIDAS], usa[BP_MEMO_VALIDAS];
    int *const muchas = bp_memo.nv > BP_MEMO_VALIDAS ? (int *)malloc(BP_MEMO_DENTRO * sizeof(int)) : NULL, *const dentro = muchas ? muchas : pocas;
    bool bien = bp_memo_leer(desde, habia, m, obj, dentro, muchas ? BP_MEMO_DENTRO : BP_MEMO_VALIDAS, usa);
    if (bien && m->n + m->nd + m->nu > 0) {
        m->lista = (int *)malloc((size_t)(m->n + 2 * (m->nd + m->nu)) * sizeof(int));
        bien = m->lista != NULL;
        if (bien) {
            memcpy(m->lista, obj, (size_t)m->n * sizeof(int));
            memcpy(m->lista + m->n, dentro, (size_t)m->nd * sizeof(int));
            memcpy(m->lista + m->n + m->nd, usa, (size_t)m->nu * sizeof(int));
            int *const id = m->lista + m->n;
            for (int k = 0; k < m->nd + m->nu; k++) {
                const int i = bp_memo_donde((unsigned)id[k]);
                bien = bien && i >= 0;
                id[m->nd + m->nu + k] = i >= 0 ? (int)bp_memo_texturas()[i].huella : 0;
            }
            if (!bien) free(m->lista);
        }
    }
    free(muchas);
    if (!bien) {
        *m = (bp_form_memo){.desde = desde, .hasta = bp_memo_orden()};
    } else if (m->n > 0 || m->nd > 0 || m->nu > 0 || m->rep > 0 || m->tope || m->lleno) {
        static unsigned ids;
        do m->id = __atomic_add_fetch(&ids, 1u, __ATOMIC_RELAXED);
        while (m->id == 0u);
    }
    return bien;
}

/* ¿Apunta algo? */
static bool bp_memo_apunta(const bp_form_memo *m) {
    bool apunta = m->rep > 0 || m->nd > 0;
    for (int k = 0; k < m->n; k++) apunta = apunta || (m->lista[k] & 4);
    return apunta;
}

/* ¿Lleva dentro alguno que iba directo por ser la primera vez? Ahora no iría. */
static bool bp_memo_directos(const bp_form_memo *m) {
    for (int k = 0; k < m->n; k++) if (m->lista[k] & 4) return true;
    return false;
}

/* ¿Saldría igual dibujada ahora? */
static bool bp_memo_cumple(const bp_form_memo *m) {
    if (m->id == 0) return true;
    if ((m->tope == 1 && bp_form_n_repetidos + m->rep >= BP_FORM_REPETICIONES) ||
        (m->tope == 2 && bp_form_n_repetidos < BP_FORM_REPETICIONES) || (m->tope == 3 && bp_form_n_repetidos != m->tenia)) return false;
    for (int k = 0; k < m->nd + m->nu; k++) { /* las de dentro aún no han valido, en ninguna versión; de las de antes se usaría la misma */
        const int *const id = &m->lista[m->n + k], v = bp_memo_version((unsigned)id[m->nd + m->nu]);
        if (k < m->nd ? v >= 0 : v < 0 || bp_memo_texturas()[v].id != (unsigned)*id) return false;
    }
    if (m->lleno && bp_form_n_directos != m->lleno - 1) return false; /* se llenaría en otro */
    int nuevos = 0;
    for (int k = 0; k < m->n; k++) {
        if (bp_form_ya_directo(m->lista[k] >> 3) != ((m->lista[k] & 2) != 0)) return false;
        nuevos += (m->lista[k] & 4) != 0;
    }
    return nuevos == 0 || m->lleno || bp_form_n_directos + nuevos < BP_FORM_DIRECTOS;
}

/* Se usa: si es la primera vez en la página, pasa lo mismo que al dibujarla. Si ya valía, no; y si ahora saldría de otra forma, queda dicho. */
static void bp_memo_usar(const bp_form_memo *m) {
    if (m->id == 0) return;
    if (bp_memo_valida(m->id) >= 0) {
        bp_memo_suceso(BP_MEMO_USA, (int)m->id);
        return;
    }
    bp_memo_validar_dentro(m);
    for (int k = 0; k < m->nu; k++) bp_memo_suceso(BP_MEMO_USA, m->lista[m->n + m->nd + k]);
    bp_memo_validar(m->id, m->huella, bp_memo_apunta(m) || m->n > 0 || m->nu > 0 || m->lleno);
    if (m->tope) bp_memo_suceso(BP_MEMO_TOPE, 0);
    if (m->lleno) bp_memo_suceso(BP_MEMO_LLENO, 0);
    for (int k = 0; k < m->n; k++) {
        const int obj = m->lista[k] >> 3;
        bp_memo_suceso(m->lista[k] & 2 ? BP_MEMO_YA : BP_MEMO_LIBRE, obj);
        if (!(m->lista[k] & 4)) continue;
        bp_memo_suceso(BP_MEMO_APUNTA, obj);
        bp_form_marcar_directo(obj);
    }
    if (m->rep) bp_memo_suceso(BP_MEMO_REPITE, m->rep);
    bp_form_n_repetidos += m->rep;
}

/* Lo de m, que se cumple y no apunta nada más que repeticiones, pasa otra vez. */
static void bp_memo_otra_vez(const bp_form_memo *m) {
    for (int k = 0; k < m->nu; k++) bp_memo_suceso(BP_MEMO_USA, m->lista[m->n + m->nd + k]);
    if (m->tope) bp_memo_suceso(BP_MEMO_TOPE, 0);
    if (m->lleno) bp_memo_suceso(BP_MEMO_LLENO, 0);
    for (int k = 0; k < m->n; k++) bp_memo_suceso(m->lista[k] & 2 ? BP_MEMO_YA : BP_MEMO_LIBRE, m->lista[k] >> 3);
    if (m->rep) bp_memo_suceso(BP_MEMO_REPITE, m->rep);
    bp_form_n_repetidos += m->rep;
}

/* Una textura que ya valía en la página y se ha expulsado de la caché: la página se pone como estaba cuando se dibujó, se dibuja otra vez y
 * se deja como estaba ahora. Así no importa qué se haya expulsado. */
typedef struct bp_memo_estado {
    int directos[BP_FORM_DIRECTOS], n_directos, repetidos, n, nv;
    unsigned ini;
    bool perdida;
    bp_memo_textura v[BP_MEMO_VALIDAS];
    bp_memo_tabla *mas_v;
    struct bp_memo_estado *fuera; /* si se rehace dentro de otra que también se rehace, lo que había al empezar aquella */
} bp_memo_estado;
static _Thread_local bp_memo_estado *bp_memo_aparte; /* la última que se está rehaciendo */

/* La textura id, que valía al empezar alguna de las que se están rehaciendo por fuera de s, o NULL. */
static const bp_memo_textura *bp_memo_de_fuera(const bp_memo_estado *s, unsigned id) {
    for (s = s->fuera; s; s = s->fuera) {
        const bp_memo_textura *v = s->mas_v ? s->mas_v->v : s->v;
        int i = s->mas_v ? (int)*bp_memo_hueco(s->mas_v, id) - 1 : 0;
        while (!s->mas_v && i < s->nv && v[i].id != id) i++;
        if (i >= 0 && i < s->nv && !v[i].fuera) return &v[i];
    }
    return NULL;
}

static bp_memo_estado *bp_memo_repetir(const bp_form_memo *m) {
    bp_memo_estado *s = (bp_memo_estado *)malloc(sizeof(*s));
    if (!s) return NULL;
    for (int k = 0; k < m->nu; k++) {
        const int i = bp_memo_donde((unsigned)m->lista[m->n + m->nd + k]);
        if (i >= 0) bp_memo_texturas()[i].usa = true;
    }
    memcpy(s->directos, bp_form_directos, sizeof(s->directos));
    memcpy(s->v, bp_memo.v, sizeof(s->v));
    s->n_directos = bp_form_n_directos;
    s->repetidos = bp_form_n_repetidos;
    s->n = bp_memo.n;
    s->nv = bp_memo.nv;
    s->mas_v = bp_memo.mas_v;
    s->perdida = bp_memo.perdida;
    s->ini = bp_memo.ini;
    bp_memo.rehechas++;
    bp_form_n_directos = 0;
    for (int k = 0; k < m->n; k++) if (m->lista[k] & 2) bp_form_directos[bp_form_n_directos++] = m->lista[k] >> 3;
    while (m->lleno && bp_form_n_directos < m->lleno - 1) bp_form_directos[bp_form_n_directos++] = -1; /* tantos como había */
    bp_form_n_repetidos = m->tenia;
    bp_memo.nv = 0;
    bp_memo.mas_v = NULL;
    bp_memo.perdida = false;
    bp_memo_textura *const v = s->mas_v ? s->mas_v->v : s->v;
    for (int i = 0; i < s->nv; i++) {
        if (!v[i].usa) continue;
        v[i].usa = false;
        bp_memo.v[bp_memo.nv++] = v[i]; /* no más de BP_MEMO_VALIDAS */
    }
    s->fuera = bp_memo_aparte;
    bp_memo_aparte = s;
    for (int k = 0; s->fuera && k < m->nu; k++) { /* la de fuera solo tiene las que usó ella */
        const unsigned id = (unsigned)m->lista[m->n + m->nd + k];
        const bp_memo_textura *x = bp_memo_donde(id) < 0 ? bp_memo_de_fuera(s, id) : NULL;
        if (x) bp_memo.v[bp_memo.nv++] = *x;
    }
    return s;
}

static void bp_memo_reponer(bp_memo_estado *s) {
    if (!s) return;
    bp_memo_aparte = s->fuera;
    memcpy(bp_form_directos, s->directos, sizeof(s->directos));
    memcpy(bp_memo.v, s->v, sizeof(s->v));
    bp_form_n_directos = s->n_directos;
    bp_form_n_repetidos = s->repetidos;
    bp_memo.nv = s->nv;
    free(bp_memo.mas_v);
    bp_memo.mas_v = s->mas_v;
    bp_memo.perdida = s->perdida;
    if (bp_memo.ini == s->ini) bp_memo.n = s->n;
    free(s);
}
