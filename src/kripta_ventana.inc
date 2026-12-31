/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una ventana de la página, igual que ese trozo de la página entera (Kripta Studios, 2026-12-26). Incluido por bp_render.c.
 *
 * Un formulario va directo o por una textura según su tamaño y el de la superficie, y según si ya ha salido en la página. Con una
 * ventana (bp_render_opts.use_viewport), la superficie es más pequeña y parte de lo que ya ha salido queda fuera: el mismo formulario
 * iría por otro camino, y sus bordes no serían los de la página. Aquí se apunta cómo sería la superficie con la página entera, y se
 * decide con ella. */

/* Con una ventana, las medidas de la superficie de la que habla bp_c1_entera. w 0: no la hay, o lo que se dibuja no es un trozo de la
 * página: una textura o la celda de un mosaico, que son siempre enteras. */
typedef struct bp_vt_medidas {
    int w, h;
} bp_vt_medidas;
static _Thread_local bp_vt_medidas bp_vt;
static bool bp_vt_hay(void) { return bp_vt.w > 0; }
static _Thread_local bool bp_vt_movida; /* se pinta una ventana, también al dibujar una textura o una celda */
bool bp_vt_en_ventana(void) { return bp_vt_movida; }
static _Thread_local size_t bp_vt_mirado; /* bytes de contenido, en esta página (bp_vt_mirar) */
#define BP_VT_TROZOS 32
#define BP_VT_LADO 32768 /* la página más grande con que se compara, en píxeles de lado */
/* Los del tamaño de la página que han salido ya, movidos, y cuántos había apuntados entonces en bp_form_directos: en la página van por su
 * textura, y la copia en su sitio se dibuja con lo que había salido al hacerla (bp_form_falta.bordes). La ventana, también. Los que
 * no caben en una textura van directos, cada copia con lo que haya salido hasta ella: no se apuntan. */
#define BP_VT_MOVIDOS 16
static _Thread_local struct { int num, directos; } bp_vt_movidos[BP_VT_MOVIDOS];
static _Thread_local int bp_vt_n_movidos;
static _Thread_local int bp_vt_trozos; /* formularios repetidos que, en vez de por la textura de la página, van directos */

/* Matrices de la ventana, y las mismas en la página entera. Mover el origen cambia el último bit de e y f, y si el borde de una muestra cae
 * justo en el centro de un píxel, ese bit decide a qué lado va: las imágenes se pintan con la de la página (bp_vt_pagina). Se apunta
 * cada una al hacerse, en grupos de cuatro donde sale la que lleva más sin usarse; de la que ya no está, se usa la de la ventana. */
#define BP_VT_GRUPOS 16
typedef struct bp_vt_par {
    bp_mat ventana, pagina;
    uint64_t uso; /* cuándo se usó por última vez (bp_vt_reloj) */
} bp_vt_par;
static _Thread_local bp_vt_par bp_vt_pares[BP_VT_GRUPOS][4];
static _Thread_local bp_vt_par bp_vt_base; /* con las que empieza la página */
static _Thread_local uint64_t bp_vt_reloj;

/* El último que quedó fuera sin que mirarlo hiciera más que gastar. Otra copia con la misma escala, y lo mismo apuntado, gasta igual y
 * tampoco hace nada: si dos seguidas han gastado lo mismo, las demás del mismo contenido solo pagan. Hay páginas con miles de copias. */
typedef struct bp_vt_quieto_de {
    const bp_val *stm, *dic, *res;
    size_t off;
    double m[4];
    int num, e[4], directos;
    unsigned hereda;
    bool hoja, imagenes;
} bp_vt_quieto_de;
static _Thread_local struct {
    bp_vt_quieto_de de;
    size_t mirado; /* lo que gasta: de bp_vt_mirado, y de lo que da la página */
    int64_t dec;
    int veces;     /* que ha gastado eso; 0: ninguno */
} bp_vt_quieto;

/* Empieza una página, o la ventana de ella que diga opts, de w x h píxeles. */
static void bp_vt_empezar(const bp_render_opts *opts, int w, int h) {
    const bool hay = opts && opts->use_viewport && opts->vx1 > opts->vx0 && opts->vy1 > opts->vy0;
    bp_vt = hay ? (bp_vt_medidas){w, h} : (bp_vt_medidas){0, 0};
    bp_vt_movida = hay;
    if (hay) {
        memset(bp_vt_pares, 0, sizeof(bp_vt_pares));
        memset(&bp_vt_base, 0, sizeof(bp_vt_base));
    }
    bp_vt_mirado = 0;
    bp_vt_quieto.veces = 0;
    bp_vt_trozos = 0;
    bp_vt_n_movidos = 0;
}

/* El grupo que se va a dibujar (bp_sitio_grupo) es un tramo de filas, desde la y0, de uno que en la superficie de fuera va de la fila y0 a la
 * y1: se decide como en una ventana de él. y1 0: no lo es. */
typedef struct bp_vt_filas { int y0, y1; } bp_vt_filas;
static _Thread_local bp_vt_filas bp_vt_tramo;
static _Thread_local bool bp_vt_en_tramo; /* se dibuja uno, y no en una ventana de la página: los grupos de dentro cobran como en el entero */

/* Lo que gastan de la página los tramos de un grupo. Cada uno empieza con lo que había y cobra entero lo que ve; al acabar, lo de cada
 * formulario de dentro queda cobrado una vez: en el tramo donde está su primera fila (suyo). */
typedef struct bp_vt_gasto { int64_t grupos, heredados, formas; } bp_vt_gasto;
typedef struct bp_vt_apuntes { bp_vt_gasto suma, desde; bool suyo; } bp_vt_apuntes;
static _Thread_local bp_vt_apuntes bp_vt_libro;

/* Hasta aquí, lo gastado era del tramo si lo decía suyo; lo que sigue, si lo dice este. */
static void bp_vt_anotar(bool suyo) {
    if (bp_vt_libro.suyo) {
        bp_vt_libro.suma.grupos += bp_cupo.grupos - bp_vt_libro.desde.grupos;
        bp_vt_libro.suma.heredados += bp_cupo.heredados - bp_vt_libro.desde.heredados;
        bp_vt_libro.suma.formas += bp_cupo.formas - bp_vt_libro.desde.formas;
    }
    bp_vt_libro.desde = (bp_vt_gasto){bp_cupo.grupos, bp_cupo.heredados, bp_cupo.formas};
    bp_vt_libro.suyo = suyo;
}

/* ¿Es surf, un tramo del que en ella es e (bp_vt_entera), el de la fila y, o el de esa punta si y se sale del grupo? */
static bool bp_vt_empieza(const bp_surface *surf, const int e[4], double y) {
    return (y >= 0.0 || e[1] >= 0) && (y < surf->h || e[1] + e[3] <= surf->h);
}

/* Lo que sigue se dibuja en surf, un trozo de la superficie en curso, o en una celda si es NULL. Devuelve lo que hay que dejar en
 * bp_vt al acabar. */
static bp_vt_medidas bp_vt_entrar(const bp_surface *surf) {
    const bp_vt_medidas antes = bp_vt;
    if (bp_vt.w > 0) bp_vt = surf ? (bp_vt_medidas){surf->w, surf->h} : (bp_vt_medidas){0, 0};
    return antes;
}

/* Lo que sigue se dibuja en una superficie que no es un trozo de la página. Las cajas de ella con que se decide (bp_c1_entera, bp_c1_pagina)
 * están movidas en una ventana, y lo que saliera dependería de cuál es: aquí van como con la página entera. Una textura guardada vale en
 * otras páginas y a otro tamaño: la entera es ella misma, propia. Al acabar, bp_vt_volver. */
typedef struct bp_vt_cajas { double entera[4], pagina[4]; } bp_vt_cajas;
static bp_vt_cajas bp_vt_aparte(const bp_surface *propia) {
    bp_vt_cajas c;
    memcpy(c.entera, bp_c1_entera, sizeof(c.entera));
    memcpy(c.pagina, bp_c1_pagina, sizeof(c.pagina));
    for (int k = 0; bp_vt_movida && k < 4; k++) {
        bp_c1_entera[k] -= c.entera[k & 1];
        bp_c1_pagina[k] -= c.entera[k & 1];
    }
    if (propia) memcpy(bp_c1_entera, (double[4]){0.0, 0.0, propia->w, propia->h}, sizeof(bp_c1_entera));
    return c;
}
static void bp_vt_volver(const bp_vt_cajas *c) {
    memcpy(bp_c1_entera, c->entera, sizeof(c->entera));
    memcpy(bp_c1_pagina, c->pagina, sizeof(c->pagina));
}

/* En e, la esquina y el tamaño de la que sería surf con la página entera. false: es ella misma. */
static bool bp_vt_entera(const bp_surface *surf, int e[4]) {
    const double *t = bp_c1_entera, ancho = t[2] - t[0], alto = t[3] - t[1];
    const bool hay = bp_vt.w > 0 && !(surf->muestras > 0.0f) && surf->w == bp_vt.w && surf->h == bp_vt.h && ancho >= 1.0 && alto >= 1.0 &&
                     fabs(t[0]) < 1e8 && fabs(t[1]) < 1e8 && ancho < 1e8 && alto < 1e8;
    e[0] = hay ? (int)t[0] : 0;
    e[1] = hay ? (int)t[1] : 0;
    e[2] = hay ? (int)ancho : surf->w;
    e[3] = hay ? (int)alto : surf->h;
    return hay;
}

static bp_vt_par *bp_vt_grupo(const bp_mat *m) {
    uint64_t e, f;
    memcpy(&e, &m->e, sizeof(e));
    memcpy(&f, &m->f, sizeof(f));
    return bp_vt_pares[((e * 3u ^ f) * 0x9E3779B97F4A7C15u >> 32) % BP_VT_GRUPOS];
}

static bool bp_vt_igual(const bp_mat *p, const bp_mat *q) {
    return p->e == q->e && p->f == q->f && p->a == q->a && p->b == q->b && p->c == q->c && p->d == q->d;
}

/* La de la página que es m en la ventana, o NULL. */
static const bp_mat *bp_vt_buscar(const bp_mat *m) {
    if (bp_vt_base.uso && bp_vt_igual(&bp_vt_base.ventana, m)) return &bp_vt_base.pagina;
    bp_vt_par *g = bp_vt_grupo(m);
    for (int i = 0; i < 4; i++) {
        if (!g[i].uso || !bp_vt_igual(&g[i].ventana, m)) continue;
        g[i].uso = ++bp_vt_reloj;
        return &g[i].pagina;
    }
    return NULL;
}

/* e + a + c, por ese orden: GCC en x86-64, con -ffast-math, lo cambia según dónde integre la cuenta. */
static inline double bp_vt_suma3(double e, double a, double c) {
    double s = e + a;
    BP_FIJARF(s);
    return s + c;
}

/* bp_mat_mul. GCC funde en arm64 cada producto con su suma, y al colocar el origen no siempre los junta en el mismo orden: el último bit
 * cambia de un sitio a otro, y la ventana tiene que llevar el de la página. Aquí va dicho: con cadena, uno detrás de otro sobre el
 * origen de ctm; sin ella, primero entre los dos. En x86-64, con cadena, el origen y los productos se suman también en ese orden. */
static inline bp_mat bp_vt_producto(bp_mat m, bp_mat ctm, bool cadena) {
    if (BP_SUMA4_ORDEN != 3) { /* 3: GCC en arm64; 2: GCC en x86-64 */
        bp_mat s = bp_mat_mul(m, ctm);
        if (BP_SUMA4_ORDEN == 2 && cadena) {
            s.e = bp_vt_suma3(ctm.e, m.e * ctm.a, m.f * ctm.c);
            s.f = bp_vt_suma3(ctm.f, m.e * ctm.b, m.f * ctm.d);
        }
        return s;
    }
    bp_mat r;
    r.a = __builtin_fma(m.a, ctm.a, m.b * ctm.c);
    r.b = __builtin_fma(m.a, ctm.b, m.b * ctm.d);
    r.c = __builtin_fma(m.c, ctm.a, m.d * ctm.c);
    r.d = __builtin_fma(m.c, ctm.b, m.d * ctm.d);
    if (cadena) {
        r.e = __builtin_fma(m.f, ctm.c, __builtin_fma(m.e, ctm.a, ctm.e));
        r.f = __builtin_fma(m.f, ctm.d, __builtin_fma(m.e, ctm.b, ctm.f));
    } else {
        r.e = __builtin_fma(m.e, ctm.a, m.f * ctm.c) + ctm.e;
        r.f = __builtin_fma(m.e, ctm.b, m.f * ctm.d) + ctm.f;
    }
    return r;
}

/* r es bp_vt_producto(m, ctm, cadena) en la ventana: apunta la de la página, con la misma cuenta. */
static __attribute__((noinline)) void bp_vt_apuntar(const bp_mat *m, const bp_mat *ctm, const bp_mat *r, bool cadena) {
    const bp_mat *p = bp_vt_buscar(ctm);
    if (!p) return;
    const bp_mat suya = bp_vt_producto(*m, *p, cadena);
    bp_vt_par *g = bp_vt_grupo(r), *x = g;
    for (int i = 0; i < 4; i++) {
        if (g[i].uso && bp_vt_igual(&g[i].ventana, r)) {
            x = &g[i];
            break;
        }
        if (g[i].uso < x->uso) x = &g[i];
    }
    *x = (bp_vt_par){*r, suya, ++bp_vt_reloj};
}

/* bp_vt_producto para la matriz de lo que se dibuja. */
static inline bp_mat bp_vt_mul(bp_mat m, bp_mat ctm, bool cadena) {
    const bp_mat r = bp_vt_producto(m, ctm, cadena);
    if (bp_vt.w > 0) bp_vt_apuntar(&m, &ctm, &r, cadena);
    return r;
}

/* La matriz tras un `cm` y la de la línea tras un `Td`. El contenido de una página lo ejecutan varios intérpretes, según su tamaño y los
 * hilos que haya, y el dibujo no puede depender de cuál: la cuenta está solo aquí y sin integrar, porque con -ffast-math cada copia podría
 * redondear de otra manera, y un solo bit basta para cambiar un píxel que está en un empate. */
static __attribute__((noinline)) bp_mat bp_cm(bp_mat m, bp_mat ctm) { return bp_vt_mul(m, ctm, true); }
static __attribute__((noinline)) bp_mat bp_td(double tx, double ty, bp_mat tlm) {
    return bp_vt_producto((bp_mat){1.0, 0.0, 0.0, 1.0, tx, ty}, tlm, true);
}

/* Si surf es una ventana de la página y se sabe cuál es allí la matriz ctm, la cambia por ella y deja en (*x, *y) el píxel de la página
 * que es el primero de surf. */
bool bp_vt_pagina(const bp_surface *surf, bp_mat *ctm, int *x, int *y) {
    int e[4];
    if (bp_vt.w <= 0 || !bp_vt_entera(surf, e)) return false;
    const bp_mat *p = bp_vt_buscar(ctm);
    if (!p || !(fabs(p->e + e[0] - ctm->e) + fabs(p->f + e[1] - ctm->f) < 1e-3)) return false;
    *ctm = *p;
    *x = -e[0];
    *y = -e[1];
    return true;
}

/* En e, el ancho y el alto de surf o, si es una ventana, los de la página. */
void bp_vt_medidas_de(const bp_surface *surf, bool ventana, int e[2]) {
    int todo[4] = {0, 0, surf->w, surf->h};
    if (ventana) bp_vt_entera(surf, todo);
    e[0] = todo[2];
    e[1] = todo[3];
}

static size_t bp_vt_area(const bp_surface *surf) {
    int e[4];
    bp_vt_entera(surf, e);
    return (size_t)e[2] * (size_t)e[3];
}

/* Cómo llena la página e el formulario de /BBox caja (bp_form_llena_lienzo). */
static int bp_vt_llena(const double caja[4], bp_mat ctm, const int e[4]) {
    double region[4];
    int tw, th;
    ctm.e -= e[0];
    ctm.f -= e[1];
    return bp_form_llena_lienzo(caja, ctm, e[2], e[3], region, &tw, &th);
}

/* En p, lo que ocuparía en la página entera un relleno con patrón de caja (x0, y0, x1, y1) en surf, dentro del recorte rectangular r si no
 * es NULL. false: surf es la página, o es tan grande que en ella no se dibujaría así. */
#define BP_VT_VIVO (1.0 / 510.0) /* px: lo que un recorte tiene que cubrir de un píxel para dejarlo vivo en una máscara de 8 bits */
static bool bp_vt_patron(const bp_surface *surf, double x0, double y0, double x1, double y1, const double *r, bp_pat_pagina *p) {
    int e[4];
    if (!bp_vt_entera(surf, e) || e[2] > BP_VT_LADO || e[3] > BP_VT_LADO) return false;
    *p = (bp_pat_pagina){fmax(x0, e[0]), fmax(y0, e[1]), fmin(x1, (double)e[0] + e[2]), fmin(y1, (double)e[1] + e[3]), e[0], e[1],
                         e[2], e[3]};
    if (r) {
        p->x0 = fmax(p->x0, floor(r[0] + BP_VT_VIVO));
        p->y0 = fmax(p->y0, floor(r[1] + BP_VT_VIVO));
        p->x1 = fmin(p->x1, ceil(r[2] - BP_VT_VIVO));
        p->y1 = fmin(p->y1, ceil(r[3] - BP_VT_VIVO));
    }
    return p->x0 < p->x1 && p->y0 < p->y1;
}

/* La mayor textura de formulario, en píxeles de lado, con la memoria que hay. */
static double bp_form_tope_textura(const bp_doc *doc) {
    if (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes > 160u * 1024u * 1024u) return 1024.5;
    return doc->mem_budget_bytes <= 80u * 1024u * 1024u ? 512.5 : 768.5;
}

static bool bp_sitio_giro(const bp_surface *surf);
static int bp_vt_movido(int num) { /* cuántos había; -1: no ha salido movido */
    for (int i = 0; i < bp_vt_n_movidos; i++) if (bp_vt_movidos[i].num == num) return bp_vt_movidos[i].directos;
    return -1;
}

/* Se va a dibujar movido, y es la primera vez que sale. */
static void bp_vt_mover(int num) {
    if (num <= 0 || bp_vt_n_movidos == BP_VT_MOVIDOS || bp_vt_movido(num) >= 0) return;
    bp_vt_movidos[bp_vt_n_movidos].num = num;
    bp_vt_movidos[bp_vt_n_movidos++].directos = bp_form_n_directos;
}

static bool bp_ib_oblicua(bp_mat m);

#define BP_VT_BYTES (4u << 20)   /* de contenido que se miran por página */
#define BP_VT_ESTADOS 32         /* q anidados en cada uno */
#define BP_VT_HONDO 16           /* y formularios */

/* Los recortes de un formulario que no se dibuja, apuntados como si se dibujara: un sombreado con un recorte girado que comparte un
 * lado con los de fuera hace que lleven su cobertura (bp_ib_ensanchar), y lo que se pinte después lo nota. Los que tienen curvas o
 * más de BP_RS_LADOS puntos solo se cuentan. */
typedef struct bp_vt_recortes {
    bp_rs_marco m;
    bp_rs_memoria mem;
    bp_surface surf; /* ninguna: solo para distinguirla de la de fuera */
    bp_path ruta;    /* la que se está haciendo */
    int sueltos[BP_VT_ESTADOS + 1]; /* de cada nivel, los que solo se cuentan */
    int cuantos;     /* todos */
    bool otra;       /* ruta no se puede apuntar */
    char recorta;    /* 'W', 'P' con la regla par, o 0 */
} bp_vt_recortes;

static bool bp_rs_copiar(bp_rs_entrada *e, const bp_path *path);
static bool bp_rs_girado(const bp_path *path, bp_mat m);
static bp_ib_lados bp_ib_de_fuera(const bp_rs_marco *m, const bp_pt p[4], bool propios);

static bp_vt_recortes *bp_vt_rec_abrir(const bp_rs_marco *fuera, const double caja[4], bp_mat m, int hondo) {
    bp_vt_recortes *r = (bp_vt_recortes *)calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->surf.w = -1 - hondo;
    r->mem.en_sitio = true;
    r->mem.bbox = caja;
    r->mem.bbox_ctm = m;
    r->m.fuera = fuera;
    r->m.surf = &r->surf;
    r->m.mem = &r->mem;
    r->m.roto = BP_RS_SANO;
    bp_path_init(&r->ruta);
    return r;
}

static void bp_vt_rec_soltar(bp_vt_recortes *r) {
    if (!r) return;
    for (int k = 0; k < BP_RS_ENTRADAS; k++) bp_path_free(&r->m.e[k].ruta);
    bp_path_free(&r->ruta);
    free(r);
}

/* Se vuelve al nivel. */
static void bp_vt_rec_quitar(bp_vt_recortes *r, int nivel) {
    while (r->m.n > 0 && r->m.e[r->m.n - 1].nivel > nivel) r->m.n--, r->cuantos--;
    r->cuantos -= r->sueltos[nivel + 1];
    r->sueltos[nivel + 1] = 0;
}

/* La orden op, de l letras, si es de trayectos; num, los seis últimos números, y m la matriz. */
static void bp_vt_rec_orden(bp_vt_recortes *r, const uint8_t *op, size_t l, const double num[6], bp_mat m, int nivel) {
    bp_path *p = &r->ruta;
    const char a = (char)op[0], b = l == 2 ? (char)op[1] : '\0';
    if (l > 2) return;
    if (a == 'W' && (l == 1 || b == '*')) {
        r->recorta = l == 1 ? 'W' : 'P';
    } else if ((l == 1 && strchr("mlhcvy", a)) || (a == 'r' && b == 'e')) {
        if (p->pt_len > BP_RS_LADOS || p->sub_len > BP_RS_LADOS || strchr("cvy", a)) r->otra = true;
        else if (a == 'm') bp_path_move(p, num[4], num[5]);
        else if (a == 'l') bp_path_line(p, num[4], num[5]);
        else if (a == 'h') bp_path_close(p);
        else bp_path_rect(p, num[2], num[3], num[4], num[5]);
    } else if ((l == 1 && strchr("nfFSsBb", a)) || (b == '*' && strchr("fBb", a))) {
        if (r->recorta && (p->pt_len > 0 || r->otra)) {
            if (++r->cuantos > BP_RS_ENTRADAS || r->otra) {
                r->sueltos[nivel]++;
            } else {
                bp_rs_entrada *e = &r->m.e[r->m.n];
                if (bp_rs_copiar(e, p)) {
                    const bool ejes = bp_rs_de_ejes(p, m);
                    e->ctm = m;
                    e->even_odd = r->recorta == 'P';
                    e->nivel = nivel;
                    e->recto = !ejes && bp_rs_girado(p, m);
                    e->duro = ejes || e->recto;
                    r->m.n++;
                }
            }
        }
        bp_path_reset(p);
        r->otra = false;
        r->recorta = 0;
    }
}

/* Un sombreado con esos recortes: ¿lleva alguno un lado que ya llevan los de fuera, como en bp_ib_ensanchar? Cada uno se mira una vez:
 * luego lleva ya su cobertura (bp_rs_ante_sombreado). */
static bool bp_vt_rec_sombreado(bp_vt_recortes *r) {
    if (r->cuantos > BP_RS_ENTRADAS) return false; /* no cabrían, y seguirían como estén (bp_rs_romper) */
    for (int k = 0; k < r->m.n; k++) {
        bp_rs_entrada *e = &r->m.e[k];
        if (!e->recto) continue;
        e->recto = e->duro = false;
        const bp_pt *q = &e->ruta.pts[e->ruta.subs[0].start];
        bp_pt p[4];
        for (int i = 0; i < 4; i++) bp_mat_apply(e->ctm, q[i].x, q[i].y, &p[i].x, &p[i].y);
        const double area = (p[1].x - p[0].x) * (p[3].y - p[0].y) - (p[1].y - p[0].y) * (p[3].x - p[0].x);
        if (fabs(area) > 1e-9 && bp_ib_de_fuera(&r->m, p, false).fuera != 0u) return true;
    }
    return false;
}

/* Lo que se busca en el contenido de un formulario que no se dibuja. */
typedef struct bp_vt_mira {
    bp_doc *doc;
    bp_arena *arena;
    const int *e;  /* la página entera, o el grupo en el que está, también entero */
    bool imagenes; /* ¿lleva una imagen con su borde (kripta_imagen_borde.inc), o un sombreado como los de bp_vt_recortes? */
    bool hay;      /* sí */
    const bp_rs_marco *fuera; /* los recortes de quien pinta el que se mira */
    const bp_gstate *gs; /* el estado de quien lo pinta */
    const bp_val *sin_k; /* el knockout que se está mirando como grupo corriente */
    bool cambia;   /* mirarlo ha hecho más que gastar */
} bp_vt_mira;

static unsigned bp_her_usa_pagina(bp_doc *doc, bp_arena *arena, const bp_val *stm);
static bool bp_grupo_bm_funde(const bp_val *bm);

/* Lo que hereda del estado un formulario sin /Group: opacidad de relleno, de trazo, fusión y máscara, un bit cada una. Tras el operador gs
 * con ese nombre de res; h, lo de antes. */
static unsigned bp_vt_hereda_gs(bp_doc *doc, bp_arena *arena, const bp_val *res, const char *nombre, unsigned h) {
    const bp_val *d = bp_dict_get_resolved(doc, arena, res, "ExtGState");
    const bp_val *g = d && d->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, d, nombre) : NULL, *v;
    if (!g || g->type != BP_VAL_DICT) return h;
    if ((v = bp_dict_get_resolved(doc, arena, g, "ca"))) h = (h & ~1u) | (bp_val_num(v, 1.0) != 1.0 ? 1u : 0u);
    if ((v = bp_dict_get_resolved(doc, arena, g, "CA"))) h = (h & ~2u) | (bp_val_num(v, 1.0) != 1.0 ? 2u : 0u);
    if ((v = bp_dict_get_resolved(doc, arena, g, "BM"))) h = (h & ~4u) | (bp_grupo_bm_funde(v) ? 4u : 0u);
    if ((v = bp_dict_get_resolved(doc, arena, g, "SMask"))) h = (h & ~8u) | (v->type == BP_VAL_DICT ? 8u : 0u);
    return h;
}

/* ¿Pinta la página objeto a objeto, sin textura, el formulario stm que hereda h (bp_form_por_objetos)? Los de pocos objetos van por una
 * textura de cada uno, salvo con un color de patrón, que aquí no se mira. */
static bool bp_vt_por_objetos(bp_doc *doc, bp_arena *arena, const bp_val *stm, unsigned h) {
    return h && !bp_dict_get(stm->u.stream.dict, "Group") && bp_her_usa_pagina(doc, arena, stm) >> 16 == 0u;
}

/* ¿Hay un recorte girado sin activar en surf, o en quien pinta el formulario en curso, a cualquier nivel? Una imagen de dentro los activa. */
static bool bp_vt_giro(const bp_surface *surf) {
    const bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf->rgba != surf->rgba) return false;
    for (; m; m = m->fuera) for (int k = 0; k < m->n; k++) if (m->e[k].recto && !m->e[k].activo) return true;
    return false;
}

/* Los Do, sombreados e imágenes en línea del formulario stm, que se dibujaría con la matriz ctm, la suya aparte. Con apuntar, a él y a los
 * de dentro los apunta como dibujados, si la página los dibuja directos. Las imágenes y los sombreados también cuentan solo entonces: en
 * una textura van por centros. hoja: es una de las que van directas (bp_form_hoja_directa). tex: si está dentro de una textura, su ancho
 * y su alto, y sus píxeles por cada uno de la página; si no, NULL. hereda: bp_vt_hereda_gs de quien lo pinta. */
static void bp_vt_mirar(bp_vt_mira *m, const bp_val *stm, const bp_val *res, bp_mat ctm, bool apuntar, bool hoja, const double tex[3],
                        unsigned hereda, int hondo) {
    const bp_val *const de = res; /* los recursos de quien lo pinta */
    double t[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY}, caja[4] = {0.0, 0.0, 1000.0, 1000.0};
    const bp_val *dic = stm->u.stream.dict;
    const int *e = m->e, num = stm->u.stream.obj_num;
    bp_form_bbox_screen_bounds(m->doc, m->arena, dic, ctm, 0, 0, &t[0], &t[1], &t[2], &t[3]);
    if (t[2] < e[0] - 1.0 || t[0] > e[0] + e[2] + 1.0 || t[3] < e[1] - 1.0 || t[1] > e[1] + e[3] + 1.0) return;
    bp_val *v = bp_dict_get_resolved(m->doc, m->arena, dic, "Resources");
    if (v && v->type == BP_VAL_DICT) res = v;
    const bool por_objetos = bp_vt_por_objetos(m->doc, m->arena, stm, hereda);
    if (!por_objetos) hereda = 0u;
    int grupo = por_objetos ? 0 : bp_grupo_modo(m->doc, m->arena, stm, res);
    bp_mat fm = bp_mat_identity();
    if ((v = bp_dict_get_resolved(m->doc, m->arena, dic, "Matrix"))) bp_read_matrix(m->doc, m->arena, v, &fm);
    if ((v = bp_dict_get_resolved(m->doc, m->arena, dic, "BBox"))) bp_read_rect(m->doc, m->arena, v, caja);
    fm = bp_mat_mul(fm, ctm);
    const double w = hypot(fm.a, fm.b) * fabs(caja[2] - caja[0]), h = hypot(fm.c, fm.d) * fabs(caja[3] - caja[1]);
    const double mayor = fmax(w, h), tope = bp_form_tope_textura(m->doc);
    if ((grupo & BP_GRUPO_KNOCKOUT) && m->sin_k != stm) { /* si la página lo dibuja sin /K, lo apunta (bp_render_form_xobject_ex) */
        if (tex) return;
        m->cambia = true; /* lo decide también el color de quien lo pinta */
        if (!bp_form_sobra_k(m->doc, stm, hondo == 0 ? m->gs : NULL, mayor)) return;
        bp_vt_mira s = *m;
        s.imagenes = false; /* bp_rs_sin_imagenes */
        s.sin_k = stm;
        bp_vt_mirar(&s, stm, res, ctm, apuntar, hoja, tex, hereda, hondo);
        return;
    }
    grupo &= ~BP_GRUPO_KNOCKOUT;
    const bool primera = num <= 0 || !bp_form_ya_directo(num);
    /* del tamaño de la página, o de la textura en la que está, que entonces no necesita más muestras */
    const bool igual = tex ? fabs(w * tex[2] - tex[0]) <= 1.5 && fabs(h * tex[2] - tex[1]) <= 1.5 : fabs(w - e[2]) <= 1.5 && fabs(h - e[3]) <= 1.5;
    const bool dos = apuntar && !primera && !tex && !grupo && !por_objetos && !hoja && !igual && mayor <= tope && mayor * BP_FORM_MUESTRAS > tope &&
                     mayor <= fmax(fmax(e[2], e[3]), 64.0) + 1.5 && bp_form_dos_directas(m->doc, m->arena, de, num, mayor, tope);
    apuntar = apuntar && num > 0 && (primera || dos);
    const bool directo = grupo || hoja || (tex ? primera && !igual && mayor * BP_FORM_MUESTRAS > tope
                                       : igual || mayor > tope || mayor > fmax(fmax(e[2], e[3]), 64.0) + 1.5 || ((primera || dos) && mayor * BP_FORM_MUESTRAS > tope));
    double suya[3];
    int suya_e[4]; /* el grupo se dibuja en una superficie de su tamaño, y con ella se comparan los de dentro */
    if (por_objetos) {
    } else if (!directo) {
        if (!apuntar || !(mayor > 0.0)) return;
        suya[2] = bp_tex_lado(mayor * BP_FORM_MUESTRAS, (int)tope) / mayor;
        suya[0] = w * suya[2];
        suya[1] = h * suya[2];
        tex = suya;
    } else if (apuntar && !grupo) {
        m->cambia = true;
        if (igual && !tex && bp_form_de_varias && mayor <= tope && bp_vt_llena(caja, fm, e) != BP_FORM_IGUAL) bp_vt_mover(num);
        if (dos) bp_form_marcar_otra(num);
        else bp_form_marcar_directo(num);
    }
    if (!tex && !por_objetos) {
        for (int k = 0; k < 2; k++) {
            const double lado = e[2 + k];
            const int a = (int)floor(bp_clampd(t[k] - e[k], -2.0, lado + 2.0)) - 1, b = (int)ceil(bp_clampd(t[2 + k] - e[k], -2.0, lado + 2.0)) + 1;
            suya_e[k] = e[k] + (a > 0 ? a : 0);
            suya_e[2 + k] = e[k] + (b < e[2 + k] ? b : e[2 + k]) - suya_e[k];
        }
    }
    const bool imagenes = m->imagenes && !tex;
    if (hondo >= BP_VT_HONDO || (!apuntar && !imagenes) || !res || res->type != BP_VAL_DICT ||
        stm->u.stream.data_len > BP_VT_BYTES - bp_vt_mirado) return;
    const bp_val *xobj = bp_dict_get_resolved(m->doc, m->arena, res, "XObject");
    size_t n = 0;
    if (bp_releido_mudo(m->doc, stm, &n)) { /* solo cuesta */
        const size_t cobra = (n > stm->u.stream.data_len ? n : stm->u.stream.data_len) + 64;
        if (cobra <= BP_VT_BYTES - bp_vt_mirado && bp_dec_repetir(m->doc, n)) {
            bp_vt_mirado += cobra;
            return;
        }
        n = 0;
    }
    const unsigned faltas = bp_releido_faltas();
    uint8_t *d = bp_releido_tomar(m->doc, stm, &n);
    const bool leido = d == NULL;
    if (leido) d = bp_decode_contenido(m->doc, m->arena, stm, &n);
    /* Se para antes del final con BP_VT_ESTADOS q, que es siempre igual, o si no queda nada que buscar, que depende de quien lo pinta. */
    bool mudo = !(m->hay && !apuntar), entero = d != NULL;
    bp_contenido propio = {.res = res, .datos = d, .n = n};
    /* Uno vacío, o que no se puede leer, también cuesta. */
    const size_t coste = (n > stm->u.stream.data_len ? n : stm->u.stream.data_len) + 64;
    if (n > BP_VT_BYTES - bp_vt_mirado) {
        n = BP_VT_BYTES - bp_vt_mirado;
        entero = false;
    }
    bp_vt_mirado = coste < BP_VT_BYTES - bp_vt_mirado ? bp_vt_mirado + coste : BP_VT_BYTES;
    bp_mat pila[BP_VT_ESTADOS], c = fm;
    unsigned heredas[BP_VT_ESTADOS];
    if (!tex && !por_objetos) m->e = suya_e;
    char nombre[128] = "";
    double num6[6] = {0.0};
    int nq = 0;
    const bp_rs_marco *const fuera = m->fuera;
    bp_inl_saldo saldo_inl = {0};
    bp_vt_recortes *rec = d && imagenes && !m->hay ? bp_vt_rec_abrir(fuera, caja, fm, hondo) : NULL;
    for (size_t i = 0; d && i < n && nq < BP_VT_ESTADOS && !(m->hay && !apuntar);) {
        const size_t i0 = i;
        if (d[i] <= ' ') {
            i++;
        } else if (d[i] == '%') {
            while (i < n && d[i] != '\n' && d[i] != '\r') i++;
        } else if (d[i] == '(') { /* un texto */
            int abiertos = 0;
            do {
                if (d[i] == '\\') i++;
                else abiertos += (d[i] == '(') - (d[i] == ')');
                i++;
            } while (i < n && abiertos > 0);
        } else if (strchr(")<>[]{}", d[i])) {
            i++;
        } else {
            for (i++; i < n && d[i] > ' ' && !strchr("/%()<>[]{}", d[i]); i++) {}
            const size_t l = i - i0;
            if (d[i0] == '/') {
                if (bp_nombre_pdf(d + i0 + 1, l - 1, nombre, sizeof(nombre)) <= 0) nombre[0] = '\0';
            } else if ((d[i0] >= '0' && d[i0] <= '9') || strchr("+-.", d[i0])) {
                bool cifras;
                memmove(num6, num6 + 1, 5 * sizeof(num6[0]));
                bp_leer_numero(d + i0, d + n, &num6[5], &cifras);
            } else if (l == 1 && d[i0] == 'q') {
                heredas[nq] = hereda;
                pila[nq++] = c;
            } else if (l == 1 && d[i0] == 'Q') {
                if (nq > 0) {
                    c = pila[--nq];
                    hereda = heredas[nq];
                }
                if (rec) bp_vt_rec_quitar(rec, nq);
            } else if (l == 2 && memcmp(d + i0, "cm", 2) == 0) {
                c = bp_mat_mul((bp_mat){num6[0], num6[1], num6[2], num6[3], num6[4], num6[5]}, c);
            } else if (l == 2 && memcmp(d + i0, "gs", 2) == 0) {
                hereda = bp_vt_hereda_gs(m->doc, m->arena, res, nombre, hereda);
            } else if (l == 2 && memcmp(d + i0, "Do", 2) == 0) {
                mudo = false;
                const bp_val *o = xobj && xobj->type == BP_VAL_DICT ? bp_dict_get_resolved(m->doc, m->arena, xobj, nombre) : NULL;
                const bp_val *s = o && o->type == BP_VAL_STREAM ? bp_dict_get_resolved(m->doc, m->arena, o->u.stream.dict, "Subtype") : NULL;
                if (s && m->doc->oc_hay && !bp_oc_visible(m->doc, m->arena, bp_dict_get(o->u.stream.dict, "OC"))) continue; /* en una capa apagada */
                if (bp_val_is_name(s, "Form")) {
                    if (rec) m->fuera = &rec->m;
                    bp_contenido *const contenido = bp_contenido_tls;
                    bp_contenido_tls = &propio;
                    bp_vt_mirar(m, o, res, c, apuntar, false, tex, hereda, hondo + 1); /* en una hoja no hay otros */
                    bp_contenido_tls = contenido;
                    m->fuera = fuera;
                } else if (imagenes && bp_val_is_name(s, "Image") && !m->hay) m->hay = bp_ib_oblicua(c) && !bp_imagen_a_trozos(m->doc, m->arena, o);
            } else if (l == 2 && memcmp(d + i0, "BI", 2) == 0) {
                mudo = false;
                m->hay = m->hay || (imagenes && bp_ib_oblicua(c));
                const uint8_t *p = d + i;
                bp_saltar_imagen_linea(m->doc, m->arena, res, &saldo_inl, &p, d + n);
                i = (size_t)(p - d);
            } else if (l == 2 && memcmp(d + i0, "sh", 2) == 0) {
                mudo = false;
                m->hay = m->hay || (rec && bp_vt_rec_sombreado(rec));
            } else if (rec) {
                bp_vt_rec_orden(rec, d + i0, l, num6, c, nq);
            }
        }
    }
    bp_vt_rec_soltar(rec);
    m->e = e;
    entero = entero && faltas == bp_releido_faltas();
    m->cambia = m->cambia || !entero || !mudo;
    if (entero && mudo) bp_releido_es_mudo(m->doc, stm, n);
    else if (entero && leido) bp_releido_guardar(m->doc, stm, d, n);
    free(d);
}

/* ¿Queda el formulario stm, que gs va a pintar en surf, fuera de ella? t: su caja en ella (bp_caja_formulario), que no la toca. Si la página entera sí lo dibuja, deja las cosas como ella: qué
 * formularios han salido ya y qué recortes llevan su cobertura, que se ven en lo que se pinte después. */
static bool bp_vt_fuera(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *resources, const bp_gstate *gs, bool hoja,
                        const bp_surface *surf, const double t[4]) {
    if (bp_fj_dentro(surf, t)) return false;
    int e[4];
    if (!bp_vt_entera(surf, e) || t[2] < e[0] - 1.0 || t[0] > e[0] + e[2] + 1.0 || t[3] < e[1] - 1.0 || t[1] > e[1] + e[3] + 1.0) return true;
    const struct bp_gs_opacidad o = bp_gs_suya(gs);
    const unsigned hereda = (o.ca != 1.0f ? 1u : 0u) | (o.CA != 1.0f ? 2u : 0u) | (o.bm != BP_BM_NORMAL ? 4u : 0u) | (o.smask ? 8u : 0u);
    bp_vt_mira m = {doc, arena, e, bp_vt_giro(surf), false, bp_rs_tls, gs, NULL, false};
    bp_vt_quieto_de q;
    memset(&q, 0, sizeof(q)); /* se compara entero */
    q.stm = stm;
    q.dic = stm->u.stream.dict;
    q.res = resources;
    q.off = stm->u.stream.data_off;
    memcpy(q.m, (double[4]){gs->ctm.a, gs->ctm.b, gs->ctm.c, gs->ctm.d}, sizeof(q.m));
    q.num = stm->u.stream.obj_num;
    memcpy(q.e, e, sizeof(q.e));
    q.directos = bp_form_n_directos;
    q.hereda = hereda;
    q.hoja = hoja;
    q.imagenes = m.imagenes;
    const bool otra = q.num > 0 && bp_vt_quieto.veces > 0 && memcmp(&q, &bp_vt_quieto.de, sizeof(q)) == 0;
    if (otra && bp_vt_quieto.veces > 1 && bp_vt_quieto.mirado <= BP_VT_BYTES - bp_vt_mirado &&
        (bp_vt_quieto.dec == 0 || bp_dec_repetir(doc, (size_t)bp_vt_quieto.dec))) {
        bp_vt_mirado += bp_vt_quieto.mirado;
        bp_rs_ante_rectos(gs, false);
        return true;
    }
    const size_t mirado = bp_vt_mirado;
    const int64_t dec = bp_cuenta_de(doc)->dec_pagina;
    const unsigned faltas = bp_releido_faltas();
    bp_vt_mirar(&m, stm, resources, gs->ctm, true, hoja, NULL, hereda, 0);
    if (m.cambia || m.hay || q.num <= 0 || bp_vt_mirado >= BP_VT_BYTES || bp_cuenta_de(doc)->dec_pagina < dec || faltas != bp_releido_faltas()) {
        bp_vt_quieto.veces = 0;
    } else {
        const size_t gasta = bp_vt_mirado - mirado;
        const int64_t da = bp_cuenta_de(doc)->dec_pagina - dec;
        bp_vt_quieto.veces = otra && gasta == bp_vt_quieto.mirado && da == bp_vt_quieto.dec ? 2 : 1;
        memcpy(&bp_vt_quieto.de, &q, sizeof(q));
        bp_vt_quieto.mirado = gasta;
        bp_vt_quieto.dec = da;
    }
    bp_rs_ante_rectos(gs, false);
    /* Objeto a objeto, en la misma superficie, no activa los de quien lo pinta: solo los del grupo en el que esté. */
    if (m.hay && bp_vt_por_objetos(doc, arena, stm, hereda)) bp_rs_tls->mem->imagen = true;
    else if (m.hay) bp_rs_imagen_dentro(gs, surf);
    return true;
}
