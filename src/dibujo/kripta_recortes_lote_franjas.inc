/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-19): lote diferido de recortes y rellenos
 * sólidos. Se incluye al final de bp_rast.c (usa bp_edge, bp_act_x, build_clipped_edges, sort_act_x y
 * composite_straight_px de K0) solo con KRIPTA_C1.
 *
 * Cada fila ejecuta las operaciones guardadas en el orden del contenido, con el barrido de 4 subfilas de
 * scanline_fill_worker (mismas aristas de build_clipped_edges, misma siembra, la misma ordenación total
 * de los cortes y la misma x en float).
 *
 * Recorte con cobertura de área. La parte viva de la página es, en cada subfila, un tramo [xl, xr) con
 * extremos fraccionarios, cortado además por la máscara binaria de antes del lote (que no se toca salvo
 * para poner a 0 los píxeles muertos). El área viva de un píxel es la suma, en el orden de las subfilas,
 * de la parte de cada tramo dentro del píxel por 1/4: los mismos términos float que K0 suma a row_cov,
 * así que con un solo recorte el área es la cov de K0 bit a bit. Un recorte que corta cada horizontal en
 * un solo tramo (c1_un_tramo: los convexos y cualquier figura monótona en y) deja un solo tramo por subfila
 * (la intersección), que sale de las dos aristas que cortan la subfila, una de la cadena de subida y otra de la de
 * bajada (c1_cadenas, c1_franja_recorte). Otro contorno puede dejar además huecos en el tramo
 * (kripta_recortes_tramos.inc). Si no caben, o con varias subrutas, se cierra la fila y mueren los píxeles que mataría K0
 * (kripta_recortes_varios.inc).
 * Si es muy caro lo ejecuta K0 sobre la máscara (c1_ejecutar_x). Al cerrar el lote la
 * máscara queda viva donde el área es >= 0,5, la regla de K0.
 *
 * Color de la parte viva. Si la fila es uniforme (uni), toda su parte viva tiene el color m, y la
 * superficie guarda el color del píxel con esa parte de color m. Un relleno opaco normal que cubre
 * toda la parte viva (K0 sobrescribiría r, g, b, 1) no toca la superficie: queda pendiente. Cuando un
 * recorte quita área de un píxel, esa área recibe el pendiente: se suma (pendiente - m) por el área
 * perdida, en color premultiplicado (la parte viva es opaca). Al materializar se hace lo mismo con el
 * área que sigue viva y m pasa a ser el pendiente. Así, en recortes anidados cada trozo de píxel acaba
 * con el color del último relleno que lo cubrió, ponderado por su área exacta en x. Los demás rellenos
 * se componen como en K0 con la alfa por el área viva del píxel (1 en el interior: igual que K0), y la
 * fila deja de ser uniforme: su parte viva toma el color del píxel. Un relleno que cubre una fila no
 * uniforme la compone con alfa igual al área viva y la vuelve uniforme.
 * Las franjas solo reparten filas: ninguna operación lee otra fila. */

#include <float.h>
#include <stdatomic.h>

#define C1_ARENA_MAX ((size_t)8u << 20)
#define C1_MAX_PART 16

/* v pasa por memoria: el compilador no reasocia ni funde las sumas que lo usan. */
#define C1_OPACO(v) __asm__ volatile("" : "+m"(v))

/* Altura en la fila de las cuatro subfilas de K0. */
static const double c1_sub[BP_K0_SUBFILAS] = {0.125, 0.375, 0.625, 0.875};

enum { C1_RECORTE = 0, C1_RUTA = 1, C1_RECTS = 2 };

typedef struct c1_op {
    long long seq;
    int tipo;
    bool eo;
    bp_mat ctm;
    int npts, nsubs, nrect;
    size_t o_pts, o_subs, o_rect;
    float r, g, b, a;
    bp_blend_mode bm;
    bool rect_opaco;
    float vx0, vx1; /* relleno: bp_c1_vivo, si se sale de [0, w); si no, 0 */
    /* fase A */
    bp_edge *edges;
    int *left_w;
    int ne, y0, y1;
    bool vacio;
    bool corta;        /* relleno de una ruta que no llega hasta donde dice bp_c1_vivo... */
    bool mira;         /* ... o que en unas filas puede llegar y en otras no (c1_ruta_llega) */
    bool circulo;      /* recorte: el círculo (cx, cy, radio) del dispositivo (c1_circulo), sin aristas */
    double cx, cy, radio;
    bool redondo;      /* el primer recorte del lote, con su ruta: es el círculo (cx, cy, radio) (c1_abre_serie) */
    bool un_tramo;     /* recorte: un solo tramo por subfila (fase A) */
    bool varios;       /* recorte: en la página entera tiene más cajas (bp_path.faltan_cajas) */
    bool k0;           /* recorte de varios tramos que va por K0 sobre la máscara (c1_recorte_k0) */
    int nu;            /* recorte de un solo tramo: edges[0, nu) cadena de subida y [nu, ne) de bajada (c1_cadenas) */
    float kp2_hmax;    /* KP2_CEB, rellenos y recortes de varios tramos: alto máximo de las aristas; 0: no se sabe */
} c1_op;

/* Lo que una franja necesita para saltarse una operación sin mirarla (fase A).
 * C1_BR_DENTRO: recorte que contiene la elipse (((x - cx) ix)² + ((y - cy) iy)² <= 1), encogida lo bastante para que la
 *   cuenta en float sea segura: si la caja de lo vivo cabe en ella, el recorte no cambia nada.
 * C1_BR_PAGINA: relleno que sobrescribe todos los píxeles de la página: si la franja es uniforme, queda pendiente. */
enum { C1_BR_OTRA = 0, C1_BR_DENTRO = 1, C1_BR_PAGINA = 2 };
typedef struct c1_breve {
    int clase;
    bool circulo; /* c1_op.circulo */
    uint8_t piso; /* en la primera operación de cada ocho: pisos en que empieza un bloque que se puede saltar */
    float cx, cy, ix, iy;
} c1_breve;

typedef struct { int a, b; float v; int sub; } c1_ent; /* b < 0: parcial v en a; si no, 1.0f en [a, b); sub: subfila */
typedef struct { int s, e; float suma; } c1_seg;

/* Subfila sin parte viva: xl = C1_VACIO, xr = -C1_VACIO (no cuentan en mínimos ni máximos). */
#define C1_VACIO FLT_MAX

/* Estado de una fila (96 bytes; las franjas tienen 16 filas, así que dos franjas no comparten línea
 * de caché). El relleno pendiente de la fila es el más reciente (por número de operación) entre el de
 * la fila (pseq) y el de su franja (bseq), si es posterior a la última materialización (mseq); solo
 * lo hay en filas uniformes. */
typedef struct c1_fila {
    int lx0, lx1;      /* vano vivo: fuera de él la máscara de la fila es 0 */
    float xl[4], xr[4]; /* parte viva de cada subfila, dentro de [lx0, lx1) */
    long long pseq;    /* relleno pendiente propio de la fila */
    long long mseq;    /* última materialización */
    float rgb[3];      /* color del pendiente propio */
    float m[3];        /* color de la parte viva (si uni) */
    bool uni;
    uint8_t nv;        /* huecos de la parte viva (kripta_recortes_tramos.inc); 0: un solo tramo por subfila */
    char pad[14];
} c1_fila;
_Static_assert(sizeof(c1_fila) == 96, "c1_fila: 16 filas por franja en líneas de caché propias");

typedef struct c1_banda {
    long long bseq;    /* relleno pendiente de toda la franja */
    float rgb[3];
    bool uni;          /* todas las filas vivas de la franja son uniformes */
    char pad[43];
} c1_banda;

typedef struct c1_tmp {
    int *act;
    bp_act_x *xs;
    c1_ent *E;
    int *bp;
    c1_seg *S;
    int cap;           /* act, y la mitad de xs: la otra, para ordenar */
    int cap_e;         /* E, bp, S */
    c1_seg *Q;         /* intervalos de [0, w) donde el relleno de ruta sobrescribe */
    int nq, ns;        /* con q_ok en modo Normal, S conserva también las coberturas */
    bool q_ok;
    float *rc;         /* row_cov de K0 (w) */
    uint16_t *cov;     /* cobertura de rectángulos (w) */
    int *sel;          /* rectángulos de la operación que tocan la franja */
    int cap_sel;
    char relleno[128]; /* que dos participantes no compartan línea de caché */
} c1_tmp;

/* Tanda guardada que espera o se ejecuta: sus operaciones y su arena (las tareas solo leen estas). */
typedef struct c1_tanda {
    c1_op *ops;
    c1_breve *br;      /* una por operación */
    struct c1_piso *pisos; /* kripta_recortes_pisos.inc; NULL si no se usan */
    int cap_pisos;     /* bloques de C1_PISO_BLOQUE operaciones que caben */
    int nops, cap_ops;
    uint8_t *arena;
    size_t arena_cap;
    bool aristas;      /* fase A hecha */
} c1_tanda;

struct bp_c1_lote {
    bool activo, filas_listas;
    bool guarda; /* solo guarda las operaciones (kripta_recortes_lote_guardado.inc) */
    const void *dueno;
    uint8_t *mask;
    float *rgba;
    int w, h, nt;
    /* tanda */
    c1_op *ops;
    c1_breve *br;
    int nops, cap_ops;
    uint8_t *arena;
    size_t arena_len, arena_cap;
    size_t rect_pend;
    /* x: tanda en ejecución; y: la siguiente, ya guardada si hay_y (su fase A puede ir en la fase B de x) */
    c1_tanda x, y;
    bool hay_y;
    /* estado por fila */
    c1_fila *F;
    void *F_mem;
    int filas_cap;
    struct c1_vacio *V; /* C1_HUECOS por fila (kripta_recortes_tramos.inc) */
    void *V_mem;
    c1_banda *B;       /* una por franja de KRIPTA_C1_FILAS filas */
    void *B_mem;
    int bandas_cap;
    long long seq;     /* número de la última operación guardada */
    bool recortado;    /* ya hay un recorte en esta apertura del lote */
    bp_c1_fija *fija;  /* bp_c1_sobre_fija, mientras el recorte sea lo único que se ha metido */
    int sueltos;       /* los recortes de antes del primer relleno; -1 si detrás hay otro o se ha ejecutado algo */
    int soltadas;      /* operaciones del lote que se acaba de soltar */
    int faltan;        /* rellenos que llevaría y no lleva (bp_c1_faltan), y lo que ocuparían en la arena */
    size_t falta;
    long long hechas;  /* operaciones ejecutadas en todas las aperturas del lote */
    /* grupo de hilos */
    int np;            /* participantes (1 + ayudantes) */
    bool en_v4;        /* sin grupo propio, los np salen de bp_v4_lanzar: pocas operaciones, pero de mucha superficie */
    double coste;      /* c1_en_serie: píxeles que pintan las operaciones guardadas, más lo que cuestan sus aristas */
    pthread_t th[C1_MAX_PART];
    bool th_ok[C1_MAX_PART];
    int n_th;
    pthread_mutex_t mu;
    pthread_cond_t cv_ir, cv_fin;
    bool grupo_ok;
    unsigned gen;
    int activos;
    bool salir;
    void (*fn)(struct bp_c1_lote *, int part, int tarea);
    int ntareas;
    int trozo;         /* tareas que toma cada participante de una vez */
    atomic_int sig;
    c1_tanda *a;       /* fase A de esta tanda detrás de las tareas de fn (NULL: ninguna) */
    int na, trozo_a;
    atomic_int sig_a;
    int b0, nb, bh;    /* franjas [b0, b0 + nb): con las filas preparadas, las que tocan la caja; fuera, todo es 0 */
    int xk0, xk1;      /* operaciones [xk0, xk1) de la tanda que ejecutan las franjas */
    long long seq_cierre; /* materialización al cerrar las filas */
    double pagina[4];  /* la caja de la página en la superficie, que en una tesela se sale de ella; vacía: no se sabe */
    double entera[4];  /* la superficie entera (bp_c1_entera); vacía, ésta */
    uint32_t numero;   /* cuántas veces se ha abierto */
    int antes[2];      /* bp_c1_mascara_de */
    float vx0, vx1;    /* del relleno que se va a meter (c1_op) */
    int caja[4];       /* con las filas sin preparar, todo píxel vivo de la máscara está en [x0, x1) x [y0, y1) */
    /* cauce: un hilo coordinador ejecuta la tanda anterior mientras se guarda la siguiente */
    pthread_t coord;
    bool coord_ok, trabajo;
    pthread_cond_t cv_trabajo, cv_hecho;
    c1_tmp tmp[C1_MAX_PART];
};

typedef struct { bp_c1_lote *l; int part; } c1_arg;

/* ---------------------------------------------------------------- memoria */

/* Aristas de una operación de C1 (las de su banda son a lo sumo puntos + subtrayectos de la ruta). Con más, la
 * operación va por K0: el trabajo por fila (8 entradas por arista y el doble en intervalos) desbordaría int. */
#define C1_MAX_ARISTAS (1 << 26)
/* Un recorte de más puntos no va en el lote, que los copia y los guarda: lo hace K0 con la ruta que hay (kripta_recorte_juntas.inc). */
#define BP_C1_RECORTE_PUNTOS (1 << 20)

static bool c1_tmp_asegurar(c1_tmp *t, int act_need, int w) {
    if (act_need > C1_MAX_ARISTAS) return false;
    if (act_need > t->cap) {
        int nc = t->cap ? t->cap : 256;
        while (nc < act_need) nc *= 2;
        int *na = (int *)realloc(t->act, (size_t)nc * sizeof(int));
        if (!na) return false;
        t->act = na;
        bp_act_x *nx = (bp_act_x *)realloc(t->xs, 2u * (size_t)nc * sizeof(bp_act_x));
        if (!nx) return false;
        t->xs = nx;
        t->cap = nc;
    }
    int need_e = 8 * t->cap + 64;
    if (need_e > t->cap_e) {
        c1_ent *ne = (c1_ent *)realloc(t->E, (size_t)need_e * sizeof(c1_ent));
        if (!ne) return false;
        t->E = ne;
        int *nb = (int *)realloc(t->bp, (size_t)(2 * need_e + 4) * sizeof(int));
        if (!nb) return false;
        t->bp = nb;
        c1_seg *ns = (c1_seg *)realloc(t->S, (size_t)(2 * need_e + 4) * sizeof(c1_seg));
        if (!ns) return false;
        t->S = ns;
        c1_seg *nq = (c1_seg *)realloc(t->Q, (size_t)(2 * need_e + 4) * sizeof(c1_seg));
        if (!nq) return false;
        t->Q = nq;
        t->cap_e = need_e;
    }
    if (!t->rc) t->rc = (float *)calloc((size_t)w, sizeof(float));
    if (!t->cov) t->cov = (uint16_t *)malloc((size_t)w * sizeof(uint16_t));
    return t->rc && t->cov;
}

static void c1_tmp_liberar(c1_tmp *t) {
    free(t->act); free(t->xs); free(t->E); free(t->bp); free(t->S); free(t->Q); free(t->rc); free(t->cov); free(t->sel);
    memset(t, 0, sizeof(*t));
}

/* Lo primero que reserva un lote guardado: puede haber miles, casi todos de un relleno. */
enum { C1_GUARDA_BYTES = 1024, C1_GUARDA_OPS = 4 };

static void *c1_arena_reservar(bp_c1_lote *l, size_t n, size_t *off) {
    size_t a = (l->arena_len + 15u) & ~(size_t)15u;
    if (a + n > l->arena_cap) {
        size_t nc = l->arena_cap ? l->arena_cap : l->guarda ? C1_GUARDA_BYTES : ((size_t)1u << 20);
        while (nc < a + n) nc *= 2;
        uint8_t *na = (uint8_t *)realloc(l->arena, nc);
        if (!na) return NULL;
        l->arena = na;
        l->arena_cap = nc;
    }
    *off = a;
    l->arena_len = a + n;
    return l->arena + a;
}

static c1_op *c1_op_nueva(bp_c1_lote *l) {
    if (l->nops == l->cap_ops) {
        int nc = l->cap_ops ? l->cap_ops * 2 : l->guarda ? C1_GUARDA_OPS : 64;
        c1_op *no = (c1_op *)realloc(l->ops, (size_t)nc * sizeof(c1_op));
        if (!no) return NULL;
        l->ops = no;
        c1_breve *nb = (c1_breve *)realloc(l->br, (size_t)nc * sizeof(c1_breve));
        if (!nb) return NULL;
        l->br = nb;
        l->cap_ops = nc;
    }
    c1_op *o = &l->ops[l->nops];
    memset(o, 0, sizeof(*o));
    o->seq = l->seq + 1; /* se confirma al guardarla (l->nops++) */
    o->vx0 = l->vx0;
    o->vx1 = l->vx1;
    l->vx0 = l->vx1 = 0.0f;
    return o;
}

static bool c1_copiar_ruta(bp_c1_lote *l, c1_op *o, const bp_path *path) {
    if ((int64_t)path->pt_len + path->sub_len >= C1_MAX_ARISTAS) return false;
    size_t op, os;
    void *p = c1_arena_reservar(l, (size_t)path->pt_len * sizeof(bp_pt), &op);
    if (!p) return false;
    memcpy(p, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    void *s = c1_arena_reservar(l, (size_t)path->sub_len * sizeof(bp_subpath), &os);
    if (!s) return false;
    memcpy(s, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
    o->npts = path->pt_len;
    o->nsubs = path->sub_len;
    o->o_pts = op;
    o->o_subs = os;
    return true;
}

/* ---------------------------------------------------------------- grupo de hilos */

static void c1_aristas(bp_c1_lote *l, int part, int k);

static void c1_trabajar(bp_c1_lote *l, int part) {
    for (;;) {
        int i = atomic_fetch_add(&l->sig, l->trozo);
        if (i >= l->ntareas) break;
        int fin = l->ntareas - i > l->trozo ? i + l->trozo : l->ntareas;
        for (; i < fin; i++) l->fn(l, part, i);
    }
    /* La fase A de l->a va detrás: la hacen quienes acaban antes sus tareas. */
    for (;;) {
        int i = atomic_fetch_add(&l->sig_a, l->trozo_a);
        if (i >= l->na) break;
        int fin = l->na - i > l->trozo_a ? i + l->trozo_a : l->na;
        for (; i < fin; i++) c1_aristas(l, part, i);
    }
}

static void *c1_ayudante(void *arg) {
    c1_arg *a = (c1_arg *)arg;
    bp_c1_lote *l = a->l;
    int part = a->part;
    free(a);
    /* El grupo se crea con gen = 0 antes de la primera tanda: el ayudante parte de ahí (si leyera
     * l->gen al arrancar, podría saltarse una tanda ya anunciada y esperar para siempre). */
    unsigned visto = 0;
    pthread_mutex_lock(&l->mu);
    for (;;) {
        while (!l->salir && l->gen == visto) pthread_cond_wait(&l->cv_ir, &l->mu);
        if (l->salir) break;
        visto = l->gen;
        pthread_mutex_unlock(&l->mu);
        c1_trabajar(l, part);
        pthread_mutex_lock(&l->mu);
        if (--l->activos == 0) pthread_cond_signal(&l->cv_fin);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

static void c1_grupo_crear(bp_c1_lote *l) {
    if (l->grupo_ok || l->np < 2) return;
    if (pthread_mutex_init(&l->mu, NULL) != 0) { l->np = 1; return; }
    pthread_cond_init(&l->cv_ir, NULL);
    pthread_cond_init(&l->cv_fin, NULL);
    l->gen = 0;
    l->salir = false;
    l->n_th = 0;
    l->grupo_ok = true;
    for (int i = 1; i < l->np; i++) {
        c1_arg *a = (c1_arg *)malloc(sizeof(c1_arg));
        if (!a) break;
        a->l = l;
        a->part = l->n_th + 1;
        if (bp_pthread_create_small(&l->th[l->n_th], c1_ayudante, a) != 0) {
            free(a);
            break;
        }
        l->th_ok[l->n_th] = true;
        l->n_th++;
    }
    l->np = 1 + l->n_th;
}

static void c1_grupo_destruir(bp_c1_lote *l) {
    if (!l->grupo_ok) return;
    pthread_mutex_lock(&l->mu);
    while (l->coord_ok && (l->trabajo || l->hay_y)) pthread_cond_wait(&l->cv_hecho, &l->mu);
    l->salir = true;
    pthread_cond_broadcast(&l->cv_ir);
    if (l->coord_ok) pthread_cond_signal(&l->cv_trabajo);
    pthread_mutex_unlock(&l->mu);
    if (l->coord_ok) {
        pthread_join(l->coord, NULL);
        pthread_cond_destroy(&l->cv_trabajo);
        pthread_cond_destroy(&l->cv_hecho);
        l->coord_ok = false;
    }
    for (int i = 0; i < l->n_th; i++) {
        if (l->th_ok[i]) pthread_join(l->th[i], NULL);
        l->th_ok[i] = false;
    }
    pthread_cond_destroy(&l->cv_ir);
    pthread_cond_destroy(&l->cv_fin);
    pthread_mutex_destroy(&l->mu);
    l->grupo_ok = false;
    l->n_th = 0;
}

typedef struct { bp_c1_lote *l; atomic_int part; } c1_reparto;
static void *c1_repartido(void *arg) {
    c1_reparto *r = (c1_reparto *)arg;
    c1_trabajar(r->l, atomic_fetch_add(&r->part, 1));
    return NULL;
}

/* Ejecuta fn(l, part, i) para i en [0, n) y, con a, la fase A de las operaciones de a, repartido; vuelve cuando
 * han acabado todas. */
static void c1_correr(bp_c1_lote *l, void (*fn)(bp_c1_lote *, int, int), int n, c1_tanda *a, bool en_grupo) {
    l->fn = fn;
    l->ntareas = n;
    l->a = a;
    l->na = a ? a->nops : 0;
    /* Unas ocho tomas por participante: con muchas tareas pequeñas (las aristas de una tanda), una toma por tarea
     * hace que el contador compartido pase de núcleo en núcleo más tiempo del que cuestan las tareas. */
    l->trozo = n / (8 * l->np);
    if (l->trozo < 1) l->trozo = 1;
    l->trozo_a = l->na / (8 * l->np);
    if (l->trozo_a < 1) l->trozo_a = 1;
    atomic_store(&l->sig, 0);
    atomic_store(&l->sig_a, 0);
    if (l->en_v4 && l->np > 1 && n > 1) {
        c1_reparto rep = {.l = l};
        bp_v4_lanzar(c1_repartido, &rep, 0, l->np);
        return;
    }
    if (!en_grupo || !l->grupo_ok || l->n_th == 0) {
        c1_trabajar(l, 0);
        return;
    }
    pthread_mutex_lock(&l->mu);
    l->activos = l->n_th;
    l->gen++;
    pthread_cond_broadcast(&l->cv_ir);
    pthread_mutex_unlock(&l->mu);
    c1_trabajar(l, 0);
    pthread_mutex_lock(&l->mu);
    while (l->activos > 0) pthread_cond_wait(&l->cv_fin, &l->mu);
    pthread_mutex_unlock(&l->mu);
}

/* ---------------------------------------------------------------- fila: barrido de K0 */

/* Cortes de las aristas activas con la subfila ys, como en scanline_fill_worker: los de x en (0, w) quedan en xs,
 * ordenados (devuelve cuántos), y los de x <= 0 se suman a *winding. xs: sitio para 2 act_len cortes; cub: para act_len + 1 enteros. */
static inline int c1_cortes(const bp_edge *edges, const int *act, int act_len, double ys, int w, bp_act_x *xs,
                            int *cub, int *winding) {
    int n_xs = 0;
    for (int i = 0; i < act_len; i++) {
        const bp_edge *e = &edges[act[i]];
        if (e->ymin <= ys && ys < bp_edge_ymax(e)) {
            double ex = e->x0 + (ys - e->ymin) * e->dx_dy;
            int d = bp_edge_dir(e);
            if (ex <= 0.0) {
                *winding += d;
            } else if (ex < (double)w) {
                xs[n_xs].x = ex;
                xs[n_xs].dir = d;
                xs[n_xs].e = act[i];
                n_xs++;
            }
        }
    }
    sort_act_x_aux(xs, n_xs, xs + act_len, cub);
    return n_xs;
}

/* Las aportaciones a row_cov de la subfila sub, con sus cortes xs en orden y la vuelta winding a la izquierda de x = 0,
 * de izquierda a derecha y como barrido_subfila; amplía [*mn, *mx] con los píxeles tocados. */
static inline int c1_tramos_subfila(const bp_act_x *xs, int n_xs, int winding, bool eo, int w, int sub, c1_ent *E,
                                    int *min_tx, int *max_tx) {
    int n = 0, mn = *min_tx, mx = *max_tx;
    bool inside = eo ? ((winding & 1) != 0) : (winding != 0);
    if (n_xs == 0) {
        if (inside) {
            *min_tx = 0;
            *max_tx = w - 1;
            E[n++] = (c1_ent){0, w, 0.0f, sub};
        }
        return n;
    }

    double span_x0 = 0.0;
    for (int i = 0; i <= n_xs; i++) {
        if (i == n_xs) {
            if (!inside) break;
            double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
            double sx1 = (double)w;
            if (sx1 > sx0) {
                int ix0 = (int)floor(sx0);
                if (ix0 < mn) mn = ix0;
                mx = w - 1;
                if (ix0 >= 0 && ix0 < w) {
                    E[n++] = (c1_ent){ix0, -1, (float)((double)(ix0 + 1) - sx0), sub};
                }
                if (ix0 + 1 < w) E[n++] = (c1_ent){ix0 + 1, w, 0.0f, sub};
            }
            break;
        }
        winding += xs[i].dir;
        bool now_inside = eo ? ((winding & 1) != 0) : (winding != 0);
        if (!inside && now_inside) {
            span_x0 = xs[i].x;
            inside = true;
        } else if (inside && !now_inside) {
            double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
            double sx1 = xs[i].x > (double)w ? (double)w : xs[i].x;
            if (sx1 > sx0) {
                int ix0 = (int)floor(sx0);
                int ix1 = (int)floor(sx1);
                if (ix0 < mn) mn = ix0;
                int clamp_x1 = ix1 < w ? ix1 : (w - 1);
                if (clamp_x1 > mx) mx = clamp_x1;

                if (ix0 == ix1) {
                    if (ix0 >= 0 && ix0 < w) {
                        E[n++] = (c1_ent){ix0, -1, (float)(sx1 - sx0), sub};
                    }
                } else {
                    if (ix0 >= 0 && ix0 < w) {
                        E[n++] = (c1_ent){ix0, -1, (float)((double)(ix0 + 1) - sx0), sub};
                    }
                    int end_full = ix1 < w ? ix1 : w;
                    if (ix0 + 1 < end_full) E[n++] = (c1_ent){ix0 + 1, end_full, 0.0f, sub};
                    if (ix1 >= 0 && ix1 < w) {
                        E[n++] = (c1_ent){ix1, -1, (float)(sx1 - (double)ix1), sub};
                    }
                }
            }
            inside = false;
        }
    }
    *min_tx = mn;
    *max_tx = mx;
    return n;
}

/* Las aportaciones de la fila y a row_cov, en el orden de scanline_fill_worker. */
static int c1_tramos(const bp_edge *edges, const int *act, int act_len, const int *lw_row, bool eo,
                     int y, int w, bp_act_x *xs, int *cub, c1_ent *E, int *min_tx, int *max_tx) {
    int n = 0;
    *min_tx = w;
    *max_tx = -1;
    for (int sub = 0; sub < 4; sub++) {
        int winding = lw_row ? lw_row[sub] : 0;
        int n_xs = c1_cortes(edges, act, act_len, (double)y + c1_sub[sub], w, xs, cub, &winding);
        n += c1_tramos_subfila(xs, n_xs, winding, eo, w, sub, E + n, min_tx, max_tx);
    }
    return n;
}

/* row_cov[p] de K0: las aportaciones al píxel p, sumadas en el mismo orden. */
static inline float c1_suma(const c1_ent *E, int n, int p) {
    float s = 0.0f;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            if (E[i].a == p) {
                s += E[i].v;
                C1_OPACO(s);
            }
        } else if (E[i].a <= p && p < E[i].b) {
            s += 1.0f;
            C1_OPACO(s);
        }
    }
    return s;
}

/* c1_segmentos con muchas aportaciones: los bordes de los tramos, en un mapa de bits, salen ordenados y sin repetir, y cada
 * aportación se suma solo a los tramos que cubre. Cada tramo recibe las suyas en el mismo orden que en c1_suma. */
#define C1_MAPA_PIXELES 16384
#define C1_MAPA_DESDE 16 /* con menos aportaciones cuesta menos comparar todas */
static inline int c1_mapa_puesto(const uint64_t *mapa, const uint16_t *antes, int p) {
    return antes[p >> 6] + __builtin_popcountll(mapa[p >> 6] & ((UINT64_C(1) << (p & 63)) - 1));
}

static int c1_segmentos_mapa(const c1_ent *E, int n, int lx0, int lx1, c1_seg *S) {
    uint64_t mapa[C1_MAPA_PIXELES / 64 + 1];
    uint16_t antes[C1_MAPA_PIXELES / 64 + 1];
    const int ancho = lx1 - lx0, np = ancho / 64 + 1;
    memset(mapa, 0, (size_t)np * sizeof(mapa[0]));
    mapa[0] = 1;
    mapa[ancho >> 6] |= UINT64_C(1) << (ancho & 63);
    for (int i = 0; i < n; i++) {
        const int a = (E[i].a > lx0 ? E[i].a : lx0) - lx0;
        const int z = E[i].b < 0 ? E[i].a + 1 : E[i].b, b = (z < lx1 ? z : lx1) - lx0;
        if (a >= b) continue;
        mapa[a >> 6] |= UINT64_C(1) << (a & 63);
        mapa[b >> 6] |= UINT64_C(1) << (b & 63);
    }
    int ns = 0;
    for (int k = 0; k < np; k++) {
        antes[k] = (uint16_t)ns;
        for (uint64_t v = mapa[k]; v; v &= v - 1) {
            const int p = lx0 + 64 * k + __builtin_ctzll(v);
            if (ns > 0) S[ns - 1].e = p;
            if (p == lx1) break;
            S[ns].s = p;
            S[ns++].suma = 0.0f;
        }
    }
    for (int i = 0; i < n; i++) {
        const int a = (E[i].a > lx0 ? E[i].a : lx0) - lx0;
        const int z = E[i].b < 0 ? E[i].a + 1 : E[i].b, b = (z < lx1 ? z : lx1) - lx0;
        if (a >= b) continue;
        const int k0 = c1_mapa_puesto(mapa, antes, a);
        if (E[i].b < 0) {
            S[k0].suma += E[i].v;
            continue;
        }
        const int k1 = c1_mapa_puesto(mapa, antes, b);
        for (int k = k0; k < k1; k++) S[k].suma += 1.0f;
    }
    return ns;
}

/* Tramos de [lx0, lx1) con la misma suma en todos sus píxeles. */
static int c1_segmentos(const c1_ent *E, int n, int lx0, int lx1, int *bp, c1_seg *S) {
    if (n >= C1_MAPA_DESDE && lx1 > lx0 && lx1 - lx0 <= C1_MAPA_PIXELES) return c1_segmentos_mapa(E, n, lx0, lx1, S);
    int nb = 0;
    bp[nb++] = lx0;
    bp[nb++] = lx1;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            int p = E[i].a;
            if (p >= lx0 && p < lx1) {
                bp[nb++] = p;
                bp[nb++] = p + 1;
            }
        } else {
            int a = E[i].a > lx0 ? E[i].a : lx0;
            int b = E[i].b < lx1 ? E[i].b : lx1;
            if (a < b) {
                bp[nb++] = a;
                bp[nb++] = b;
            }
        }
    }
    for (int i = 1; i < nb; i++) {
        int k = bp[i], j = i - 1;
        while (j >= 0 && bp[j] > k) {
            bp[j + 1] = bp[j];
            j--;
        }
        bp[j + 1] = k;
    }
    int ns = 0;
    for (int i = 0; i + 1 < nb; i++) {
        int s = bp[i], e = bp[i + 1];
        if (s >= e || s < lx0 || e > lx1) continue;
        S[ns].s = s;
        S[ns].e = e;
        S[ns].suma = c1_suma(E, n, s);
        ns++;
    }
    return ns;
}

/* ¿Hay algún píxel vivo en [a, b)? */
static inline bool c1_hay_vivo(const uint8_t *m, int a, int b) {
    for (; b - a >= 32; a += 32) {
        uint64_t v[4];
        memcpy(v, m + a, sizeof v);
        if (v[0] | v[1] | v[2] | v[3]) return true;
    }
    for (; b - a >= 8; a += 8) {
        uint64_t v;
        memcpy(&v, m + a, sizeof v);
        if (v) return true;
    }
    for (; a < b; a++) {
        if (m[a]) return true;
    }
    return false;
}

/* La parte de cada subfila de la fila y dentro del recorte, [cl[k], cr[k]) o vacía: los tramos de
 * c1_tramos (misma x, mismo winding, mismas sujeciones a [0, w)), del primero al último. Con un recorte
 * de un solo tramo (c1_un_tramo) hay uno; más solo por redondeo de x en aristas que se cruzan, y entonces se
 * juntan. */
static void c1_subfilas(const bp_edge *edges, const int *act, int act_len, const int *lw_row, bool eo,
                        int y, int w, bp_act_x *xs, int *cub, float *cl, float *cr) {
    for (int sub = 0; sub < 4; sub++) {
        int winding = lw_row ? lw_row[sub] : 0;
        int n_xs = c1_cortes(edges, act, act_len, (double)y + c1_sub[sub], w, xs, cub, &winding);
        double a = C1_VACIO, b = -C1_VACIO, span_x0 = 0.0;
        bool inside = eo ? ((winding & 1) != 0) : (winding != 0);
        for (int i = 0; i <= n_xs; i++) {
            double sx1;
            if (i == n_xs) {
                if (!inside) break;
                sx1 = (double)w;
            } else {
                winding += xs[i].dir;
                bool now_inside = eo ? ((winding & 1) != 0) : (winding != 0);
                if (!inside && now_inside) {
                    span_x0 = xs[i].x;
                    inside = true;
                }
                if (!inside || now_inside) continue;
                inside = false;
                sx1 = xs[i].x > (double)w ? (double)w : xs[i].x;
            }
            double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
            if (sx1 > sx0) {
                if (sx0 < a) a = sx0;
                if (sx1 > b) b = sx1;
            }
        }
        cl[sub] = (float)a;
        cr[sub] = (float)b;
    }
}

/* ---------------------------------------------------------------- fila: efectos */

/* Los píxeles [a, b) de la fila d pasan a ser opacos de color rgb. Va por memcmp y memcpy de tramos enteros:
 * si ya lo son (repintar del mismo color) solo se leen, y si no, el primero se copia doblando. */
static void c1_tramo_opaco(float *d, int a, int b, const float *rgb) {
    if (a >= b) return;
    const float v[4] = {rgb[0], rgb[1], rgb[2], 1.0f};
    float *p = d + (size_t)a * 4u;
    size_t n = (size_t)(b - a);
    if (memcmp(p, v, sizeof v) == 0 && (n == 1 || memcmp(p, p + 4, (n - 1) * sizeof v) == 0)) return;
    memcpy(p, v, sizeof v);
    for (size_t hecho = 1; hecho < n;) {
        size_t k = hecho < n - hecho ? hecho : n - hecho;
        memcpy(p + hecho * 4u, p, k * sizeof v);
        hecho += k;
    }
}

/* Los píxeles vivos (m != 0) de [a, b), opacos de color rgb, por tramos seguidos. */
static void c1_vivos_opacos(float *d, const uint8_t *m, int a, int b, const float *rgb) {
    while (a < b) {
        while (a < b && !m[a]) a++;
        const uint8_t *z = a < b ? memchr(m + a, 0, (size_t)(b - a)) : NULL;
        int e = z ? (int)(z - m) : b;
        c1_tramo_opaco(d, a, e, rgb);
        a = e;
    }
}

/* Área viva de [px, px + 1) (0..1): la parte de cada tramo dentro del píxel, sumada en el orden de las
 * subfilas con los términos float de c1_tramos y la misma barrera que c1_suma, por 1/4. */
static inline float c1_area(const float *xl, const float *xr, int px) {
    double p0 = (double)px, p1 = p0 + 1.0;
    float s = 0.0f;
    for (int k = 0; k < 4; k++) {
        double a = xl[k], b = xr[k];
        if (!(a < b) || b <= p0 || a >= p1) continue;
        s += (a <= p0 && b >= p1) ? 1.0f : (float)((b < p1 ? b : p1) - (a > p0 ? a : p0));
        C1_OPACO(s);
    }
    return s * 0.25f;
}

/* Píxeles [*fa, *fb) llenos en las cuatro subfilas (área 1). */
static inline void c1_llenos(const float *xl, const float *xr, int *fa, int *fb) {
    float a = xl[0], b = xr[0];
    for (int k = 1; k < 4; k++) {
        if (xl[k] > a) a = xl[k];
        if (xr[k] < b) b = xr[k];
    }
    *fa = *fb = 0;
    if (!(a < b)) return;
    int ca = (int)ceilf(a), fl = (int)floorf(b);
    if (ca < fl) {
        *fa = ca;
        *fb = fl;
    }
}

/* Relleno pendiente de la fila y (NULL: ninguno). */
static inline const float *c1_pend(const bp_c1_lote *l, int y) {
    const c1_fila *f = &l->F[y];
    const c1_banda *b = &l->B[y / KRIPTA_C1_FILAS];
    if (b->bseq > f->mseq && b->bseq > f->pseq) return b->rgb;
    if (f->pseq > f->mseq) return f->rgb;
    return NULL;
}

/* Las cuatro subfilas de una fila, o los cuatro canales de un píxel, a la vez. */
typedef float c1_v4 __attribute__((vector_size(16)));
typedef int32_t c1_m4 __attribute__((vector_size(16)));
/* Dos subfilas en double. */
typedef double c1_d2 __attribute__((vector_size(16)));
typedef int64_t c1_l2 __attribute__((vector_size(16)));

static inline c1_v4 c1_v4_de(const float *p) {
    c1_v4 v;
    memcpy(&v, p, sizeof v);
    return v;
}
static inline c1_v4 c1_v4_todo(float x) {
    c1_v4 v = {x, x, x, x};
    return v;
}
/* m ? a : b por subfila (m: 0 o -1). */
static inline c1_v4 c1_v4_sel(c1_m4 m, c1_v4 a, c1_v4 b) {
    return (c1_v4)((m & (c1_m4)a) | (~m & (c1_m4)b));
}
/* Mínimo y máximo de dos valores y de las cuatro subfilas (sin NaN). En x86, donde NaN cuenta, fmin y fmax son
 * llamadas a libm: minss(x, y) es x < y ? x : y, lo que devuelve la fminf de glibc sin NaN (y lo mismo las demás),
 * bit a bit. Las máscaras valen 0 o ~0 en cada subfila. */
#if defined(__SSE2__)
#include <emmintrin.h>
static inline float c1_minf(float x, float y) {
    return _mm_cvtss_f32(_mm_min_ss(_mm_set_ss(x), _mm_set_ss(y)));
}
static inline float c1_maxf(float x, float y) {
    return _mm_cvtss_f32(_mm_max_ss(_mm_set_ss(x), _mm_set_ss(y)));
}
static inline double c1_mind(double x, double y) {
    return _mm_cvtsd_f64(_mm_min_sd(_mm_set_sd(x), _mm_set_sd(y)));
}
static inline double c1_maxd(double x, double y) {
    return _mm_cvtsd_f64(_mm_max_sd(_mm_set_sd(x), _mm_set_sd(y)));
}
static inline float c1_v4_min(c1_v4 v) {
    __m128 p = _mm_min_ps((__m128)v, _mm_shuffle_ps((__m128)v, (__m128)v, _MM_SHUFFLE(3, 3, 1, 1)));
    return _mm_cvtss_f32(_mm_min_ss(p, _mm_movehl_ps(p, p)));
}
static inline float c1_v4_max(c1_v4 v) {
    __m128 p = _mm_max_ps((__m128)v, _mm_shuffle_ps((__m128)v, (__m128)v, _MM_SHUFFLE(3, 3, 1, 1)));
    return _mm_cvtss_f32(_mm_max_ss(p, _mm_movehl_ps(p, p)));
}
static inline c1_d2 c1_d2_raiz(c1_d2 v) { return (c1_d2)_mm_sqrt_pd(_mm_max_pd((__m128d)v, _mm_setzero_pd())); }
static inline c1_v4 c1_v4_de_d2(c1_d2 a, c1_d2 b) {
    return (c1_v4)_mm_movelh_ps(_mm_cvtpd_ps((__m128d)a), _mm_cvtpd_ps((__m128d)b));
}
static inline bool c1_m4_alguno(c1_m4 m) { return _mm_movemask_ps((__m128)m) != 0; }
static inline bool c1_m4_todos(c1_m4 m) { return _mm_movemask_ps((__m128)m) == 15; }
/* v + dif * k */
static inline c1_v4 c1_v4_sumar(c1_v4 v, c1_v4 dif, float k) {
    return (c1_v4){BP_SUMAF(v[0], dif[0], k), BP_SUMAF(v[1], dif[1], k), BP_SUMAF(v[2], dif[2], k), v[3]};
}
#else
static inline float c1_minf(float x, float y) { return fminf(x, y); }
static inline float c1_maxf(float x, float y) { return fmaxf(x, y); }
static inline double c1_mind(double x, double y) { return fmin(x, y); }
static inline double c1_maxd(double x, double y) { return fmax(x, y); }
static inline c1_d2 c1_d2_raiz(c1_d2 v) { return (c1_d2){sqrt(fmax(v[0], 0.0)), sqrt(fmax(v[1], 0.0))}; }
static inline c1_v4 c1_v4_de_d2(c1_d2 a, c1_d2 b) {
    return (c1_v4){(float)a[0], (float)a[1], (float)b[0], (float)b[1]};
}
static inline c1_v4 c1_v4_sumar(c1_v4 v, c1_v4 dif, float k) { return v + dif * k; }
#if defined(__aarch64__)
static inline float c1_v4_min(c1_v4 v) { return vminnmvq_f32((float32x4_t)v); }
static inline float c1_v4_max(c1_v4 v) { return vmaxnmvq_f32((float32x4_t)v); }
static inline bool c1_m4_alguno(c1_m4 m) { return vmaxvq_u32((uint32x4_t)m) != 0; }
static inline bool c1_m4_todos(c1_m4 m) { return vminvq_u32((uint32x4_t)m) != 0; }
#else
static inline float c1_v4_min(c1_v4 v) { return fminf(fminf(v[0], v[1]), fminf(v[2], v[3])); }
static inline float c1_v4_max(c1_v4 v) { return fmaxf(fmaxf(v[0], v[1]), fmaxf(v[2], v[3])); }
static inline bool c1_m4_alguno(c1_m4 m) { return (m[0] | m[1] | m[2] | m[3]) != 0; }
static inline bool c1_m4_todos(c1_m4 m) { return (m[0] & m[1] & m[2] & m[3]) != 0; }
#endif
#endif

/* Diferencia rgb - m (alfa 0) para c1_depositar. */
static inline c1_v4 c1_dif(const float *rgb, const float *m) {
    c1_v4 v = {rgb[0] - m[0], rgb[1] - m[1], rgb[2] - m[2], 0.0f};
    return v;
}

/* El área da del píxel d, que la superficie cuenta con el color m (opaco), pasa a tener el color rgb (opaco):
 * en premultiplicado, rgb += (rgb - m) * da y la alfa no cambia (dif = c1_dif(rgb, m)). */
static inline void c1_depositar(float *d, c1_v4 dif, float da) {
    c1_v4 v = c1_v4_de(d);
    float k = da;
    if (__builtin_expect(v[3] < 0.9999f, 0)) k = da / v[3];   /* casi nunca: la página suele ser opaca */
    v = c1_v4_sumar(v, dif, k);
    memcpy(d, &v, sizeof v);
}

/* Un cuarto de la parte de los trozos [a[k], b[k]) (uno por subfila; vacío si b[k] <= a[k]) dentro de [px, px + 1). */
static inline float c1_peso(c1_v4 a, c1_v4 b, float px) {
    c1_v4 p0 = c1_v4_todo(px), p1 = c1_v4_todo(px + 1.0f);
    c1_v4 v = c1_v4_sel(b < p1, b, p1) - c1_v4_sel(a > p0, a, p0);
    v = c1_v4_sel(v > 0.0f, v, c1_v4_todo(0.0f));
    return ((v[0] + v[1]) + (v[2] + v[3])) * 0.25f;
}

/* Los trozos [a[k], b[k]) dejan de estar vivos: cada píxel vivo que tocan recibe el pendiente rgb en su peso. Lo
 * normal es que quepan en uno o dos píxeles (el borde se mueve poco de un recorte al siguiente): el peso del
 * segundo es el total menos el del primero. */
static inline void c1_depositar_trozos(float *d, const uint8_t *m, c1_v4 dif, c1_v4 a, c1_v4 b) {
    c1_m4 v = a < b;
    if (!c1_m4_alguno(v)) return;
    float lo = c1_v4_min(c1_v4_sel(v, a, c1_v4_todo(C1_VACIO)));
    float hi = c1_v4_max(c1_v4_sel(v, b, c1_v4_todo(-C1_VACIO)));
    c1_v4 len = c1_v4_sel(v, b - a, c1_v4_todo(0.0f));
    float tot = ((len[0] + len[1]) + (len[2] + len[3])) * 0.25f;
    int p0 = (int)floorf(lo), p1 = (int)ceilf(hi);
    if (p1 - p0 <= 2) {
        float w0 = p1 - p0 == 1 ? tot : c1_peso(a, b, (float)p0);
        if (m[p0]) c1_depositar(&d[(size_t)p0 * 4u], dif, w0);
        if (p1 - p0 == 2 && m[p0 + 1]) c1_depositar(&d[(size_t)(p0 + 1) * 4u], dif, tot - w0);
        return;
    }
    for (int px = p0; px < p1; px++) {
        if (!m[px]) continue;
        float w = c1_peso(a, b, (float)px);
        if (w > 0.0f) c1_depositar(&d[(size_t)px * 4u], dif, w);
    }
}

#include "dibujo/kripta_recortes_tramos.inc"

/* La parte viva de la fila y, de color m, pasa a tener el color rgb: los píxeles llenos lo toman y los
 * parciales lo reciben en su área viva. */
static void c1_escribir_vivo(bp_c1_lote *l, int y, const float *rgb) {
    const c1_fila *f = &l->F[y];
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    c1_v4 dif = c1_dif(rgb, f->m);
    c1_cursor q = c1_llenos_vano(l, y);
    for (int px = f->lx0; px < f->lx1; px++) {
        if (px == q.fa) {
            c1_vivos_opacos(d, m, q.fa, q.fb, rgb);
            px = q.fb - 1;
            c1_llenos_sigue(l, y, &q);
            continue;
        }
        if (!m[px]) continue;
        float a = c1_area_viva(l, y, px, &q);
        if (a > 0.0f) c1_depositar(&d[(size_t)px * 4u], dif, a);
    }
}

static inline void c1_fila_vacia(c1_fila *f) {
    f->lx0 = f->lx1 = 0;
    f->nv = 0;
    for (int k = 0; k < 4; k++) {
        f->xl[k] = C1_VACIO;
        f->xr[k] = -C1_VACIO;
    }
}

/* La fila deja de ser uniforme (un relleno ha compuesto en su parte viva). */
static inline void c1_desunificar(bp_c1_lote *l, int y) {
    l->F[y].uni = false;
    l->B[y / KRIPTA_C1_FILAS].uni = false;
}

/* El recorte mata la fila entera: lo vivo recibe antes el relleno pendiente rgb (NULL: ninguno). */
static void c1_matar_fila_de(bp_c1_lote *l, int y, const float *rgb) {
    c1_fila *f = &l->F[y];
    if (f->lx0 >= f->lx1) return;
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    if (rgb) c1_escribir_vivo(l, y, rgb);
    memset(m + f->lx0, 0, (size_t)(f->lx1 - f->lx0));
    c1_fila_vacia(f);
}

static void c1_matar_fila(bp_c1_lote *l, int y) {
    c1_matar_fila_de(l, y, c1_pend(l, y));
}

static void c1_fila_ajustar(bp_c1_lote *l, int y);

/* Recorte de la fila viva y: la parte viva de cada subfila pasa a ser su intersección con [vl[k], vr[k]).
 * Lo que se pierde recibe el relleno pendiente rgb (NULL: ninguno); los píxeles fuera del nuevo vano quedan a 0 en la
 * máscara. false si la fila no cambia. */
static inline bool c1_fila_recorte_de(bp_c1_lote *l, int y, c1_v4 vl, c1_v4 vr, const float *rgb) {
    c1_fila *f = &l->F[y];
    const c1_v4 vac = c1_v4_todo(C1_VACIO), xl = c1_v4_de(f->xl), xr = c1_v4_de(f->xr);
    c1_v4 a = c1_v4_sel(xl > vl, xl, vl), b = c1_v4_sel(xr < vr, xr, vr);
    c1_m4 viva = a < b;
    c1_v4 nl = c1_v4_sel(viva, a, vac), nr = c1_v4_sel(viva, b, -vac);
    if (!c1_m4_alguno((nl != xl) | (nr != xr))) return false;
    if (__builtin_expect(f->nv != 0, 0) && !c1_huecos_dentro(l, y, nl, nr)) {
        c1_fila_quitar(l, y, -vac, vl, rgb);
        c1_fila_quitar(l, y, vr, vac, rgb);
        c1_fila_ajustar(l, y);
        return true;
    }
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    if (rgb) {
        /* Lo que muere: [xl, nl) a la izquierda y [nr, xr) a la derecha de cada subfila que sigue viva, [xl, xr) de
         * la que se vacía. */
        float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
        c1_v4 dif = c1_dif(rgb, f->m);
        c1_depositar_trozos(d, m, dif, xl, c1_v4_sel(viva, nl, xr));
        c1_depositar_trozos(d, m, dif, c1_v4_sel(viva, nr, xr), xr);
    }
    /* Nuevo vano: los píxeles que tocan la parte viva, sin los muertos de los extremos. Solo cambia si toda la
     * parte viva queda a la derecha de lx0 + 1 o a la izquierda de lx1 - 1. */
    bool vano = false;
    if (c1_m4_todos(nl >= c1_v4_todo((float)(f->lx0 + 1))) ||
        c1_m4_todos(nr <= c1_v4_todo((float)(f->lx1 - 1)))) {
        vano = true;
        float hl = c1_v4_min(nl), hr = c1_v4_max(nr);
        int na = f->lx1, nb = f->lx1;
        if (hl < hr) {
            int ia = (int)floorf(hl), ib = (int)ceilf(hr);
            na = ia > f->lx0 ? ia : f->lx0;
            nb = ib < f->lx1 ? ib : f->lx1;
            if (na > nb) na = nb;
        }
        memset(m + f->lx0, 0, (size_t)(na - f->lx0));
        memset(m + nb, 0, (size_t)(f->lx1 - nb));
        while (na < nb && !m[na]) na++;
        while (nb > na && !m[nb - 1]) nb--;
        if (na >= nb) {
            c1_fila_vacia(f);
            return true;
        }
        f->lx0 = na;
        f->lx1 = nb;
        c1_v4 fa = c1_v4_todo((float)na), fb = c1_v4_todo((float)nb);
        a = c1_v4_sel(nl > fa, nl, fa);
        b = c1_v4_sel(nr < fb, nr, fb);
        viva = a < b;
        nl = c1_v4_sel(viva, a, vac);
        nr = c1_v4_sel(viva, b, -vac);
    }
    memcpy(f->xl, &nl, sizeof nl);
    memcpy(f->xr, &nr, sizeof nr);
    if (__builtin_expect(f->nv != 0, 0) && vano) c1_huecos_ajustar(l, y); /* puede haber movido un extremo */
    return true;
}

/* La fila y tras quitarle huecos: los que han llegado a un extremo dejan de serlo, y el vano se ciñe a lo que queda. */
static void c1_fila_ajustar(bp_c1_lote *l, int y) {
    c1_fila *f = &l->F[y];
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float a = c1_v4_min(c1_v4_de(f->xl)), b = c1_v4_max(c1_v4_de(f->xr));
    int na = a < b ? (int)a : f->lx1, nb = a < b ? (int)ceilf(b) : f->lx1;
    memset(m + f->lx0, 0, (size_t)(na - f->lx0));
    memset(m + nb, 0, (size_t)(f->lx1 - nb));
    if (na >= nb) {
        c1_fila_vacia(f);
        return;
    }
    f->lx0 = na;
    f->lx1 = nb;
}

static bool c1_fila_recorte(bp_c1_lote *l, int y, c1_v4 vl, c1_v4 vr) {
    return c1_fila_recorte_de(l, y, vl, vr, c1_pend(l, y));
}

/* Escribe el pendiente en lo vivo de la fila (seq: operación en curso); m pasa a ser el pendiente. */
static void c1_materializar_fila(bp_c1_lote *l, int y, long long seq) {
    c1_fila *f = &l->F[y];
    const float *rgb = c1_pend(l, y);
    f->mseq = seq;
    if (!rgb) return;
    c1_escribir_vivo(l, y, rgb);
    f->m[0] = rgb[0];
    f->m[1] = rgb[1];
    f->m[2] = rgb[2];
}

/* ¿Cubre el recorte enteros todos los píxeles vivos de las filas [lo, hi)? Entonces taparlos es lo mismo que pintarlos encima, y da igual lo que
 * haya fuera de la ventana. */
static __attribute__((noinline)) bool c1_todo_lleno(const bp_c1_lote *l, int lo, int hi) {
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        const c1_cursor q = c1_llenos_fila(l, y);
        if (q.fa > f->lx0 || q.fb < f->lx1) return false;
    }
    return true;
}

#define C1_MIRA_PUNTOS 256
static void c1_ruta_de(const c1_tanda *t, const c1_op *o, bp_path *p);

/* Lo que hay que saber de las aristas de una ruta para c1_ruta_llega en las filas [lo, hi). De un relleno de muchos puntos, casi ninguna las
 * corta, y las que quedan enteras a un lado de lo que hay que cubrir no hace falta ordenarlas. n < 0, sin buscar. */
#define C1_MIRA_JUNTOS 1e-4 /* cortes tan cerca del primero son el mismo */
#define C1_MIRA_MARGEN 0.1  /* más que C1_MIRA_PUNTOS cortes seguidos, cada uno junto al anterior */
typedef struct c1_cortan {
    int lo, hi, n;
    int vueltas;   /* las que dan las que cortan todas las filas a la izquierda, que no están en v */
    bool lejos;    /* ninguna entra en lo que hay que cubrir: el contorno no pasa de un lado al otro y da las mismas vueltas en todas las filas */
    bool en_orden; /* orden es el de los cortes de la última subfila que se miró */
    int64_t pasos; /* aristas miradas y cortes movidos: el trabajo hecho (tests/dibujo/lote_orden.c) */
    uint8_t orden[C1_MIRA_PUNTOS];
    double a, b;   /* hay que cubrir [a, b] */
    double v[C1_MIRA_PUNTOS][4]; /* x, y de un extremo y del otro */
} c1_cortan;
_Static_assert(C1_MIRA_PUNTOS <= 256, "c1_cortan.orden");

/* La x del corte de la arista v, de las de c1_cortan, a la altura y. Fuera de línea, para que sea la misma cuenta al clasificar y al cortar:
 * redondeada y todo, solo crece o solo baja con y, por grandes que sean las coordenadas. */
static __attribute__((noinline)) double c1_corte_x(const double *v, double y) { return v[0] + (v[2] - v[0]) * ((y - v[1]) / (v[3] - v[1])); }

static void c1_cortan_buscar(const bp_c1_lote *l, const c1_tanda *t, const c1_op *o, c1_cortan *A) {
    bp_path p;
    c1_ruta_de(t, o, &p);
    const double lo = A->lo, hi = A->hi;
    /* lo que hay que cubrir: lo de fuera y el píxel de la ventana que lo toca; de los de dentro responde quien llama */
    A->a = o->vx0 < 0.0f ? (double)o->vx0 : l->w - 0.5;
    A->b = o->vx1 > (float)l->w ? (double)o->vx1 : 0.5;
    double y[C1_MIRA_PUNTOS];
    for (int i = 0; i < p.pt_len; i++) y[i] = BP_AFIN(o->ctm.b, p.pts[i].x, o->ctm.d, p.pts[i].y, o->ctm.f);
    A->n = A->vueltas = 0;
    A->en_orden = false;
    A->lejos = true;
    A->pasos += p.pt_len;
    for (int s = 0; s < p.sub_len; s++) {
        const int ini = p.subs[s].start, m = BP_SUB_COUNT(&p.subs[s]);
        for (int i = 0; i < m; i++) {
            const int j = ini + i, k = ini + (i + 1 < m ? i + 1 : 0);
            if ((y[j] <= lo && y[k] <= lo) || (y[j] >= hi && y[k] >= hi)) continue;
            double *v = A->v[A->n];
            v[0] = BP_AFIN(o->ctm.a, p.pts[j].x, o->ctm.c, p.pts[j].y, o->ctm.e);
            v[1] = y[j];
            v[2] = BP_AFIN(o->ctm.a, p.pts[k].x, o->ctm.c, p.pts[k].y, o->ctm.e);
            v[3] = y[k];
            /* El corte cae entre donde la arista entra en las filas y donde sale: sus extremos pueden estar lejísimos, uno a cada lado, y
             * ella pasar de largo. Si es horizontal o no cabe en un double, entre los extremos. */
            double x0 = c1_corte_x(v, fmin(fmax(v[1], lo), hi)), x1 = c1_corte_x(v, fmin(fmax(v[3], lo), hi));
            if (isnan(x0) || isnan(x1)) {
                x0 = v[0];
                x1 = v[2];
            }
            if (fmin(x0, x1) >= A->b + C1_MIRA_MARGEN) continue;
            const bool izquierda = fmax(x0, x1) < A->a - C1_MIRA_MARGEN;
            if (izquierda && fmin(y[j], y[k]) <= lo && fmax(y[j], y[k]) >= hi) {
                A->vueltas += y[j] <= lo ? 1 : -1;
                continue;
            }
            A->lejos = A->lejos && izquierda;
            A->orden[A->n] = (uint8_t)A->n;
            A->n++;
        }
    }
}

typedef struct c1_corte { double x; int d; int i; } c1_corte; /* i: de qué arista de c1_cortan */

/* Por x. Seguidos, los cortes de dos subfilas vienen casi en el mismo orden, y basta la última pasada: en toda la franja, dos aristas se
 * cruzan una vez. */
static int64_t c1_ordenar_cortes(c1_corte *c, int n, bool casi) {
    static const int salto[] = {57, 23, 10, 4, 1};
    int64_t movidos = 0;
    for (int s = casi ? 4 : 0; s < 5; s++) {
        const int g = salto[s];
        for (int i = g; i < n; i++) {
            const c1_corte t = c[i];
            int j = i;
            for (; j >= g && c[j - g].x > t.x; j -= g, movidos++) c[j] = c[j - g];
            c[j] = t;
        }
    }
    return movidos;
}

/* ¿Está dentro del relleno lo que tiene estas vueltas? */
static inline bool c1_mira_dentro(bool eo, int vueltas) { return eo ? (vueltas & 1) != 0 : vueltas != 0; }

/* ¿Cubre el relleno [A->a, A->b] a la altura yc? */
static bool c1_mira_cubre(c1_cortan *A, bool eo, double yc) {
    const double a = A->a, b = A->b, e = C1_MIRA_JUNTOS;
    c1_corte c[C1_MIRA_PUNTOS];
    uint8_t resto[C1_MIRA_PUNTOS];
    int n = 0, nr = 0, vueltas = A->vueltas;
    for (int k = 0; k < A->n; k++) {
        const int i = A->orden[k];
        const double *u = A->v[i], *v = u + 2;
        if ((u[1] <= yc) != (v[1] <= yc)) {
            const double x = c1_corte_x(u, yc);
            const int d = u[1] <= yc ? 1 : -1;
            if (x < a - C1_MIRA_MARGEN) {
                vueltas += d;
            } else if (!(x >= b + C1_MIRA_MARGEN)) {
                c[n++] = (c1_corte){x, d, i};
                continue;
            }
        }
        resto[nr++] = (uint8_t)i;
    }
    A->pasos += A->n + c1_ordenar_cortes(c, n, A->en_orden);
    for (int i = 0; i < n; i++) A->orden[i] = (uint8_t)c[i].i;
    memcpy(A->orden + n, resto, (size_t)nr);
    A->en_orden = true;
    /* Los de antes del primer hueco, todos a la izquierda de a: solo cuentan sus vueltas. Desde él se juntan igual que con todos delante. */
    int i = 0;
    for (double x = a - C1_MIRA_MARGEN; i < n && c[i].x <= x + e; i++) {
        x = c[i].x;
        vueltas += c[i].d;
    }
    while (i < n && c[i].x < b - e) {
        const double x = c[i].x;
        if (x > a + e && !c1_mira_dentro(eo, vueltas)) return false;
        do vueltas += c[i++].d; while (i < n && c[i].x <= x + e);
    }
    return c1_mira_dentro(eo, vueltas);
}

/* Como c1_llega, del relleno de ruta o (con mira) en las filas [lo, hi), de las de A: en cada subfila, con lo que tiene fuera de la ventana.
 * Quien llama ya sabe que en la ventana la cubre: basta con que llegue en su centro o cerca de un extremo, que K0 redondea los altos a su
 * favor. */
static __attribute__((noinline)) bool c1_ruta_llega(const bp_c1_lote *l, const c1_op *o, int lo, int hi, c1_cortan *A) {
    if (A->n < 0) c1_cortan_buscar(l, &l->x, o, A);
    if (A->lejos) return c1_mira_cubre(A, o->eo, A->lo + 0.125);
    for (int f = 4 * lo; f < 4 * hi; f++) {
        const double y = 0.25 * f;
        if (!c1_mira_cubre(A, o->eo, y + 0.125) && !c1_mira_cubre(A, o->eo, y + 0.249) && !c1_mira_cubre(A, o->eo, y + 0.001)) return false;
    }
    return true;
}

/* Un relleno de muchos puntos (fase A): si se puede, decide de una vez para todas sus filas; si no, se mira por franjas. */
#define C1_MIRA_MUCHOS 24
static __attribute__((noinline)) void c1_mira_entera(const bp_c1_lote *l, const c1_tanda *t, c1_op *o, c1_cortan *A) {
    A->lo = o->y0;
    A->hi = o->y1;
    c1_cortan_buscar(l, t, o, A);
    if (!A->lejos) return;
    o->mira = false;
    o->corta = !c1_mira_cubre(A, o->eo, A->lo + 0.125);
}

/* El relleno de ruta o cubre lo que se ve vivo de las filas [lo, hi): ¿las tapa? Primero lo barato: mirar la ruta cuesta más. */
static inline bool c1_ruta_tapa(const bp_c1_lote *l, const c1_op *o, int lo, int hi, c1_cortan *A) {
    return (!o->mira && !o->corta) || c1_todo_lleno(l, lo, hi) || (o->mira && c1_ruta_llega(l, o, lo, hi, A));
}

/* Fila no uniforme a la que un relleno opaco cubre toda la parte viva: se compone ya, con alfa igual al
 * área viva (1 en el interior: K0 escribe rgb, 1), y la fila pasa a ser uniforme de ese color. */
static void c1_unificar(bp_c1_lote *l, int y, const float *rgb, long long seq) {
    c1_fila *f = &l->F[y];
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    c1_cursor q = c1_llenos_vano(l, y);
    for (int px = f->lx0; px < f->lx1; px++) {
        if (px == q.fa) {
            c1_vivos_opacos(d, m, q.fa, q.fb, rgb);
            px = q.fb - 1;
            c1_llenos_sigue(l, y, &q);
            continue;
        }
        if (!m[px]) continue;
        composite_straight_px(&d[(size_t)px * 4u], rgb[0], rgb[1], rgb[2], c1_area_viva(l, y, px, &q),
                              BP_BM_NORMAL);
    }
    f->m[0] = rgb[0];
    f->m[1] = rgb[1];
    f->m[2] = rgb[2];
    f->uni = true;
    f->mseq = seq;
}

/* El relleno o cubre toda la parte viva de la fila y K0 la sobrescribiría con su color. */
static void c1_pendiente(bp_c1_lote *l, int y, const c1_op *o) {
    c1_fila *f = &l->F[y];
    const float rgb[3] = {o->r, o->g, o->b};
    if (!f->uni) {
        c1_unificar(l, y, rgb, o->seq);
        return;
    }
    f->rgb[0] = rgb[0];
    f->rgb[1] = rgb[1];
    f->rgb[2] = rgb[2];
    f->pseq = o->seq;
}

/* Cierre de la fila: se materializa el pendiente y la máscara queda viva donde el área es >= 0,5. */
static void c1_cerrar_fila(bp_c1_lote *l, int y, long long seq) {
    c1_materializar_fila(l, y, seq);
    c1_fila *f = &l->F[y];
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    c1_cursor q = c1_llenos_fila(l, y);
    for (int px = f->lx0; px < f->lx1; px++) {
        if (c1_lleno(l, y, px, &q)) {
            px = q.fb - 1;
            continue;
        }
        if (m[px] && c1_area_viva(l, y, px, &q) < 0.5f) m[px] = 0;
    }
}

/* ¿Sobrescribe composite_straight_px con (r, g, b, 1) un píxel donde las subfilas del relleno Normal o suman suma? */
static inline bool c1_sobrescribe(const c1_op *o, float suma) {
    float cov = suma * 0.25f;
    if (cov <= 1e-6f) return false;
    if (cov > 1.0f) cov = 1.0f;
    float sa = o->a * cov;
    if (sa <= 1e-7f) return false;
    if (sa > 1.0f) sa = 1.0f;
    return sa >= 0.9999f;
}

/* Al buscar dónde sobrescribe, c1_segmentos ya sumó la cobertura de K0, en el orden de las
 * subfilas. Aprovecharla también donde no cubre toda la fila, sin expandirla a un float por
 * píxel. Solo el interior opaco de un vano lleno admite escribir el color por tramos. */
static bool c1_pintar_tramos(bp_c1_lote *l, const c1_tmp *t, const c1_op *o, int y) {
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    const c1_fila *f = &l->F[y];
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    const float rgb[3] = {o->r, o->g, o->b};
    c1_cursor q = c1_llenos_fila(l, y);
    bool toca = false;
    for (int i = 0; i < t->ns; i++) {
        const c1_seg *s = &t->S[i];
        /* S se puede reutilizar en otra fila. El recorte de esta solo afecta al recorrido. */
        if (s->s >= f->lx1) break;
        if (s->e <= f->lx0) continue;
        float cov = s->suma * 0.25f;
        if (cov <= 1e-6f) continue;
        if (cov > 1.0f) cov = 1.0f;
        const int tope = s->e < f->lx1 ? s->e : f->lx1;
        for (int px = s->s > f->lx0 ? s->s : f->lx0; px < tope; px++) {
            if (!m[px]) continue;
            const bool lleno = c1_lleno(l, y, px, &q);
            if (lleno && cov >= 0.9999f) {
                const int fin = tope < q.fb ? tope : q.fb;
                c1_vivos_opacos(d, m, px, fin, rgb);
                px = fin - 1;
            } else {
                float am = lleno ? 1.0f : c1_area_viva(l, y, px, &q);
                if (am <= 0.0f) continue;
                composite_straight_px(&d[(size_t)px * 4u], o->r, o->g, o->b, cov * am, BP_BM_NORMAL);
            }
            toca = true;
        }
    }
    return toca;
}

/* Relleno de ruta: si K0 sobrescribe toda la parte viva de la fila, queda pendiente; si no, se
 * materializa y se compone la fila con el código de scanline_fill_worker (modo relleno). A: las aristas de la franja. */
static void c1_fila_ruta(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int y, const c1_ent *E, int n,
                         int mn, int mx, c1_cortan *A) {
    if (n == 0) return;
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    if (!t->q_ok) {
        /* Tramos de [0, w) donde K0 sobrescribiría. */
        t->nq = 0;
        if (o->bm == BP_BM_NORMAL) {
            t->ns = c1_segmentos(E, n, 0, l->w, t->bp, t->S);
            for (int i = 0; i < t->ns; i++) {
                if (!c1_sobrescribe(o, t->S[i].suma)) continue;
                if (t->nq > 0 && t->Q[t->nq - 1].e == t->S[i].s) t->Q[t->nq - 1].e = t->S[i].e;
                else t->Q[t->nq++] = t->S[i];
            }
        }
        t->q_ok = true;
    }
    bool sobre = false;
    for (int i = 0; i < t->nq; i++) {
        if (t->Q[i].s <= lx0 && lx1 <= t->Q[i].e) { sobre = c1_ruta_tapa(l, o, y, y + 1, A); break; }
    }
    if (sobre) {
        c1_pendiente(l, y, o);
        return;
    }
    c1_materializar_fila(l, y, o->seq);
    /* Con alfa distinto de 1 se conservan los tres factores en el bucle original.
     * Adelantar el producto del alfa por la cobertura puede cambiar el redondeo. */
    if (o->bm == BP_BM_NORMAL && o->a == 1.0f) {
        if (c1_pintar_tramos(l, t, o, y)) c1_desunificar(l, y);
        return;
    }
    c1_cursor q = c1_llenos_fila(l, y);
    bool toca = false;
    float *row_cov = t->rc;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            row_cov[E[i].a] += E[i].v;
        } else {
            for (int px = E[i].a; px < E[i].b; px++) row_cov[px] += 1.0f;
        }
    }
    size_t row_off = (size_t)y * (size_t)l->w;
    if (mx >= mn) {
        /* Solo el vano vivo: fuera el área es 0 y la máscara puede estar sin escribir (bp_c1_guardado_filas). */
        for (int px = mn > lx0 ? mn : lx0; px <= mx && px < lx1; px++) {
            float cov = row_cov[px] * 0.25f;
            if (cov <= 1e-6f) continue;
            if (cov > 1.0f) cov = 1.0f;
            size_t idx = row_off + (size_t)px;
            if (!l->mask[idx]) continue;
            float am = c1_lleno(l, y, px, &q) ? 1.0f : c1_area_viva(l, y, px, &q);
            if (am <= 0.0f) continue;
            composite_straight_px(&l->rgba[idx * 4], o->r, o->g, o->b, o->a * cov * am, o->bm);
            toca = true;
        }
        memset(row_cov + mn, 0, (size_t)(mx - mn + 1) * sizeof(float));
    }
    if (toca) c1_desunificar(l, y);
}

/* bp_rect_batch_add_box_cov de K0 (bp_render.c) con peso 1, limitada a la fila py y a las columnas [xa, xb). */
static inline void c1_rect_fila(uint16_t *cov, int xa, int xb, int w, int h, int py,
                                float x0, float y0, float x1, float y1) {
    if (!(x1 > 0.0f) || !(x0 < (float)w) || !(y1 > 0.0f) || !(y0 < (float)h)) return;
    if (x0 < 0.0f) x0 = 0.0f;
    if (x1 > (float)w) x1 = (float)w;
    if (y0 < 0.0f) y0 = 0.0f;
    if (y1 > (float)h) y1 = (float)h;
    int ix0 = (int)x0;
    int iy0 = (int)y0;
    int ix1 = (int)x1;
    if ((float)ix1 < x1) ix1++;
    int iy1 = (int)y1;
    if ((float)iy1 < y1) iy1++;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix1 == ix0 + 1 && iy1 == iy0 + 1) {
        if (py != iy0 || ix0 < xa || ix0 >= xb) return;
        uint16_t *cell = cov + (ix0 - xa);
        if (*cell < 65535u) {
            uint32_t add = bp_caja_celda(x1 - x0, y1 - y0);
            uint32_t sum = (uint32_t)*cell + add;
            *cell = sum > 65535u ? 65535u : (uint16_t)sum;
        }
        return;
    }
    if (py < iy0 || py >= iy1) return;
    float cy0 = (float)py;
    float cy1 = cy0 + 1.0f;
    float oy = (y1 < cy1 ? y1 : cy1) - (y0 > cy0 ? y0 : cy0);
    if (oy <= 0.0f) return;
    float wy = bp_caja_fila(oy);
    int pa = ix0 > xa ? ix0 : xa;
    int pb = ix1 < xb ? ix1 : xb;
    if (pa < pb) bp_caja_sumar_fila(cov, xa, x0, x1, ix0, ix1, pa, pb, wy);
}

/* ¿Cubre el rectángulo (tras las sujeciones de K0) por completo los píxeles [lx0, lx1) de las filas
 * [y, yz)?
 * Entonces K0 suma 65535 a cada uno (y satura). */
static inline bool c1_rect_cubre(int w, int h, int y, int yz, int lx0, int lx1,
                                 float x0, float y0, float x1, float y1) {
    if (!(x1 > 0.0f) || !(x0 < (float)w) || !(y1 > 0.0f) || !(y0 < (float)h)) return false;
    if (x0 < 0.0f) x0 = 0.0f;
    if (x1 > (float)w) x1 = (float)w;
    if (y0 < 0.0f) y0 = 0.0f;
    if (y1 > (float)h) y1 = (float)h;
    int ix0 = (int)x0, iy0 = (int)y0, ix1 = (int)x1, iy1 = (int)y1;
    if ((float)ix1 < x1) ix1++;
    if ((float)iy1 < y1) iy1++;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix1 == ix0 + 1 && iy1 == iy0 + 1) return false;
    if (y < iy0 || yz > iy1 || lx0 < ix0 || lx1 > ix1) return false;
    /* En la primera fila y en la primera columna basta con que la parte cubierta, en float como en c1_rect_fila, sea 1. */
    if (!((float)(y + 1) - y0 >= 1.0f && (float)yz <= y1)) return false;
    return (float)(lx0 + 1) - x0 >= 1.0f && (float)lx1 <= x1;
}

/* ¿Llega el relleno o, que abarca las columnas [x0, x1], hasta donde llega en la superficie entera la parte viva de sus filas? */
static inline bool c1_llega(const bp_c1_lote *l, const c1_op *o, float x0, float x1) {
    return (o->vx0 >= 0.0f || x0 <= o->vx0) && (o->vx1 <= (float)l->w || x1 >= o->vx1);
}

/* Cuántos de los n primeros píxeles, al menos 1, tienen la cobertura y la máscara del primero. */
static inline int c1_iguales(const uint16_t *cov, const uint8_t *mask, int n) {
    int k = 1;
    for (; n - k >= 8; k += 8) { /* cada uno, igual que el de antes */
        uint64_t a[2], b[2], m, o;
        memcpy(a, cov + k, sizeof(a));
        memcpy(b, cov + k - 1, sizeof(b));
        memcpy(&m, mask + k, sizeof(m));
        memcpy(&o, mask + k - 1, sizeof(o));
        if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (m ^ o)) break;
    }
    while (k < n && cov[k] == cov[0] && mask[k] == mask[0]) k++;
    return k;
}

/* Los *cuantos rectángulos de o que tocan las filas [ya, yb) y las columnas [*xa, *xb) que abarcan. Así cada fila mira los de su
 * franja y no los del lote entero, que pueden ser miles. Devuelve sus índices, o NULL sin memoria: van todos. */
static const int *c1_rects_franja(const bp_c1_lote *l, c1_tmp *t, const c1_op *o, int ya, int yb, int *cuantos, int *xa, int *xb) {
    *cuantos = o->nrect;
    *xa = 0;
    *xb = l->w;
    const float *R = (const float *)(l->x.arena + o->o_rect);
    float a = (float)l->w, z = 0.0f;
    int n = 0;
    for (int i = 0; i < o->nrect; i++) {
        const float *q = R + (size_t)i * 4u;
        if (!(q[3] > (float)ya) || !(q[1] < (float)yb) || !(q[2] > 0.0f) || !(q[0] < (float)l->w)) continue;
        if (n == t->cap_sel) {
            const int nc = n ? n * 2 : 64;
            int *ns = (int *)realloc(t->sel, (size_t)nc * sizeof(int));
            if (!ns) return NULL;
            t->sel = ns;
            t->cap_sel = nc;
        }
        t->sel[n++] = i;
        if (q[0] < a) a = q[0];
        if (q[2] > z) z = q[2];
    }
    if (a < 0.0f) a = 0.0f;
    if (z > (float)l->w) z = (float)l->w;
    *xa = (int)a;
    *xb = (int)z;
    if ((float)*xb < z) ++*xb;
    *cuantos = n;
    return t->sel;
}

/* Los n rectángulos de sel (NULL: los n primeros), todos en las columnas [xa, xb), sobre la fila y. */
static void c1_fila_rects(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int y, const int *sel, int n, int xa, int xb) {
    const float *R0 = (const float *)(l->x.arena + o->o_rect);
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    if (o->rect_opaco) {
        for (int i = 0; i < n; i++) {
            const float *R = R0 + (size_t)(sel ? sel[i] : i) * 4u;
            if (c1_rect_cubre(l->w, l->h, y, y + 1, lx0, lx1, R[0], R[1], R[2], R[3]) &&
                (c1_llega(l, o, R[0], R[2]) || c1_todo_lleno(l, y, y + 1))) {
                c1_pendiente(l, y, o);
                return;
            }
        }
    }
    if (lx0 < xa) lx0 = xa;
    if (lx1 > xb) lx1 = xb;
    if (lx0 >= lx1) return;
    uint16_t *cov = t->cov;
    memset(cov, 0, (size_t)(lx1 - lx0) * sizeof(uint16_t));
    bool alguno = false;
    for (int i = 0; i < n; i++) {
        const float *R = R0 + (size_t)(sel ? sel[i] : i) * 4u;
        c1_rect_fila(cov, lx0, lx1, l->w, l->h, y, R[0], R[1], R[2], R[3]);
    }
    for (int px = lx0; px < lx1; px++) {
        if (cov[px - lx0]) { alguno = true; break; }
    }
    if (!alguno) return;
    c1_materializar_fila(l, y, o->seq);
    c1_cursor q = c1_llenos_fila(l, y);
    bool toca = false;
    /* bp_rect_batch_composite de K0 sobre la fila, con la máscara por el área viva del píxel. */
    const float inv65535 = 1.0f / 65535.0f;
    size_t row_off = (size_t)y * (size_t)l->w;
    float r = o->r, g = o->g, b = o->b, alpha = o->a;
    for (int px = lx0; px < lx1; px++) {
        size_t i = row_off + (size_t)px;
        uint16_t cv = cov[px - lx0];
        if (cv == 0u) continue;
        float c = BP_FIJOF_GCC((float)cv * inv65535);
        uint8_t cm = l->mask[i];
        if (cm == 0) continue;
        c *= BP_FIJOF_GCC(c1_lleno(l, y, px, &q) ? (float)cm * (1.0f / 255.0f) : c1_area_viva(l, y, px, &q));
        float sa = c * alpha;
        if (sa <= 0.0f) continue;
        toca = true;
        float *d = l->rgba + i * 4u;
        float da = d[3];
        if (sa >= 0.9999f) {
            /* y los que siguen con la misma cobertura y la misma máscara, si también están llenos */
            const int tope = px < q.fa ? px + 1 : q.fb < lx1 ? q.fb : lx1;
            const int fin = px + c1_iguales(cov + (px - lx0), l->mask + i, tope - px);
            const float rgba[4] = {r, g, b, 1.0f};
            for (; px < fin; px++, d += 4) memcpy(d, rgba, sizeof(rgba));
            px--;
        } else {
            float inv = 1.0f - sa;
            float oa = sa + da * inv;
            if (oa > 1e-7f) {
                float inv_oa = BP_FIJOF(1.0f / oa);
                d[0] = BP_SP23F(r, sa, d[0], da, inv) * inv_oa;
                d[1] = BP_SP23F(g, sa, d[1], da, inv) * inv_oa;
                d[2] = BP_SP23F(b, sa, d[2], da, inv) * inv_oa;
                d[3] = oa;
            }
        }
    }
    if (toca) c1_desunificar(l, y);
}

/* ---------------------------------------------------------------- franja */

static void c1_vivas(const bp_c1_lote *l, int b0, int b1, int *lo, int *hi) {
    int a = b0, z = b1;
    while (a < z && l->F[a].lx0 >= l->F[a].lx1) a++;
    while (z > a && l->F[z - 1].lx0 >= l->F[z - 1].lx1) z--;
    *lo = a;
    *hi = z;
}

#if defined(KRIPTA_KP2_CEB)
#include "dibujo/kripta_recortes_atajos.inc"
#endif

/* Relleno de ruta sobre las filas vivas [lo, hi) de la franja. */
static void c1_franja_barrido(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi) {
    if (o->vacio) return;
    int ya = lo > o->y0 ? lo : o->y0;
    int yb = hi < o->y1 ? hi : o->y1;
    if (ya >= yb) return;
    const bp_edge *edges = o->edges;
    int ne = o->ne;
    if (!c1_tmp_asegurar(t, ne + 1, l->w)) {
        /* Solo si a c1_ejecutar_x, que ya lo reserva, le faltó memoria: la franja se queda sin este relleno. */
        return;
    }
    int *act = t->act;
    int act_len = 0;
    /* KP2_CEB: se salta (búsqueda binaria) las aristas que acabaron antes de ya; el bucle de abajo las pasaría sin
     * añadirlas. */
    int next_e = kp2_primera(edges, ne, o->kp2_hmax, ya);
    while (next_e < ne && edges[next_e].ymin < (double)ya) {
        if (bp_edge_ymax(&edges[next_e]) > (double)ya) act[act_len++] = next_e;
        next_e++;
    }
    /* Caché: si las aristas activas no cambian, son verticales (dx_dy == 0, así que ex = x0 en
     * todas las subfilas) y cubren las cuatro subfilas de las dos filas, y left_w es igual, las
     * aportaciones de la fila son las mismas que las de la fila guardada. */
    bool cache = false, cambio = true;
    int c_n = 0, c_mn = 0, c_mx = 0;
    const int *c_lw = NULL;
    t->q_ok = false;
    c1_cortan A; /* 8 KB en la pila, que no se tocan si nadie pregunta */
    A.lo = ya;
    A.hi = yb;
    A.n = -1;
    A.pasos = 0;
    for (int y = ya; y < yb; y++) {
        while (next_e < ne && edges[next_e].ymin < (double)(y + 1)) {
            act[act_len++] = next_e;
            next_e++;
            cambio = true;
        }
        if (l->F[y].lx0 < l->F[y].lx1) {
            const int *lw_row = o->left_w ? &o->left_w[(size_t)y * 4u] : NULL;
            bool row_has_left = lw_row && (lw_row[0] | lw_row[1] | lw_row[2] | lw_row[3]);
            if (act_len > 0 || row_has_left) {
                bool plena = true;
                for (int i = 0; i < act_len && plena; i++) {
                    const bp_edge *e = &edges[act[i]];
                    if (!(e->dx_dy == 0.0f && e->ymin <= (double)y + 0.125 && bp_edge_ymax(e) > (double)y + 0.875)) plena = false;
                }
                bool igual_lw = (!lw_row && !c_lw) ||
                                (lw_row && c_lw && memcmp(lw_row, c_lw, 4u * sizeof(int)) == 0);
                int n, mn, mx;
                if (cache && plena && !cambio && igual_lw) {
                    n = c_n;
                    mn = c_mn;
                    mx = c_mx;
                } else {
                    n = c1_tramos(edges, act, act_len, lw_row, o->eo, y, l->w, t->xs, t->bp, t->E, &mn, &mx);
                    t->q_ok = false;
                    cache = plena;
                    cambio = false;
                    c_n = n;
                    c_mn = mn;
                    c_mx = mx;
                    c_lw = lw_row;
                }
                c1_fila_ruta(l, t, o, y, t->E, n, mn, mx, &A);
            }
        } else {
            cache = false;
        }
        int keep = 0;
        for (int i = 0; i < act_len; i++) {
            if (bp_edge_ymax(&edges[act[i]]) > (double)(y + 1)) act[keep++] = act[i];
        }
        if (keep != act_len) cambio = true;
        act_len = keep;
    }
}

/* Primera arista de la cadena c[0, n) que acaba después de ys (n si ninguna): las de una cadena van por y sin
 * solaparse. */
static inline int c1_cadena_en(const bp_edge *c, int n, double ys) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (bp_edge_ymax(&c[mid]) <= ys) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* x en la subfila ys de la arista de la cadena c[0, n) que la corta (*i avanza hasta ella, con ys creciente), con la
 * cuenta de c1_cortes; false si ninguna la corta. */
static inline bool c1_cadena_x(const bp_edge *c, int n, int *i, double ys, double *x) {
    while (*i < n && bp_edge_ymax(&c[*i]) <= ys) (*i)++;
    if (*i == n || !(c[*i].ymin <= ys)) return false;
    const bp_edge *e = &c[*i];
    *x = e->x0 + (ys - e->ymin) * e->dx_dy;
    return true;
}

/* m ? a : b por subfila, con dos subfilas en cada vector (m: 0 o -1). */
static inline c1_d2 c1_d2_sel(c1_l2 m, c1_d2 a, c1_d2 b) {
    return (c1_d2)((m & (c1_l2)a) | (~m & (c1_l2)b));
}

/* Fila viva y con la x de una cadena (x01: subfilas 0 y 1, x23: 2 y 3) y la de la otra (z01, z23) en cada subfila: el
 * tramo va de la menor a la mayor, en float, con los valores de c1_subfilas (0 si queda a la izquierda de 0, w si queda
 * a la derecha de w, vacío si no queda nada), y recorta la fila. false (sin tocar la fila) si en alguna subfila no es
 * una menor que otra. */
static inline bool c1_fila_par(bp_c1_lote *l, int y, c1_d2 x01, c1_d2 x23, c1_d2 z01, c1_d2 z23, bool *cambio) {
    c1_l2 m01 = x01 < z01, m23 = x23 < z23;
    c1_d2 a01 = c1_d2_sel(m01, x01, z01), b01 = c1_d2_sel(m01, z01, x01);
    c1_d2 a23 = c1_d2_sel(m23, x23, z23), b23 = c1_d2_sel(m23, z23, x23);
    c1_l2 orden = (a01 < b01) & (a23 < b23);
    if (!(orden[0] & orden[1])) return false;
    const c1_v4 cero = c1_v4_todo(0.0f), vw = c1_v4_todo((float)l->w), vac = c1_v4_todo(C1_VACIO);
    c1_v4 fa = {(float)a01[0], (float)a01[1], (float)a23[0], (float)a23[1]};
    c1_v4 fb = {(float)b01[0], (float)b01[1], (float)b23[0], (float)b23[1]};
    /* Comparar ya en float da lo mismo que en double: el redondeo es monótono y 0 y w son exactos. */
    fa = c1_v4_sel(fa <= cero, cero, fa);
    fb = c1_v4_sel(fb < vw, fb, vw);
    c1_m4 v = fb > fa;
    *cambio |= c1_fila_recorte(l, y, c1_v4_sel(v, fa, vac), c1_v4_sel(v, fb, -vac));
    return true;
}

/* Primera fila desde y en que la arista e ya no corta las cuatro subfilas (la última, y + 0.875, queda en ymax o
 * más allá); e corta la primera subfila de y. */
static inline int c1_fin_arista(const bp_edge *e) {
    return (int)ceil((double)bp_edge_ymax(e) - 0.875);
}

/* Filas [y, yz) con la arista u de una cadena y la d de la otra cortando sus cuatro subfilas, sin winding a la
 * izquierda: las x salen como en c1_cadena_x (la misma cuenta, dos subfilas a la vez) y la fila en que cada subfila viva
 * queda dentro del tramo no cambia (en double: el float de la x menor no pasa de xl ni el de la mayor baja de xr), sin
 * más cuentas. Devuelve la primera fila que c1_fila_par no puede hacer (yz si ninguna). */
static int c1_filas_par(bp_c1_lote *l, const bp_edge *u, const bp_edge *d, int y, int yz, bool *cambio) {
    const c1_d2 o01 = {0.125, 0.375}, o23 = {0.625, 0.875};
    const double um = u->ymin, ux = u->x0, ud = u->dx_dy, dm = d->ymin, dx = d->x0, dd = d->dx_dy;
    for (; y < yz; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        double yd = (double)y;
        c1_d2 s01 = yd + o01, s23 = yd + o23;
        c1_d2 u01 = ux + (s01 - um) * ud, u23 = ux + (s23 - um) * ud;
        c1_d2 d01 = dx + (s01 - dm) * dd, d23 = dx + (s23 - dm) * dd;
        c1_l2 m01 = u01 < d01, m23 = u23 < d23;
        c1_d2 a01 = c1_d2_sel(m01, u01, d01), b01 = c1_d2_sel(m01, d01, u01);
        c1_d2 a23 = c1_d2_sel(m23, u23, d23), b23 = c1_d2_sel(m23, d23, u23);
        c1_d2 l01 = {f->xl[0], f->xl[1]}, l23 = {f->xl[2], f->xl[3]};
        c1_d2 r01 = {f->xr[0], f->xr[1]}, r23 = {f->xr[2], f->xr[3]};
        c1_l2 ok = (a01 < b01) & (a01 <= l01) & (b01 >= r01) & (a23 < b23) & (a23 <= l23) & (b23 >= r23);
        if (ok[0] & ok[1]) continue;
        if (!c1_fila_par(l, y, u01, u23, d01, d23, cambio)) return y;
    }
    return yz;
}

/* Aristas de la cadena c[0, n) (índices desde base) en la lista activa del barrido en la fila y: ymin < y + 1 y, o
 * no acabadas en y, o empezadas en la fila. Son seguidas: las dos condiciones crecen a lo largo de la cadena. */
static int c1_cadena_fila(const bp_edge *c, int n, int base, int y, int *act, int na) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (bp_edge_ymax(&c[mid]) > (double)y || c[mid].ymin >= (double)y) hi = mid;
        else lo = mid + 1;
    }
    for (int i = lo; i < n && c[i].ymin < (double)(y + 1); i++) act[na++] = base + i;
    return na;
}

/* Recorte de un solo tramo sobre las filas vivas [lo, hi) de la franja, con sus dos cadenas (c1_cadenas). Una
 * subfila corta a lo sumo una arista de cada una, así que lo normal es que cada subfila corte una de cada y su tramo
 * salga de las dos x (c1_fila_par, los valores de c1_subfilas); las filas seguidas con las mismas dos aristas van de
 * una vez (c1_filas_par). Si no (extremos de la figura, winding a la izquierda, x iguales), la fila va como en el
 * barrido general: sin aristas en la lista activa ni winding a la izquierda muere entera, y si no, c1_subfilas. Con
 * probar, antes se mira si la franja entera queda igual (kp2_franja_igual); quien llama lo pide cuando el recorte
 * anterior no cambió la franja, que es cuando suele acertar. false si ninguna fila ha cambiado. */
static bool c1_franja_recorte(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi, bool probar) {
    if (o->vacio) {
        for (int y = lo; y < hi; y++) c1_matar_fila(l, y);
        return true;
    }
    int ya = lo > o->y0 ? lo : o->y0;
    int yb = hi < o->y1 ? hi : o->y1;
    bool cambio = ya > lo || yb < hi || ya >= yb;
    for (int y = lo; y < hi && y < o->y0; y++) c1_matar_fila(l, y);
    for (int y = (o->y1 > lo ? o->y1 : lo); y < hi; y++) c1_matar_fila(l, y);
    if (ya >= yb) return cambio;
    if (!c1_tmp_asegurar(t, o->ne + 1, l->w)) return cambio;   /* como en c1_franja_barrido */
    const bp_edge *U = o->edges, *D = o->nu > 0 ? U + o->nu : U; /* sin aristas, U es NULL */
    int nu = o->nu, nd = o->ne - o->nu;
    int iu = c1_cadena_en(U, nu, (double)ya + c1_sub[0]);
    int id = c1_cadena_en(D, nd, (double)ya + c1_sub[0]);
    /* KP2_CEB: franja sin cambios (las dos cadenas dejan todo lo vivo dentro). */
    if (probar && kp2_franja_igual(l, o, U, nu, iu, D, nd, id, ya, yb)) return cambio;
    for (int y = ya; y < yb; y++) {
        if (l->F[y].lx0 >= l->F[y].lx1) continue;
        const int *lw_row = o->left_w ? &o->left_w[(size_t)y * 4u] : NULL;
        bool row_has_left = lw_row && (lw_row[0] | lw_row[1] | lw_row[2] | lw_row[3]);
        float cl[4], cr[4];
        if (!row_has_left) {
            /* Una arista de cada cadena en cada subfila: el tramo va de la x menor a la mayor. Si las mismas dos
             * cortan las cuatro subfilas de varias filas seguidas, van todas de una vez. */
            double ys0 = (double)y + c1_sub[0], ys3 = (double)y + c1_sub[3];
            while (iu < nu && bp_edge_ymax(&U[iu]) <= ys0) iu++;
            while (id < nd && bp_edge_ymax(&D[id]) <= ys0) id++;
            if (iu < nu && id < nd && U[iu].ymin <= ys0 && ys3 < bp_edge_ymax(&U[iu]) && D[id].ymin <= ys0 &&
                ys3 < bp_edge_ymax(&D[id])) {
                int yz = c1_fin_arista(&U[iu]), zd = c1_fin_arista(&D[id]);
                if (zd < yz) yz = zd;
                if (yz > yb) yz = yb;
                if (o->left_w) yz = y + 1;
                int yf = c1_filas_par(l, &U[iu], &D[id], y, yz, &cambio);
                if (yf == yz) {
                    y = yz - 1;
                    continue;
                }
                y = yf;
            } else {
                double xu[4], xd[4];
                bool dos = true;
                for (int k = 0; k < 4 && dos; k++) {
                    double ys = (double)y + c1_sub[k];
                    dos = c1_cadena_x(U, nu, &iu, ys, &xu[k]) && c1_cadena_x(D, nd, &id, ys, &xd[k]);
                }
                if (dos && c1_fila_par(l, y, (c1_d2){xu[0], xu[1]}, (c1_d2){xu[2], xu[3]}, (c1_d2){xd[0], xd[1]},
                                       (c1_d2){xd[2], xd[3]}, &cambio)) {
                    continue;
                }
            }
        }
        int act_len = c1_cadena_fila(D, nd, nu, y, t->act, c1_cadena_fila(U, nu, 0, y, t->act, 0));
        if (act_len == 0 && !row_has_left) {
            c1_matar_fila(l, y);
            cambio = true;
        } else {
            c1_subfilas(o->edges, t->act, act_len, lw_row, o->eo, y, l->w, t->xs, t->bp, cl, cr);
            cambio |= c1_fila_recorte(l, y, c1_v4_de(cl), c1_v4_de(cr));
        }
    }
    return cambio;
}

/* ¿Cubre alguno de los rectángulos opacos R de o por completo los píxeles [bx0, bx1) de las filas [lo, hi)? filas: ya tienen su recorte. */
static bool c1_rects_cubren(const bp_c1_lote *l, const c1_op *o, const float *R, int lo, int hi, int bx0, int bx1, bool filas) {
    if (!o->rect_opaco) return false;
    for (int i = 0; i < o->nrect; i++) {
        if (c1_rect_cubre(l->w, l->h, lo, hi, bx0, bx1, R[i * 4], R[i * 4 + 1], R[i * 4 + 2], R[i * 4 + 3]) &&
            (c1_llega(l, o, R[i * 4], R[i * 4 + 2]) || (filas && c1_todo_lleno(l, lo, hi)))) return true;
    }
    return false;
}

/* Columnas [*bx0, *bx1) que abarcan los vanos vivos de las filas [lo, hi). */
static void c1_caja(const bp_c1_lote *l, int lo, int hi, int *bx0, int *bx1) {
    int a = l->w, z = 0;
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        if (f->lx0 < a) a = f->lx0;
        if (f->lx1 > z) z = f->lx1;
    }
    *bx0 = a;
    *bx1 = z;
}

/* ¿Sobrescribe el relleno de ruta toda la caja [lo, hi) x [bx0, bx1)? Solo cuando las aristas activas
 * son las mismas en todas sus filas, verticales y cubren las cuatro subfilas, y left_w es igual en
 * todas: entonces las aportaciones de cada fila son las de la fila lo (como la caché de filas). */
static bool c1_ruta_caja(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi, int bx0, int bx1) {
    if (o->vacio || o->bm != BP_BM_NORMAL || lo < o->y0 || hi > o->y1 || bx0 >= bx1) return false;
    const bp_edge *edges = o->edges;
    int ne = o->ne;
    if (!c1_tmp_asegurar(t, ne + 1, l->w)) return false;
    int *act = t->act;
    int act_len = 0, next_e = 0;
    while (next_e < ne && edges[next_e].ymin < (double)lo) {
        if (bp_edge_ymax(&edges[next_e]) > (double)lo) act[act_len++] = next_e;
        next_e++;
    }
    while (next_e < ne && edges[next_e].ymin < (double)(lo + 1)) act[act_len++] = next_e++;
    if (next_e < ne && edges[next_e].ymin < (double)hi) return false;
    for (int i = 0; i < act_len; i++) {
        const bp_edge *e = &edges[act[i]];
        if (!(e->dx_dy == 0.0f && e->ymin <= (double)lo + 0.125 &&
              bp_edge_ymax(e) > (double)(hi - 1) + 0.875)) return false;
    }
    const int *lw_lo = o->left_w ? &o->left_w[(size_t)lo * 4u] : NULL;
    if (lw_lo) {
        for (int y = lo + 1; y < hi; y++) {
            if (memcmp(&o->left_w[(size_t)y * 4u], lw_lo, 4u * sizeof(int)) != 0) return false;
        }
    }
    bool row_has_left = lw_lo && (lw_lo[0] | lw_lo[1] | lw_lo[2] | lw_lo[3]);
    if (act_len == 0 && !row_has_left) return false;
    int mn, mx;
    int n = c1_tramos(edges, act, act_len, lw_lo, o->eo, lo, l->w, t->xs, t->bp, t->E, &mn, &mx);
    if (n == 0) return false;
    int ns = c1_segmentos(t->E, n, bx0, bx1, t->bp, t->S);
    for (int i = 0; i < ns; i++) {
        if (!c1_sobrescribe(o, t->S[i].suma)) return false;
    }
    return true;
}

#include "dibujo/kripta_recortes_circulo.inc"
#include "dibujo/kripta_recortes_varios.inc"

/* La ruta guardada de o (en la tanda t). */
static void c1_ruta_de(const c1_tanda *t, const c1_op *o, bp_path *p) {
    memset(p, 0, sizeof(*p));
    if (o->npts == 0) return; /* la arena puede no existir todavía */
    p->pts = (bp_pt *)(t->arena + o->o_pts);
    p->pt_len = p->pt_cap = o->npts;
    p->subs = (bp_subpath *)(t->arena + o->o_subs);
    p->sub_len = p->sub_cap = o->nsubs;
}

#include "dibujo/kripta_recortes_pisos.inc"

static void c1_tarea_franja(bp_c1_lote *l, int part, int bi) {
    bi += l->b0;
    int b0 = bi * l->bh;
    int b1 = b0 + l->bh;
    if (b1 > l->h) b1 = l->h;
    if (b0 >= b1) return;
    c1_tmp *t = &l->tmp[part];
    if (!l->filas_listas) {
        /* Primera tanda del lote: los vanos vivos de cada fila, desde la máscara (fuera de la caja, 0). */
        for (int y = b0; y < b1; y++) {
            const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
            int a = l->caja[0], z = l->caja[2];
            if (y < l->caja[1] || y >= l->caja[3]) z = a;
            while (a < z && !m[a]) a++;
            while (z > a && !m[z - 1]) z--;
            c1_fila *f = &l->F[y];
            c1_fila_vacia(f);
            if (a < z) {
                f->lx0 = a;
                f->lx1 = z;
                for (int k = 0; k < 4; k++) {
                    f->xl[k] = (float)a;
                    f->xr[k] = (float)z;
                }
            }
            f->pseq = 0;
            f->mseq = 0;
            f->uni = false;
        }
        l->B[bi].bseq = 0;
        l->B[bi].uni = false;
    }
    int lo, hi, bx0 = 0, bx1 = 0;
    bool caja = false, probar = true;
    c1_banda *bd = &l->B[bi];
    float viva[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int pagina = -1; /* último relleno de la página entera sin apuntar aún en la franja */
    c1_sueltos X[KRIPTA_C1_FILAS];
    bool debe = false; /* hay filas con píxeles sueltos en X, que se saldan antes de volver a tocar las filas */
    c1_vivas(l, b0, b1, &lo, &hi);
    c1_caja_viva(l, lo, hi, viva);
    c1_ritmo ritmo = {0, 0};
    for (int k = l->xk0; k < l->xk1 && lo < hi; k++) {
        const c1_breve *br = &l->x.br[k];
        if (k % 8 == 0 && br->piso && !debe && c1_pisos_conviene(&ritmo, br, viva)) {
            /* Con sueltos por saldar no: el relleno que sigue pendiente al saldarlos decide su color. */
            const int ops = c1_pisos_saltar(l, k, lo, hi, viva, bd->uni, &pagina);
            c1_pisos_apuntar(&ritmo, ops > 0);
            if (ops > 0) {
                k += ops - 1;
                continue;
            }
        }
        if (br->clase == C1_BR_DENTRO && c1_breve_contiene(br, viva)) continue;
        if (__builtin_expect(debe, 0) && !(br->clase == C1_BR_PAGINA && bd->uni)) {
            if (pagina >= 0) c1_banda_pendiente(bd, &l->x.ops[pagina]);
            c1_franja_saldar(l, X, lo, hi);
            debe = false;
        }
        if (br->circulo) {
            if (c1_franja_circulos(l, &k, bd->uni ? &pagina : NULL, viva, lo, hi)) {
                c1_vivas(l, lo, hi, &lo, &hi);
                c1_caja_viva(l, lo, hi, viva);
                caja = false;
            }
            continue;
        }
        if (br->clase == C1_BR_PAGINA && bd->uni) {
            pagina = k;
            continue;
        }
        if (pagina >= 0) c1_banda_pendiente(bd, &l->x.ops[pagina]);
        pagina = -1;
        const c1_op *o = &l->x.ops[k];
        if (o->tipo == C1_RECORTE) {
            bool cambio = o->un_tramo ? c1_franja_recorte(l, t, o, lo, hi, probar) 
                                      : BP_X86_FN(c1_franja_varios)(l, t, o, lo, hi, X, &debe, viva);
            probar = !cambio;
            if (cambio) {
                c1_vivas(l, lo, hi, &lo, &hi);
                c1_caja_viva(l, lo, hi, viva);
                caja = false;
            }
            continue;
        }
        bool toda = br->clase == C1_BR_PAGINA;
        if (!toda && (o->vacio || o->y1 <= lo || o->y0 >= hi)) continue;
        const float *R = (const float *)(l->x.arena + o->o_rect);
        /* Un rectángulo que cubre las filas [lo, hi) enteras cubre su caja viva: no hace falta calcularla. */
        toda = toda || (o->tipo == C1_RECTS && c1_rects_cubren(l, o, R, lo, hi, 0, l->w, true));
        if (!toda && (o->tipo != C1_RECTS || o->rect_opaco)) {
            if (!caja) {
                c1_caja(l, lo, hi, &bx0, &bx1);
                caja = true;
            }
            if (o->tipo == C1_RECTS) {
                toda = c1_rects_cubren(l, o, R, lo, hi, bx0, bx1, true);
            } else if (c1_ruta_caja(l, t, o, lo, hi, bx0, bx1)) {
                c1_cortan A;
                A.lo = lo;
                A.hi = hi;
                A.n = -1;
                A.pasos = 0;
                toda = c1_ruta_tapa(l, o, lo, hi, &A);
            }
        }
        if (toda) {
            /* K0 sobrescribe con el mismo color todos los píxeles vivos de la franja: queda pendiente en la
             * franja, con sus filas vivas uniformes. */
            if (!bd->uni) {
                const float rgb[3] = {o->r, o->g, o->b};
                for (int y = lo; y < hi; y++) {
                    if (!l->F[y].uni && l->F[y].lx0 < l->F[y].lx1) c1_unificar(l, y, rgb, o->seq);
                }
                bd->uni = true;
            }
            c1_banda_pendiente(bd, o);
            continue;
        }
        if (o->tipo == C1_RECTS) {
            int ya = lo > o->y0 ? lo : o->y0;
            int yb = hi < o->y1 ? hi : o->y1;
            const bool hay = c1_tmp_asegurar(t, 0, l->w); /* si no, como en c1_franja_barrido */
            int n = 0, xa = 0, xb = 0;
            const int *sel = hay ? c1_rects_franja(l, t, o, ya, yb, &n, &xa, &xb) : NULL;
            for (int y = ya; n > 0 && y < yb; y++) {
                if (l->F[y].lx0 < l->F[y].lx1) c1_fila_rects(l, t, o, y, sel, n, xa, xb);
            }
        } else {
            c1_franja_barrido(l, t, o, lo, hi);
        }
    }
    if (pagina >= 0) c1_banda_pendiente(bd, &l->x.ops[pagina]);
    if (debe) c1_franja_saldar(l, X, lo, hi);
}
BP_X86_VERSION(void, c1_tarea_franja, (bp_c1_lote *l, int part, int k), (l, part, k))

static void c1_tarea_cerrar(bp_c1_lote *l, int part, int bi) {
    (void)part;
    int b0 = (l->b0 + bi) * l->bh;
    int b1 = b0 + l->bh;
    if (b1 > l->h) b1 = l->h;
    for (int y = b0; y < b1; y++) c1_cerrar_fila(l, y, l->seq_cierre);
}
BP_X86_VERSION(void, c1_tarea_cerrar, (bp_c1_lote *l, int part, int k), (l, part, k))

/* Caja de lo vivo con las filas cerradas: fuera del vano de cada fila la máscara es 0. */
static void c1_caja_filas(bp_c1_lote *l) {
    int y0 = l->b0 * l->bh, y1 = (l->b0 + l->nb) * l->bh;
    if (y1 > l->h) y1 = l->h;
    while (y0 < y1 && l->F[y0].lx0 >= l->F[y0].lx1) y0++;
    while (y1 > y0 && l->F[y1 - 1].lx0 >= l->F[y1 - 1].lx1) y1--;
    int x0, x1;
    c1_caja(l, y0, y1, &x0, &x1);
    if (y0 >= y1) x0 = x1 = 0;
    l->caja[0] = x0;
    l->caja[1] = y0;
    l->caja[2] = x1;
    l->caja[3] = y1;
}

/* Con las filas sin preparar y la caja vacía no queda nada vivo: ningún recorte ni relleno cambia la máscara ni la
 * superficie. */
static bool c1_nada_vivo(const bp_c1_lote *l) {
    return !l->filas_listas && (l->caja[0] >= l->caja[2] || l->caja[1] >= l->caja[3]);
}

/* Recorte o con K0 sobre la máscara, con las filas sin preparar: por bp_rast_clip_caja si aplica (los mismos bytes
 * que bp_rast_clip_path, solo en la caja de lo vivo, que se estrecha). */
static void c1_recorte_k0(bp_c1_lote *l, const c1_tanda *t, const c1_op *o) {
    bp_path p;
    c1_ruta_de(t, o, &p);
    if (bp_rast_clip_caja(&p, o->ctm, o->eo, l->mask, l->w, l->h, l->caja, true) < 0) {
        bp_rast_clip_filas(&p, o->ctm, o->eo, l->mask, l->w, l->h, l->caja[1], l->caja[3], l->nt);
    }
}

/* ¿Deja la ruta (ya aplanada) un solo tramo en cada horizontal? Basta con un subpath cuyas aristas, con la y de
 * dispositivo de build_clipped_edges (misma cuenta, mismo umbral de arista horizontal), cambian de sentido a lo
 * sumo dos veces en la vuelta: una horizontal corta entonces a lo sumo una arista de subida y una de bajada, y
 * entre las dos el winding es 1 o -1 (dentro con las dos reglas). */
static bool c1_un_tramo(const bp_path *path, bp_mat ctm) {
    if (path->sub_len == 0) return true;
    if (path->sub_len != 1) return false;
    int cnt = BP_SUB_COUNT(&path->subs[0]);
    if (cnt < 2) return true;
    const bp_pt *p = path->pts + path->subs[0].start;
    double y0 = ctm.b * p[0].x + ctm.d * p[0].y + ctm.f, ya = y0;
    int primero = 0, dir = 0, cambios = 0;
    for (int i = 0; i < cnt; i++) {
        double yb = i + 1 == cnt ? y0 : ctm.b * p[i + 1].x + ctm.d * p[i + 1].y + ctm.f;
        if (!isfinite(yb)) return false;
        if (fabs(ya - yb) >= 1e-12) {
            int d = ya < yb ? 1 : -1;
            if (dir == 0) primero = d;
            else if (d != dir) cambios++;
            dir = d;
        }
        ya = yb;
    }
    if (dir != primero) cambios++;
    return cambios <= 2;
}

/* Recorte de un solo tramo: sus aristas, que build_clipped_edges_band deja en el orden del trayecto, pasan a ser
 * las de subida por ymin y detrás las de bajada por ymin (*nu de subida). true si cada grupo es una cadena: en el
 * orden del trayecto (las de bajada al revés) sube con a lo sumo un salto de vuelta y sus aristas no se solapan en y,
 * así que cada subfila corta a lo sumo una de cada grupo. Si no (solo por redondeo frente a c1_un_tramo), false y
 * las aristas quedan revueltas. */
static bool c1_cadenas(bp_edge *e, int n, int *nu) {
    if (n <= 0) { /* sin aristas e puede ser NULL, que memcpy no admite ni con 0 bytes */
        *nu = 0;
        return true;
    }
    bp_edge pila[512];
    bp_edge *tmp = n <= 512 ? pila : (bp_edge *)malloc((size_t)n * sizeof(bp_edge));
    if (!tmp) return false;
    int u = 0, d = n;
    for (int i = 0; i < n; i++) {
        if (bp_edge_dir(&e[i]) > 0) tmp[u++] = e[i];
    }
    for (int i = 0; i < n; i++) {
        if (bp_edge_dir(&e[i]) < 0) tmp[--d] = e[i];
    }
    bool ok = true;
    const int ini[3] = {0, u, n};
    for (int g = 0; g < 2 && ok; g++) {
        int s = ini[g], t = ini[g + 1], salto = s;
        for (int i = s + 1; i < t && ok; i++) {
            if (tmp[i].ymin < tmp[i - 1].ymin) {
                ok = salto == s;
                salto = i;
            }
        }
        memcpy(e + s, tmp + salto, (size_t)(t - salto) * sizeof(bp_edge));
        memcpy(e + s + (t - salto), tmp + s, (size_t)(salto - s) * sizeof(bp_edge));
        for (int i = s + 1; i < t && ok; i++) ok = bp_edge_ymax(&e[i - 1]) <= e[i].ymin;
    }
    if (tmp != pila) free(tmp);
    *nu = u;
    return ok;
}

/* Fase A: aristas de K0 (build_clipped_edges, como bp_rast_clip_path y como la ruta estándar de
 * bp_rast_fill_path con una sola banda) y filas de los rectángulos. */
static void c1_tarea_aristas(bp_c1_lote *l, int part, int k) {
    (void)part;
    if (k % C1_PISO_BLOQUE == 0) c1_pisos_hacer(l, l->a, k);
    c1_op *o = &l->a->ops[k];
    c1_breve *br = &l->a->br[k];
    br->clase = C1_BR_OTRA;
    br->circulo = o->circulo;
    if (o->circulo) {
        o->un_tramo = true;
        c1_breve_elipse(br, l, o->cx, o->cy, o->radio, o->radio);
        return;
    }
    if (o->tipo == C1_RECTS) {
        const float *R = (const float *)(l->a->arena + o->o_rect);
        int y0 = l->h, y1 = 0;
        if (c1_rects_cubren(l, o, R, 0, l->h, 0, l->w, false)) br->clase = C1_BR_PAGINA;
        for (int i = 0; i < o->nrect; i++) {
            float x0 = R[i * 4], fy0 = R[i * 4 + 1], x1 = R[i * 4 + 2], fy1 = R[i * 4 + 3];
            if (!(x1 > 0.0f) || !(x0 < (float)l->w) || !(fy1 > 0.0f) || !(fy0 < (float)l->h)) continue;
            if (fy0 < 0.0f) fy0 = 0.0f;
            if (fy1 > (float)l->h) fy1 = (float)l->h;
            int iy0 = (int)fy0;
            int iy1 = (int)fy1;
            if ((float)iy1 < fy1) iy1++;
            if (iy1 > l->h) iy1 = l->h;
            if (iy0 < y0) y0 = iy0;
            if (iy1 > y1) y1 = iy1;
        }
        o->y0 = y0;
        o->y1 = y1;
        return;
    }
    o->un_tramo = true;
    if (o->nsubs == 0) {
        o->vacio = true;
        return;
    }
    bp_path p;
    c1_ruta_de(l->a, o, &p);
    if (o->tipo == C1_RUTA && c1_ruta_pagina(l, o, &p)) {
        br->clase = C1_BR_PAGINA; /* no se le hacen aristas */
        return;
    }
    bool recorte = o->tipo == C1_RECORTE;
    bool cadenas = recorte && !o->varios && c1_un_tramo(&p, o->ctm);
    if (recorte && !cadenas) {
        o->un_tramo = false;
        o->k0 = bp_path_caro(&p, o->ctm, l->h); /* kr_recortar, que hace las suyas */
        if (o->k0) return;
    }
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges_band(&p, o->ctm, l->w, l->h, 0, l->h, &ne, &y0, &y1, &left_w, cadenas ? ARISTAS_TRAYECTO : ARISTAS_FILAS);
    if ((!edges && !left_w) || y0 >= y1) {
        free(edges);
        free(left_w);
        o->vacio = o->un_tramo = true;
        return;
    }
    if (cadenas) {
        o->un_tramo = c1_cadenas(edges, ne, &o->nu);
        o->k0 = !o->un_tramo; /* las aristas han quedado revueltas */
        if (o->un_tramo) c1_breve_poligono(br, l, &p, o->ctm);
    } else {
        o->kp2_hmax = kp2_hmax(edges, ne);
    }
    o->edges = edges;
    o->left_w = left_w;
    o->ne = ne;
    o->y0 = y0;
    o->y1 = y1;
    if (o->mira && o->npts >= C1_MIRA_MUCHOS) {
        c1_cortan A;
        A.pasos = 0;
        c1_mira_entera(l, l->a, o, &A);
    }
}
BP_X86_VERSION(void, c1_tarea_aristas, (bp_c1_lote *l, int part, int k), (l, part, k))
static void c1_aristas(bp_c1_lote *l, int part, int k) { BP_X86_FN(c1_tarea_aristas)(l, part, k); }

/* crear: si aún no hay grupo, se crea (solo con trabajo suficiente, en esta tanda o en todas las aperturas del lote:
 * crear los hilos cuesta más que ejecutar en serie un lote de pocas operaciones, pero cada apertura y cada cierre
 * recorren la página entera). */
#define C1_MIN_GRUPO 32
/* Al vaciar el lote, cerrar las filas de tan pocas franjas cuesta menos que despertar al grupo. */
#define C1_FRANJAS_SERIE 4
static void c1_preparar_grupo(bp_c1_lote *l, bool crear) {
    if (!l->grupo_ok && crear && l->nt >= 2) {
        l->np = l->nt > C1_MAX_PART ? C1_MAX_PART : l->nt;
        c1_grupo_crear(l);
    }
    if (!l->grupo_ok) l->np = 1;
    l->en_v4 = false;
}

/* Sin grupo propio, para pintar unos coste píxeles: con pocos, este hilo solo. */
#define C1_PX_POR_HILO 262144.0
static void c1_sin_grupo(bp_c1_lote *l, double coste) {
    if (l->grupo_ok || l->nt < 2 || !(coste >= 2.0 * C1_PX_POR_HILO)) return;
    const int tope = l->nt > C1_MAX_PART ? C1_MAX_PART : l->nt;
    l->np = coste >= tope * C1_PX_POR_HILO ? tope : (int)(coste / C1_PX_POR_HILO);
    l->en_v4 = true;
}

/* Libera las aristas de la tanda t y la deja vacía. */
static void c1_tanda_liberar(c1_tanda *t) {
    for (int k = 0; k < t->nops; k++) {
        free(t->ops[k].edges);
        free(t->ops[k].left_w);
    }
    t->nops = 0;
    t->aristas = false;
}

/* Tanda siguiente con la fase A por hacer, si ya está guardada (NULL si no). */
static c1_tanda *c1_siguiente(bp_c1_lote *l) {
    if (!l->coord_ok) return NULL;
    pthread_mutex_lock(&l->mu);
    c1_tanda *y = l->hay_y && !l->y.aristas ? &l->y : NULL;
    pthread_mutex_unlock(&l->mu);
    return y;
}

/* ¿Es el recorte q la figura del recorte f en otro sitio o girada? La misma figura en el mismo sitio no lo es: así la repiten las
 * piezas de un dibujo. */
static bool c1_repite_figura(const c1_tanda *t, const c1_op *f, const c1_op *q) {
    if (q->tipo != C1_RECORTE || q->redondo != f->redondo) return false;
    if (f->redondo) return q->cx != f->cx || q->cy != f->cy || q->radio != f->radio;
    return q->nsubs == f->nsubs && q->npts == f->npts &&
           memcmp(t->arena + q->o_pts, t->arena + f->o_pts, (size_t)f->npts * sizeof(bp_pt)) != 0;
}

/* ¿Abre la tanda t una serie de recortes: el primero del lote, un relleno opaco de la página entera y, detrás, C1_SERIE
 * recortes más que repiten su figura? El borde del primero es entonces el de fuera de la serie, y se dibuja con su área, como los
 * de dentro. Los demás siguen como siempre: el de varios tramos en binario, que es lo que hace que casen sin junta las piezas
 * contiguas de un dibujo, cada una con su recorte (y a veces, dentro, un degradado hecho con otros: franjas, círculos), y el
 * círculo con las aristas de su ruta, como el relleno de la misma ruta. La página es la del documento y no la superficie: así una
 * tesela decide lo mismo que la página entera. Las cajas pueden venir redondeadas a 1/16 px o no, según lo que se salgan
 * (bp_rect_batch_push): se comparan en esa rejilla. */
enum { C1_SERIE = 8 };
#define C1_DIECISEISAVO(v) floor((double)(v) * 16.0 + 0.5)
static bool c1_abre_serie(const bp_c1_lote *l, const c1_tanda *t) {
    if (l->filas_listas || t->nops < 2 + C1_SERIE || t->ops[0].tipo != C1_RECORTE) return false;
    const c1_op *o = &t->ops[1];
    const double *g = l->pagina;
    if (!(g[0] < g[2] && g[1] < g[3])) return false;
    const double m = 1e-3 + 2.5e-7 * (fabs(g[0]) + fabs(g[1]) + fabs(g[2]) + fabs(g[3])); /* el redondeo a float */
    bool pagina = false;
    if (o->tipo == C1_RECTS && o->rect_opaco) {
        const float *R = (const float *)(t->arena + o->o_rect);
        for (int i = 0; i < o->nrect && !pagina; i++, R += 4) {
            pagina = C1_DIECISEISAVO(R[0]) <= C1_DIECISEISAVO(g[0] + m) && C1_DIECISEISAVO(R[1]) <= C1_DIECISEISAVO(g[1] + m) &&
                     C1_DIECISEISAVO(R[2]) >= C1_DIECISEISAVO(g[2] - m) && C1_DIECISEISAVO(R[3]) >= C1_DIECISEISAVO(g[3] - m);
        }
    } else if (o->tipo == C1_RUTA) {
        bp_path p;
        c1_ruta_de(t, o, &p);
        pagina = c1_ruta_cubre(o, &p, g, m);
    }
    int n = 0;
    for (int k = 2; pagina && k < t->nops && n < C1_SERIE; k++) n += c1_repite_figura(t, &t->ops[0], &t->ops[k]);
    return n == C1_SERIE;
}

/* Ejecuta la tanda x (fases A y B) con el grupo; part 0 es quien llama. La fase A de la siguiente, si ya está
 * guardada, va con la primera fase B. */
static void c1_ejecutar_x(bp_c1_lote *l, bool grupo) {
    c1_tanda *x = &l->x;
    if (c1_nada_vivo(l)) {
        c1_tanda_liberar(x);
        return;
    }
    if (x->nops == 1 && x->ops[0].tipo == C1_RECORTE && !l->filas_listas) {
        /* Un recorte solo, con las filas sin preparar: C1 daría la máscara de K0 (área >= 0,5 de un solo recorte
         * es su regla) después de preparar todas las filas; K0 la da sin ese coste. */
        c1_recorte_k0(l, x, &x->ops[0]);
        if (l->fija) {
            l->fija->estado = BP_FIJA_HECHA;
            memcpy(l->fija->caja, l->caja, sizeof(l->caja));
            l->fija = NULL;
        }
        c1_tanda_liberar(x);
        return;
    }
    if (l->fija) { /* con más de una operación ya es NULL: quien llama puede estar leyéndolo */
        l->fija->estado = BP_FIJA_ROTA;
        l->fija = NULL;
    }
    for (int i = 0; i < l->np; i++) {
        if (!c1_tmp_asegurar(&l->tmp[i], 256, l->w)) {
            /* Sin memoria para el trabajo por fila de este participante: siguen los anteriores, y siempre quien llama. */
            l->np = i > 0 ? i : 1;
            break;
        }
    }
    const bool serie = c1_abre_serie(l, x);
    if (serie && !x->aristas && x->ops[0].redondo) x->ops[0].circulo = true; /* la ruta aplanada se mete hasta 0,06 px por dentro */
    if (!x->aristas) {
        c1_correr(l, NULL, 0, x, grupo && x->nops >= 8);
        x->aristas = true;
    }
    for (int k = 0; k < x->nops; k++) {
        c1_op *o = &x->ops[k];
        if (o->ne + 1 > 0) {
            for (int i = 0; i < l->np; i++) c1_tmp_asegurar(&l->tmp[i], o->ne + 1, l->w);
        }
    }
    /* El primer recorte del lote, si es de varios tramos, va con K0 sobre la máscara antes de preparar las filas, salvo que abra
     * una serie y sea de un solo contorno: c1_franja_varios guarda su área (la de varios trayectos no). */
    if (!l->filas_listas && x->ops[0].tipo == C1_RECORTE && !x->ops[0].un_tramo && (x->ops[0].nsubs != 1 || x->ops[0].varios)) {
        x->ops[0].k0 = true;
    }
    /* Las operaciones se ejecutan por franjas hasta cada recorte que va por K0 sobre la máscara una vez cerradas las
     * filas (como si el lote se vaciara antes de él). */
    for (int k0 = 0; k0 < x->nops && !c1_nada_vivo(l);) {
        int k1 = k0;
        while (k1 < x->nops && !x->ops[k1].k0) k1++;
        if (k1 > k0) {
            l->xk0 = k0;
            l->xk1 = k1;
            if (!l->filas_listas) {
                l->b0 = l->caja[1] / l->bh;
                l->nb = (l->caja[3] - 1) / l->bh + 1 - l->b0;
            }
            c1_tanda *y = grupo ? c1_siguiente(l) : NULL;
            c1_correr(l, BP_X86_FN(c1_tarea_franja), l->nb, y, grupo);
            if (y) y->aristas = true;
            l->filas_listas = true;
        }
        if (k1 == x->nops) break;
        l->seq_cierre = x->ops[x->nops - 1].seq + 1;
        if (l->filas_listas) {
            c1_correr(l, BP_X86_FN(c1_tarea_cerrar), l->nb, NULL, grupo);
            c1_caja_filas(l);
        }
        c1_recorte_k0(l, x, &x->ops[k1]);
        l->filas_listas = false;
        k0 = k1 + 1;
    }
    c1_tanda_liberar(x);
}

static void *c1_coordinador(void *arg) {
    bp_c1_lote *l = (bp_c1_lote *)arg;
    pthread_mutex_lock(&l->mu);
    for (;;) {
        while (!l->salir && !l->hay_y) pthread_cond_wait(&l->cv_trabajo, &l->mu);
        if (l->salir) break;
        /* La siguiente pasa a ejecutarse y los búferes de la tanda ya hecha quedan libres para otra. */
        c1_tanda t = l->x;
        l->x = l->y;
        l->y = t;
        l->hay_y = false;
        l->trabajo = true;
        pthread_cond_signal(&l->cv_hecho);
        pthread_mutex_unlock(&l->mu);
        c1_ejecutar_x(l, true);
        pthread_mutex_lock(&l->mu);
        l->trabajo = false;
        pthread_cond_signal(&l->cv_hecho);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

/* Espera a que acaben la tanda en ejecución y la siguiente (si las hay). */
static void c1_esperar(bp_c1_lote *l) {
    if (!l->coord_ok) return;
    pthread_mutex_lock(&l->mu);
    while (l->trabajo || l->hay_y) pthread_cond_wait(&l->cv_hecho, &l->mu);
    pthread_mutex_unlock(&l->mu);
}

/* La tanda guardada pasa a t; la siguiente se guarda en los búferes de t. */
static void c1_tanda_tomar(bp_c1_lote *l, c1_tanda *t) {
    c1_op *to = l->ops; l->ops = t->ops; t->ops = to;
    c1_breve *tb = l->br; l->br = t->br; t->br = tb;
    int tc = l->cap_ops; l->cap_ops = t->cap_ops; t->cap_ops = tc;
    uint8_t *ta = l->arena; l->arena = t->arena; t->arena = ta;
    size_t tac = l->arena_cap; l->arena_cap = t->arena_cap; t->arena_cap = tac;
    t->nops = l->nops;
    t->aristas = false;
    c1_pisos_sitio(t);
    l->nops = 0;
    l->arena_len = 0;
}

/* ¿Cuesta menos ejecutar la tanda guardada en el hilo que llama que repartirla? Pocas operaciones, de pocos puntos, que pintan
 * pocos píxeles, sin nada en ejecución ni en espera (si no, el estado del lote es del coordinador). Los recortes cuentan por sus
 * puntos y por las filas que cruzan sus lados: con la cobertura por tramos, una fila de la máscara cuesta casi nada, y despertar al
 * grupo son decenas de microsegundos. */
#define C1_PX_SERIE 65536
#define C1_PTS_SERIE 1024
#define C1_CRUCES_SERIE 8192
static bool c1_en_serie(bp_c1_lote *l) {
    l->coste = 0.0;
    if (l->nops >= C1_MIN_GRUPO || l->filas_listas) return false;
    if (l->coord_ok) {
        pthread_mutex_lock(&l->mu);
        bool ocupado = l->trabajo || l->hay_y;
        pthread_mutex_unlock(&l->mu);
        if (ocupado) return false;
    }
    if ((int64_t)(l->caja[2] - l->caja[0]) * (l->caja[3] - l->caja[1]) <= C1_PX_SERIE / 4) return true;
    int64_t puntos = 0;
    double px = 0.0, cruces = 0.0;
    for (int i = 0; i < l->nops; i++) {
        const c1_op *o = &l->ops[i];
        puntos += o->npts + (o->tipo == C1_RECTS ? o->nrect : 0);
        if (puntos > C1_PTS_SERIE) {
            l->coste = px + 16.0 * cruces;
            return false;
        }
        double x0 = l->w, y0 = l->h, x1 = 0.0, y1 = 0.0;
        if (o->tipo == C1_RECTS) {
            const float *r = (const float *)(l->arena + o->o_rect);
            for (int k = 0; k < o->nrect; k++, r += 4) {
                px += fmax(fmin(fmaxf(r[0], r[2]), l->caja[2]) - fmax(fminf(r[0], r[2]), l->caja[0]), 0.0) *
                      fmax(fmin(fmaxf(r[1], r[3]), l->caja[3]) - fmax(fminf(r[1], r[3]), l->caja[1]), 0.0);
            }
            continue;
        }
        if (o->npts == 0) continue; /* no cuesta nada, y la arena puede no existir todavía */
        const bp_pt *p = (const bp_pt *)(l->arena + o->o_pts);
        double antes = 0.0;
        for (int k = 0; k < o->npts; k++) {
            double x, y;
            bp_mat_apply(o->ctm, p[k].x, p[k].y, &x, &y);
            x0 = fmin(x0, x), x1 = fmax(x1, x), y0 = fmin(y0, y), y1 = fmax(y1, y);
            y = fmin(fmax(y, l->caja[1]), l->caja[3]);
            if (k > 0) cruces += fabs(y - antes);
            antes = y;
        }
        if (o->tipo == C1_RECORTE) continue;
        px += fmax(fmin(x1, l->caja[2]) - fmax(x0, l->caja[0]), 0.0) * fmax(fmin(y1, l->caja[3]) - fmax(y0, l->caja[1]), 0.0);
    }
    l->coste = px + 16.0 * cruces; /* por cada subfila que cruza una arista, lo que unos 16 píxeles */
    return px <= C1_PX_SERIE && cruces <= C1_CRUCES_SERIE;
}

/* La máscara vuelve a estar como antes de su recorte. */
static void c1_deshacer(bp_c1_lote *l) {
    if (!l->fija) return;
    if (l->fija->estado == BP_FIJA_HECHA) memset(l->mask, 255, (size_t)l->w * (size_t)l->h);
    l->fija->estado = BP_FIJA_ROTA;
    l->fija = NULL;
}

void bp_c1_sobre_fija(bp_c1_lote *l, bp_c1_fija *e) {
    if (l->nops == 1) l->fija = e;
    else e->estado = BP_FIJA_ROTA; /* ya se ha ejecutado */
}

static void c1_ejecutar(bp_c1_lote *l) {
    if (l->nops == 0) return;
    l->sueltos = -1;
    if (l->nops > 1) {
        c1_deshacer(l); /* aquí, no en el coordinador: a l->fija y a su estado solo les escribe este hilo */
    } else if (l->fija && l->fija->estado == BP_FIJA_HECHA) {
        memcpy(l->caja, l->fija->caja, sizeof(l->caja));
        l->fija = NULL;
        l->nops = 0;
        l->arena_len = 0;
        return;
    }
    if (c1_en_serie(l)) {
        c1_preparar_grupo(l, false);
        c1_tanda_tomar(l, &l->x);
        c1_ejecutar_x(l, false);
        return;
    }
    l->hechas += l->nops;
    if (!l->coord_ok) c1_preparar_grupo(l, l->nops >= C1_MIN_GRUPO || l->hechas >= C1_MIN_GRUPO);
    bool grupo = l->grupo_ok;
    if (grupo && !l->coord_ok) {
        pthread_cond_init(&l->cv_trabajo, NULL);
        pthread_cond_init(&l->cv_hecho, NULL);
        l->trabajo = false;
        l->hay_y = false;
        if (bp_pthread_create_small(&l->coord, c1_coordinador, l) == 0) {
            l->coord_ok = true;
        } else {
            pthread_cond_destroy(&l->cv_trabajo);
            pthread_cond_destroy(&l->cv_hecho);
        }
    }
    if (!l->coord_ok) {
        c1_sin_grupo(l, l->coste);
        c1_tanda_tomar(l, &l->x);
        c1_ejecutar_x(l, grupo);
        return;
    }
    /* El coordinador ejecuta la tanda anterior; esta espera en y (con su fase A en la cola de aquella). */
    pthread_mutex_lock(&l->mu);
    while (l->hay_y) pthread_cond_wait(&l->cv_hecho, &l->mu);
    c1_tanda_tomar(l, &l->y);
    l->hay_y = true;
    pthread_cond_signal(&l->cv_trabajo);
    pthread_mutex_unlock(&l->mu);
}

/* Píxeles que escribe cerrar las filas: los de las que esperan con un color. */
static double c1_por_cerrar(const bp_c1_lote *l) {
    double px = 0.0;
    for (int y = l->b0 * l->bh; y < (l->b0 + l->nb) * l->bh && y < l->h; y++) if (l->F[y].uni) px += l->F[y].lx1 - l->F[y].lx0;
    return px;
}

/* ---------------------------------------------------------------- API */

bp_c1_lote *bp_c1_lote_crear(void) {
    bp_c1_lote *l = (bp_c1_lote *)calloc(1, sizeof(bp_c1_lote));
    return l;
}

void bp_c1_lote_destruir(bp_c1_lote *l) {
    if (!l) return;
    bp_c1_vaciar(l);
    c1_grupo_destruir(l);
    for (int i = 0; i < C1_MAX_PART; i++) c1_tmp_liberar(&l->tmp[i]);
    free(l->ops);
    free(l->br);
    free(l->arena);
    free(l->x.ops);
    free(l->x.br);
    free(l->x.pisos);
    free(l->x.arena);
    free(l->y.ops);
    free(l->y.br);
    free(l->y.pisos);
    free(l->y.arena);
    free(l->F_mem);
    free(l->V_mem);
    free(l->B_mem);
    free(l);
}

bool bp_c1_abrir(bp_c1_lote *l, const void *dueno, uint8_t *mask, const int caja[4], const double pagina[4],
                 const double entera[4], bp_surface *surf, int num_threads) {
    if (!l || !mask || !surf || !surf->rgba || surf->premul || surf->w <= 0 || surf->h <= 0) return false;
    if (l->activo) bp_c1_vaciar(l);
    if (l->tmp[0].rc && l->w != surf->w) {
        for (int i = 0; i < C1_MAX_PART; i++) c1_tmp_liberar(&l->tmp[i]);
    }
    if (surf->h > l->filas_cap) {
        free(l->F_mem);
        free(l->V_mem);
        l->F_mem = malloc((size_t)surf->h * sizeof(c1_fila) + 64u);
        l->V_mem = malloc((size_t)surf->h * C1_HUECOS * sizeof(struct c1_vacio) + 64u); /* sin huecos no se toca */
        if (!l->F_mem || !l->V_mem) {
            free(l->F_mem);
            free(l->V_mem);
            l->F_mem = l->V_mem = NULL;
            l->F = NULL;
            l->filas_cap = 0;
            return false;
        }
        l->F = (c1_fila *)(((uintptr_t)l->F_mem + 63u) & ~(uintptr_t)63u);
        l->V = (struct c1_vacio *)(((uintptr_t)l->V_mem + 63u) & ~(uintptr_t)63u);
        l->filas_cap = surf->h;
    }
    int nb = (surf->h + KRIPTA_C1_FILAS - 1) / KRIPTA_C1_FILAS;
    if (nb > l->bandas_cap) {
        free(l->B_mem);
        l->B_mem = malloc((size_t)nb * sizeof(c1_banda) + 64u);
        if (!l->B_mem) {
            l->B = NULL;
            l->bandas_cap = 0;
            return false;
        }
        l->B = (c1_banda *)(((uintptr_t)l->B_mem + 63u) & ~(uintptr_t)63u);
        l->bandas_cap = nb;
    }
    l->bh = KRIPTA_C1_FILAS;
    l->b0 = 0;
    l->nb = nb;
    l->dueno = dueno;
    l->mask = mask;
    l->rgba = surf->rgba;
    l->w = surf->w;
    l->h = surf->h;
    if (l->nt != num_threads) {
        c1_grupo_destruir(l);
        l->nt = num_threads;
    }
    l->nops = 0;
    l->arena_len = 0;
    l->fija = NULL;
    l->filas_listas = false;
    l->recortado = false;
    l->sueltos = l->faltan = 0;
    l->falta = 0;
    const int toda[4] = {0, 0, l->w, l->h};
    memcpy(l->caja, caja ? caja : toda, sizeof(l->caja));
    memcpy(l->pagina, pagina, sizeof(l->pagina));
    memcpy(l->entera, entera, sizeof(l->entera));
    l->antes[0] = l->antes[1] = 0;
    l->vx0 = l->vx1 = 0.0f;
    l->activo = true;
    if (++l->numero == 0) l->numero = 1;
    return true;
}

bool bp_c1_mascara_de(bp_c1_lote *l, const int de[2]) {
    memcpy(l->antes, de, sizeof(l->antes));
    return true;
}

void bp_c1_vivo(bp_c1_lote *l, double x0, double x1) {
    l->vx0 = l->vx1 = 0.0f;
    if (l->antes[0] >= l->antes[1]) return;
    x0 = fmax(x0, l->antes[0]);
    x1 = fmin(x1, l->antes[1]);
    if (!(x0 < x1)) return;
    l->vx0 = (float)fmin(x0, 0.0);
    l->vx1 = x1 > l->w ? (float)x1 : 0.0f;
}

bool bp_c1_abierto(const bp_c1_lote *l, const void *dueno, const uint8_t *mask) {
    if (!l || !l->activo) return false;
    if (dueno) return l->dueno == dueno && l->mask == mask;
    return !mask || l->mask == mask;
}

static void c1_quizas_ejecutar(bp_c1_lote *l) {
    if (!l->guarda && (l->nops >= KRIPTA_C1_OPS || l->arena_len >= C1_ARENA_MAX)) c1_ejecutar(l);
}

bool bp_c1_meter_recorte(bp_c1_lote *l, bp_path *path, bp_mat ctm, bool even_odd) {
    if (!l || !l->activo || !path) return false;
    if (!l->recortado && l->nops + l->faltan > 0) return false; /* lo ha abierto un relleno (bp_rs_c1_abrir): este recorte abre otro */
    if (path->pt_len >= BP_C1_RECORTE_PUNTOS) return false; /* K0, sin copiarla */
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RECORTE;
    o->eo = even_odd;
    o->ctm = ctm;
    /* El primer recorte del lote va con las aristas de la ruta, como el relleno de la misma ruta, salvo que
     * abra una serie (c1_abre_serie); los que se cortan con él, con la curva si es un círculo. La primera operación de una tanda
     * lleva siempre su ruta: si es la única puede ir por K0 (c1_ejecutar_x). */
    const bp_curvas *q = bp_path_curvas(path);
    o->varios = path->sub_len > 0 && path->faltan_cajas > 0;
    o->redondo = !o->varios && q && BP_X86_FN(c1_circulo)(q, ctm, &o->cx, &o->cy, &o->radio);
    o->circulo = o->redondo && l->recortado;
    if (!(o->circulo && l->nops > 0)) {
        bp_path_asentar(path);
        if (path->sub_len > 0 && !c1_copiar_ruta(l, o, path)) return false;
    }
    l->recortado = true;
    l->sueltos = l->sueltos == l->nops && l->faltan == 0 ? l->nops + 1 : -1;
    l->nops++;
    l->seq = o->seq;
    c1_quizas_ejecutar(l);
    return true;
}

/* La caja de n puntos en píxeles: [x0, y0, x1, y1]. */
static void c1_caja_puntos(const bp_pt *p, int n, bp_mat ctm, double c[4]) {
    c[0] = c[1] = 1e300;
    c[2] = c[3] = -1e300;
    for (int i = 0; i < n; i++) {
        double x, y;
        bp_mat_apply(ctm, p[i].x, p[i].y, &x, &y);
        if (x < c[0]) c[0] = x;
        if (x > c[2]) c[2] = x;
        if (y < c[1]) c[1] = y;
        if (y > c[3]) c[3] = y;
    }
}

/* Las curvas de path, que esta superficie no ve enteras, con los puntos que tienen en la superficie entera g (t). false si con ellos tampoco
 * iría K0: ni empiezan en un borde de g ni son menudas (la caja de los controles mide hasta 5 veces la de la curva). */
static bool c1_como_en_pagina(const bp_curvas *q, bp_mat ctm, const double g[4], bp_path *t) {
    double c[4], x, y;
    c1_caja_puntos(q->p, 3 * q->n + 1, ctm, c);
    bp_mat_apply(ctm, q->p[0].x, q->p[0].y, &x, &y);
    if (x > g[0] + 1.0 && x < g[2] - 1.0 && y > g[1] + 1.0 && y < g[3] - 1.0 && (c[2] - c[0] > 10.0 || c[3] - c[1] > 10.0)) return false;
    const double m = -q->vista.x0;
    const bp_vista v = {q->vista.ctm, g[0] - m, g[1] - m, g[2] + m, g[3] + m, q->vista.borde, q->vista.entera, false, q->vista.fila0, q->vista.fila1, {0.0, 0.0, 0.0, 0.0}};
    bp_path_move(t, q->p[0].x, q->p[0].y);
    for (int i = 0; i < q->n; i++) {
        const bp_pt *d = &q->p[3 * i + 1];
        bp_path_cubic(t, d[0].x, d[0].y, d[1].x, d[1].y, d[2].x, d[2].y, q->tol, q->con_vista ? &v : NULL);
    }
    return true;
}

/* La ruta estándar de K0 (una banda de aristas): 0 si no pinta nada (1 con menos de 3 puntos, que no es de esas); -1 si va por K0,
 * que cierra el lote y deja su recorte sin cobertura para lo que siga; 1 si va en el lote. Una tesela lo cierra donde lo cierra
 * la página entera. */
static int c1_admite_corta(const bp_path *path, bp_mat ctm, int w, int h, const double entera[4]) {
    const double toda[4] = {0.0, 0.0, w, h};
    const double *g = entera[0] < entera[2] && entera[1] < entera[3] ? entera : toda;
    double c[4];
    int n = BP_SUB_COUNT(&path->subs[0]);
    c1_caja_puntos(path->pts + path->subs[0].start, n, ctm, c);
    const int nada = n < 3; /* fuera de la superficie */
    const bool fuera = c[2] <= 0.0 || c[0] >= (double)w || c[3] <= 0.0 || c[1] >= (double)h;
    const bp_curvas *q = path->resumida ? bp_path_curvas(path) : NULL;
    if (q) {
        bp_path t;
        bp_path_init(&t);
        if (c1_como_en_pagina(q, ctm, g, &t)) {
            n = t.pt_len;
            c1_caja_puntos(t.pts, n, ctm, c);
        } else {
            n = 0;
        }
        bp_path_free(&t);
    }
    /* Margen amplio: cerca de la ruta rápida 1 de K0 (fuera de la página o <= 1,2 px), K0. */
    const bool menuda = c[2] - c[0] <= 2.0 && c[3] - c[1] <= 2.0;
    const bool orilla = c[2] <= g[0] + 1.0 || c[0] >= g[2] - 1.0 || c[3] <= g[1] + 1.0 || c[1] >= g[3] - 1.0;
    const bool k0 = n >= 3 && n <= 16 && (menuda || orilla);
    if (!fuera) return k0 ? -1 : 1;
    if (path->resumida && !q && !menuda) return nada; /* no se sabe con cuántos puntos saldría en la página */
    return k0 && c[2] > g[0] && c[0] < g[2] && c[3] > g[1] && c[1] < g[3] ? -1 : nada;
}

int bp_c1_admite(const bp_path *path, bp_mat ctm, int w, int h, const double entera[4], int nt) {
    if (path->sub_len == 0) return 0;
    if (path->sub_len == 1 && !path->faltan_cajas && BP_SUB_COUNT(&path->subs[0]) <= 16 && (BP_SUB_COUNT(&path->subs[0]) >= 3 || path->resumida)) {
        const int va = c1_admite_corta(path, ctm, w, h, entera);
        if (va <= 0) return va;
    }
    if (path->sub_len >= 1000) return -1;                    /* 1000 subpaths o más: bp_rast_fill_path */
    if (h <= 65535 && w <= (1 << 26) && bp_path_caro(path, ctm, h)) return -1; /* lo pinta KR */
    if (path->pt_len >= 200000 && h >= 256 && nt <= 2) return -1; /* bandas de aristas */
    if ((int64_t)path->pt_len + path->sub_len >= C1_MAX_ARISTAS) return -1;
    return 1;
}

/* Lo que hay en c no se ve en esta superficie: ¿se ve en la entera? */
bool bp_c1_fuera(const double entera[4], const double c[4]) {
    return entera[0] < entera[2] && entera[1] < entera[3] && c[2] > entera[0] && c[0] < entera[2] && c[3] > entera[1] && c[1] < entera[3];
}

bool bp_c1_meter_ruta(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm) {
    if (!l || !l->activo || !path) return false;
    /* bp_rast_fill_path: sin nada que pintar, K0 vuelve sin tocar la superficie. */
    if (a <= 1e-7f) return true;
    const int va = bp_c1_admite(path, ctm, l->w, l->h, l->entera, l->nt);
    if (va == 0) {
        double c[4];
        c1_caja_puntos(path->pts, path->pt_len, ctm, c);
        if (bp_c1_fuera(l->entera, c)) bp_c1_faltan(l, 1, bp_c1_arena_de(path, 0));
    }
    if (va <= 0) return va == 0;
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RUTA;
    o->eo = even_odd;
    o->ctm = ctm;
    o->r = r;
    o->g = g;
    o->b = b;
    o->a = a;
    o->bm = bm;
    if ((o->vx0 < 0.0f || o->vx1 > (float)l->w) && !(path->faltan_cajas && path->cajas_lado) && !path->resumida) {
        double c[4];
        c1_caja_puntos(path->pts, path->pt_len, ctm, c);
        o->corta = !c1_llega(l, o, (float)c[0], (float)c[2]);
        o->mira = !o->corta && path->pt_len <= C1_MIRA_PUNTOS;
    }
    if (!o->corta && !o->mira) o->vx0 = o->vx1 = 0.0f; /* al pasarla a otro lote ya no se sabría si está entera */
    if (!c1_copiar_ruta(l, o, path)) return false;
    l->nops++;
    l->seq = o->seq;
    c1_quizas_ejecutar(l);
    return true;
}

float *bp_c1_rects_reservar(bp_c1_lote *l, int n) {
    if (!l || !l->activo || n <= 0) return NULL;
    size_t off;
    float *p = (float *)c1_arena_reservar(l, (size_t)n * 4u * sizeof(float), &off);
    if (!p) return NULL;
    l->rect_pend = off;
    return p;
}

bool bp_c1_meter_rects(bp_c1_lote *l, int n, float r, float g, float b, float a) {
    if (!l || !l->activo || n <= 0) return false;
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RECTS;
    o->nrect = n;
    o->o_rect = l->rect_pend;
    o->r = r;
    o->g = g;
    o->b = b;
    o->a = a;
    o->bm = BP_BM_NORMAL;
    {
        /* bp_rect_batch_composite con cobertura y máscara llenas. */
        volatile uint16_t cv_v = 65535u;
        volatile uint8_t cm_v = 255u;
        uint16_t cv = cv_v;
        uint8_t cm = cm_v;
        const float inv65535 = 1.0f / 65535.0f;
        float c = (float)cv * inv65535;
        c *= (float)cm * (1.0f / 255.0f);
        float sa = c * a;
        o->rect_opaco = (sa > 0.0f && sa >= 0.9999f);
    }
    l->nops++;
    l->seq = o->seq;
    c1_quizas_ejecutar(l);
    return true;
}

bool bp_c1_recortado(const bp_c1_lote *l) { return l->recortado; }

uint32_t bp_c1_numero(const bp_c1_lote *l) { return l->numero; }

/* Con más rellenos, C1 los hace mejor. */
#define C1_POCOS 16
int bp_c1_sueltos(const bp_c1_lote *l) {
    return l->sueltos > 0 && l->nops + l->faltan - l->sueltos <= C1_POCOS && l->arena_len + l->falta < C1_ARENA_MAX ? l->sueltos : 0;
}

size_t bp_c1_arena_de(const bp_path *path, int cajas) {
    const size_t n = path ? (size_t)path->pt_len * sizeof(bp_pt) : (size_t)cajas * 4u * sizeof(float);
    return ((n + 15u) & ~(size_t)15u) + (path ? ((size_t)path->sub_len * sizeof(bp_subpath) + 15u) & ~(size_t)15u : 0);
}

void bp_c1_faltan(bp_c1_lote *l, int n, size_t arena) {
    if (!l || !l->activo) return;
    l->faltan += n;
    l->falta += arena;
}

/* ¿Lleva algún relleno, o puede que lo haya llevado? También los que no se ven. */
bool bp_c1_con_rellenos(const bp_c1_lote *l) { return l->nops + l->faltan > l->sueltos; }

/* Se vuelve a recortar con uno de los del lote: no se mete, pero cuenta como otro detrás de los rellenos. */
void bp_c1_otro_recorte(bp_c1_lote *l) {
    if (bp_c1_con_rellenos(l)) l->sueltos = -1;
}

void bp_c1_soltar(bp_c1_lote *l) {
    c1_deshacer(l);
    l->soltadas = l->nops;
    l->nops = 0;
    bp_c1_vaciar(l);
}

void bp_c1_rellenar(bp_c1_lote *l, const uint8_t *mask, bp_surface *surf) {
    for (int k = l->sueltos; k < l->soltadas; k++) {
        const c1_op *o = &l->ops[k];
        bp_path p;
        if (o->tipo == C1_RUTA) {
            const c1_tanda t = {.arena = l->arena};
            c1_ruta_de(&t, o, &p);
            bp_rast_fill_path(&p, o->ctm, o->eo, o->r, o->g, o->b, o->a, o->bm, mask, surf, l->nt);
            continue;
        }
        const float *R = (const float *)(l->arena + o->o_rect);
        bp_path_init(&p);
        for (int i = 0; i < o->nrect; i++, R += 4) bp_path_rect(&p, R[0], R[1], R[2] - R[0], R[3] - R[1]);
        bp_rast_fill_path(&p, bp_mat_identity(), false, o->r, o->g, o->b, o->a, o->bm, mask, surf, l->nt);
        bp_path_free(&p);
    }
}

/* ¿Recorta path lo mismo con W* que con W? Si cada horizontal lo corta en un solo tramo, sí. Con una curva que ondula, o si falta algo,
 * una ventana podría ver menos vueltas que la página: no. */
bool bp_c1_misma_regla(const bp_path *path, bp_mat ctm) { return path->faltan_cajas == 0 && !path->ondula && c1_un_tramo(path, ctm); }

/* Como c1_tarea_aristas y c1_fila_varios: con varios tramos, los de una sola subruta que no abra el lote. */
bool bp_c1_lleva_cobertura(const bp_path *path, bp_mat ctm, bool primero) {
    (void)primero;
    (void)ctm;
    return path->sub_len + path->faltan_cajas <= 1; /* los que tiene en la página entera */
}

void bp_c1_vaciar(bp_c1_lote *l) {
    if (!l || !l->activo) return;
    if (l->nops > 0) c1_ejecutar(l);
    c1_esperar(l);
    if (l->filas_listas) {
        c1_preparar_grupo(l, false);
        l->seq_cierre = l->seq + 1;
        c1_sin_grupo(l, c1_por_cerrar(l));
        c1_correr(l, BP_X86_FN(c1_tarea_cerrar), l->nb, NULL, l->grupo_ok && l->nb > C1_FRANJAS_SERIE);
    }
    l->activo = false;
    l->filas_listas = false;
    l->nops = 0;
    l->arena_len = 0;
    l->mask = NULL;
    l->dueno = NULL;
}

#include "dibujo/kripta_recortes_lote_guardado.inc"
