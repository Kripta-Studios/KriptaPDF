/* Un formulario grande va directo la primera vez que sale en la página y después por su textura (bp_form_ya_directo). La textura que lo
 * lleva dentro sale de una forma u otra según lo que ya haya salido, y al dibujarla se apunta lo que lleva. Aquí queda lo que se ha
 * mirado y apuntado mientras se dibujaba cada textura, y qué otras ha usado: en otra página vale si allí se miraría lo mismo, y entonces apunta lo mismo.
 * Así reutilizarla es igual que volver a dibujarla. En la página en que se dibujó, o en que ya valió, vale siempre, y las que lleva dentro
 * también. */
enum { BP_MEMO_NADA, BP_MEMO_VALE, BP_MEMO_LIBRE, BP_MEMO_YA, BP_MEMO_APUNTA, BP_MEMO_REPITE, BP_MEMO_TOPE, BP_MEMO_USA, BP_MEMO_LLENO };
#define BP_MEMO_SUCESOS 4096
#define BP_MEMO_REPETIR 4096 /* texturas que se rehacen por página; vaciando las cachés sin parar, unas 500 en los casos de la prueba */
#define BP_MEMO_VALIDAS 512
static _Thread_local struct {
    struct { int tipo, dato; } s[BP_MEMO_SUCESOS];
    int n;
    unsigned ini;  /* el número de orden de s[0]; los de antes se han olvidado */
    unsigned usos; /* cuántos de bp_cupo.usos son de aquí */
    struct { unsigned id, orden; bool fuera; } v[BP_MEMO_VALIDAS]; /* las texturas que ya valen en esta página, y desde cuándo; fuera: aquello se descartó */
    int nv;
    int rehechas;
} bp_memo;

static inline unsigned bp_memo_orden(void) { return bp_memo.ini + (unsigned)bp_memo.n; }

/* Lo de antes ya no hace falta: no se está dibujando ninguna textura. */
static inline void bp_memo_olvidar(void) {
    bp_memo.ini += (unsigned)bp_memo.n;
    bp_memo.n = 0;
}

static void bp_memo_suceso(int tipo, int dato) {
    if (bp_memo.n == BP_MEMO_SUCESOS) bp_memo_olvidar(); /* las que se están dibujando quedan solo para esta página */
    bp_memo.s[bp_memo.n].tipo = tipo;
    bp_memo.s[bp_memo.n++].dato = dato;
    if (tipo <= BP_MEMO_VALE) return;
    bp_memo.usos++;
    bp_cupo.usos++;
}

static int bp_memo_valida(unsigned id) {
    for (int i = 0; i < bp_memo.nv; i++) if (bp_memo.v[i].id == id && !bp_memo.v[i].fuera) return i;
    return -1;
}

/* apunta: ha apuntado algo, y volver a mirarla daría otra cosa. */
static void bp_memo_validar(unsigned id, bool apunta) {
    int i = 0;
    while (i < bp_memo.nv && bp_memo.v[i].id != id) i++;
    if (i == BP_MEMO_VALIDAS || (i < bp_memo.nv && !bp_memo.v[i].fuera)) return; /* llena, se mirará cada vez */
    if (i == bp_memo.nv) bp_memo.nv++;
    bp_memo.v[i].id = id;
    bp_memo.v[i].orden = bp_memo_orden();
    bp_memo.v[i].fuera = false;
    bp_memo_suceso(apunta ? BP_MEMO_VALE : BP_MEMO_NADA, (int)id);
}

/* Lo dibujado desde el orden desde no queda, o se va a dibujar otra vez: lo que valió entonces se mirará de nuevo. */
static void bp_memo_volver(unsigned desde) {
    for (int i = 0; i < bp_memo.nv; i++) if ((int)(bp_memo.v[i].orden - desde) >= 0) bp_memo.v[i].fuera = true;
}

/* Se usa una textura de m, que vale solo en esta página, se dibujó en algo que se descartó y ahora paga lo suyo: las de dentro también valen. */
static void bp_memo_recuperar(const bp_form_memo *m) {
    for (int i = 0; i < bp_memo.nv; i++) {
        const unsigned o = bp_memo.v[i].orden;
        if (bp_memo.v[i].fuera && (int)(o - m->desde) >= 0 && (int)(m->hasta - o) > 0) bp_memo_validar(bp_memo.v[i].id, true);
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

/* Lo que ha pasado desde el orden desde, cuando había habia formularios apuntados, en m, con sitio para obj, dentro y usa en BP_FORM_DIRECTOS y BP_MEMO_VALIDAS. false si no se
 * puede resumir. */
static bool bp_memo_leer(unsigned desde, int habia, bp_form_memo *m, int *obj, int *dentro, int *usa) {
    if ((int)(desde - bp_memo.ini) < 0 || bp_memo.nv == BP_MEMO_VALIDAS) return false;
    bool tope = false;
    int hay = habia;
    for (int i = (int)(desde - bp_memo.ini); i < bp_memo.n; i++) {
        const int tipo = bp_memo.s[i].tipo, dato = bp_memo.s[i].dato;
        if (tipo == BP_MEMO_NADA) continue;
        if (tipo == BP_MEMO_VALE) {
            if (m->nd == BP_MEMO_VALIDAS) return false;
            dentro[m->nd++] = dato;
        } else if (tipo == BP_MEMO_USA) { /* una textura de antes, que ahora saldría de otra forma */
            const int v = bp_memo_valida((unsigned)dato);
            if (v < 0) return false;
            int k = 0;
            while (k < m->nu && usa[k] != dato) k++;
            if (k == m->nu && (int)(bp_memo.v[v].orden - desde) < 0) usa[m->nu++] = dato; /* no más de BP_MEMO_VALIDAS: son distintas y valen */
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
    int obj[BP_FORM_DIRECTOS], dentro[BP_MEMO_VALIDAS], usa[BP_MEMO_VALIDAS];
    bool bien = bp_memo_leer(desde, habia, m, obj, dentro, usa);
    if (bien && m->n + m->nd + m->nu > 0) {
        m->lista = (int *)malloc((size_t)(m->n + m->nd + m->nu) * sizeof(int));
        bien = m->lista != NULL;
        if (bien) {
            memcpy(m->lista, obj, (size_t)m->n * sizeof(int));
            memcpy(m->lista + m->n, dentro, (size_t)m->nd * sizeof(int));
            memcpy(m->lista + m->n + m->nd, usa, (size_t)m->nu * sizeof(int));
        }
    }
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
    for (int k = 0; k < m->nd + m->nu; k++) { /* las de dentro aún no han valido, y las de antes sí */
        if ((bp_memo_valida((unsigned)m->lista[m->n + k]) >= 0) != (k >= m->nd)) return false;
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
    const int v = bp_memo_valida(m->id);
    const bool apunta = bp_memo_apunta(m);
    if (v >= 0 && (apunta || !bp_memo_cumple(m))) {
        bp_memo_suceso(BP_MEMO_USA, (int)m->id);
        return;
    }
    for (int k = 0; v < 0 && k < m->nd; k++) bp_memo_validar((unsigned)m->lista[m->n + k], true);
    for (int k = 0; k < m->nu; k++) bp_memo_suceso(BP_MEMO_USA, m->lista[m->n + m->nd + k]);
    if (v < 0) bp_memo_validar(m->id, apunta || m->n > 0 || m->nu > 0 || m->lleno);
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
typedef struct {
    int directos[BP_FORM_DIRECTOS], n_directos, repetidos, n, nv;
    unsigned ini;
    struct { unsigned id, orden; bool fuera; } v[BP_MEMO_VALIDAS];
} bp_memo_estado;

static bp_memo_estado *bp_memo_repetir(const bp_form_memo *m) {
    bp_memo_estado *s = (bp_memo_estado *)malloc(sizeof(*s));
    if (!s) return NULL;
    memcpy(s->directos, bp_form_directos, sizeof(s->directos));
    memcpy(s->v, bp_memo.v, sizeof(s->v));
    s->n_directos = bp_form_n_directos;
    s->repetidos = bp_form_n_repetidos;
    s->n = bp_memo.n;
    s->nv = bp_memo.nv;
    s->ini = bp_memo.ini;
    bp_memo.rehechas++;
    bp_form_n_directos = 0;
    for (int k = 0; k < m->n; k++) if (m->lista[k] & 2) bp_form_directos[bp_form_n_directos++] = m->lista[k] >> 3;
    while (m->lleno && bp_form_n_directos < m->lleno - 1) bp_form_directos[bp_form_n_directos++] = -1; /* tantos como había */
    bp_form_n_repetidos = m->tenia;
    bp_memo.nv = 0;
    for (int i = 0; i < s->nv; i++) {
        int k = 0;
        while (k < m->nu && (unsigned)m->lista[m->n + m->nd + k] != s->v[i].id) k++;
        if (k < m->nu) memcpy(&bp_memo.v[bp_memo.nv++], &s->v[i], sizeof(bp_memo.v[0]));
    }
    return s;
}

static void bp_memo_reponer(bp_memo_estado *s) {
    if (!s) return;
    memcpy(bp_form_directos, s->directos, sizeof(s->directos));
    memcpy(bp_memo.v, s->v, sizeof(s->v));
    bp_form_n_directos = s->n_directos;
    bp_form_n_repetidos = s->repetidos;
    bp_memo.nv = s->nv;
    if (bp_memo.ini == s->ini) bp_memo.n = s->n;
    free(s);
}
