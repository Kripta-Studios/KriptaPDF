/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recorte con su cobertura (Kripta Studios, 2026-12-24). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Se incluye desde
 * bp_render.c en dos partes: los tipos, antes del estado que se suelta, y el resto, tras kripta_pagina_franjas.inc.
 *
 * Lo que pinta un objeto es su forma cortada con el trayecto de recorte (ISO 32000-1, 8.5.4). La máscara de recorte es de todo o
 * nada, y con ella el borde de una imagen, un trazo, un sombreado o un formulario recortados con una curva sale a escalones. Los
 * rellenos lisos de la página no, si el lote (C1) lleva la cobertura de su recorte (bp_c1_lleva_cobertura).
 *
 * Aquí el trayecto se apunta al recortar, y nada más. Cuando va a pintar algo que no pasa por el lote, se activa: los píxeles que
 * el trayecto cubre a medias quedan vivos en la máscara y se guarda lo que hay en ellos, B. Dentro del recorte se pinta como
 * si los cubriera enteros. Al quitar el recorte, con lo que quedó, D, y la cobertura c, el píxel pasa a ser
 *     B + c (D - B),
 * una sola vez, sea lo que sea lo pintado: varios objetos, transparencias o fusiones. Los recortes de dentro van antes que los
 * de fuera. Cuesta lo que mide el borde. Un recorte que no llega a activarse, como los de una serie larga de recortes con
 * rellenos lisos, solo cuesta copiar su trayecto, y de los que se anidan solo se apuntan los primeros.
 *
 * Los rectángulos de ejes siguen con la máscara: es corriente recortar con el mismo que se rellena después, y su borde contaría
 * dos veces. En las texturas, que se reducen muchas veces, sí llevan su cobertura los sombreados, que no tienen borde propio.
 * Los rectángulos girados, igual: suelen ser el marco de una imagen, que se pinta por centros, y entre las tiras de una imagen
 * partida, cada una con el suyo, asomaría el fondo. Con un sombreado llevan su cobertura en cualquier superficie.
 * Y va con la máscara cualquier recorte que comparta un lado oblicuo con la imagen que se pinta en él (bp_rs_ante_imagen): los
 * triángulos de una malla, por ejemplo. Eso, si la imagen se pinta por centros: con su borde (kripta_imagen_borde.inc), tanto
 * ése como los girados llevan su cobertura, y la imagen se alarga o se encoge por el lado común.
 *
 * Lo que es más fino que un píxel no puede ir con la máscara: ninguno queda cubierto a medias, y no se vería nada. Un recorte de varios
 * rectángulos de ejes, o con demasiados bordes para lo de arriba, va con ella menos ahí (fino, bp_rs_barrer_fino): las figuras que miden
 * un píxel o menos de ancho o de alto llevan su cobertura, y las demás se quedan como estaban. En los trayectos con curvas no se sabe
 * lo que mide cada una: la llevan los píxeles a medias que no tienen al lado ninguno cubierto entero. Las dos cosas se miran en el
 * sitio, y si va así o no, con el trayecto y la página enteros, también lo que no se ve (bp_path.sin_ver): en una ventana sale como en la
 * página. Lo que podría pasar del tope de píxeles a medias no va así en ninguna, ni el texto, ni lo que no pinta la página
 * directamente (bp_rs_admite_fino). Un relleno con patrón, igual.
 *
 * Dos objetos seguidos con el mismo borde no son independientes. Si S y T cubren s y c de un píxel cuyo fondo es B, componerlos
 * como si lo fueran deja ver (1 - s)(1 - c) B. Por eso se recuerda lo que hizo la última pieza en cada píxel y, si sigue como quedó,
 * se mira hacia dónde crece la cobertura de cada una (bp_rs_mismo_lado):
 * - Hacia el mismo lado (una imagen y encima un brillo): cubren la misma parte. T tapa a S: c T + (s - c) S + (1 - s) B.
 * - Si no, son piezas contiguas de un dibujo partido: s S + c T + (1 - s - c) B. Con s + c > 1 y los lados opuestos, se pisan un
 *   poco, y T tapa a S en lo que sobra.
 * En todos los casos T se pinta sobre v, lo que hay en la parte que cubre, y el resto del píxel se queda como estaba. Lo que se
 * recuerda es de la superficie: vale para los formularios que pintan en ella y para los que tienen la suya, del mismo tamaño, y
 * luego se componen (bp_rs_componer). */

#define BP_RS_ENTRADAS 16   /* recortes anidados que se apuntan */
_Static_assert(BP_RESUMIDAS_MAX >= 65536, "bp_path_en_pagina");
#define BP_RS_PUNTOS 65536  /* con más, la máscara */
#define BP_RS_LADOS 64      /* con más, no se mira si comparte un lado con una imagen */
#define BP_RS_BORDES 4096   /* y con más filas de borde que éstas y un borde cada 16 píxeles de la caja: costaría más que pintar */
#define BP_RS_FINOS 16      /* hasta estas veces más, solo lo más fino que un píxel (bp_rs_barrer_fino) */
#define BP_RS_LEJOS 1e9     /* y con puntos más lejos que esto, en píxeles: el barrido redondea y se saldría de la caja */
#define BP_RS_MEDIOS 131072 /* y con más píxeles a medias */
/* Los que se recuerdan de las piezas de antes: todos los de una página o una banda corrientes. Con poca memoria, los que quepan en la
 * mitad de ella. */
#define BP_RS_RECUERDA 1048576
#define BP_RS_RECUERDA_MIN 131072
/* Lo que deja cada recorte va seguido y por orden de píxel: con pocos, los sitios se buscan ahí y no hace falta el mapa de la superficie. */
#define BP_RS_TANDAS 8
#define BP_RS_HOLGURA 0.02f /* las coberturas van en 255 partes y cada pieza redondea la suya */

/* Un píxel a medias de un recorte activo. ini y orig: como estaba al empezar a pintar dentro y antes, tal cual en la superficie;
 * fondo, el de su capa, y resto, lo que se suma a c D, premultiplicados. */
typedef struct {
    uint32_t i;
    uint32_t sitio; /* 1 + el suyo en lo que se recuerda; 0: no tiene (bp_rs_buscar) */
    float c, cubierto;
    float lado[2]; /* hacia dónde crece la cobertura; de largo, 1 en un borde recto */
    float ini[4], orig[4], fondo[4], resto[4];
} bp_rs_px;

/* Lo que dejó en un píxel la última pieza: queda es lo que se lee en él; dentro, lo que había antes de mezclar; c, lo que cubre ella,
 * y cubierto, con las contiguas de antes. */
typedef struct {
    uint32_t i;
    float c, cubierto;
    float lado[2];
    uint64_t firma;
    float queda[4], dentro[4], fondo[4];
} bp_rs_pieza;

/* Lo que se guarda de una superficie mientras se pinta en ella. */
typedef struct {
    uint8_t *cob;    /* cobertura del trayecto que se está barriendo, w x h; fuera de eso, a 0 */
    uint8_t *fina;   /* lo mismo con un píxel más por cada lado, (w + 2) x (h + 2), con sitio para el doble (bp_rs_barrer_fino) */
    uint8_t *orla;   /* 2 w: la de las filas de encima y de debajo de la superficie, si hacen falta */
    uint8_t *marco;  /* (w + 2) x (h + 2): en una ventana, su cobertura con un píxel más por cada lado (bp_rs_barrer) */
    uint8_t *costado; /* 2 (h + 2): en una ventana, la de las columnas de su izquierda y de su derecha (bp_rs_costado) */
    uint8_t *dentro; /* los píxeles que toca la imagen que se está pintando, w x h (kripta_imagen_borde.inc) */
    uint32_t *lugar; /* por píxel, 1 + su sitio en v (0: no tiene); NULL: valen las tandas (bp_rs_mapa) */
    uint32_t tandas[BP_RS_TANDAS]; /* dónde empieza en v cada una; dentro, los píxeles van en orden */
    int ntandas;
    bp_rs_pieza *v;
    size_t n, cap;
    bool en_sitio; /* la superficie se pondrá tal cual en la de quien la pinta, desde (x0, y0) */
    int x0, y0;
    const double *bbox; /* la /BBox del formulario de esa superficie, que se recorta a ella al acabar, y su matriz; o NULL */
    bp_mat bbox_ctm;
    bool imagen; /* se ha pintado una imagen con su borde (kripta_imagen_borde.inc) */
    int fuera; /* se han mirado los recortes de quien la pinta: lo que daba bp_ib_fuera_recta; 0: no */
} bp_rs_memoria;

typedef struct {
    bp_path ruta;
    bp_mat ctm;
    bool even_odd;
    bool duro;     /* va con la máscara */
    bool fino;     /* va con la máscara, menos lo más fino que un píxel */
    bool recto;    /* y es un rectángulo de una textura, o girado: con un sombreado, deja de ir */
    bool repetido; /* el trayecto de otro de fuera: no añade nada */
    bool activo;
    bool primero;  /* abre el lote de C1 */
    int8_t c1;     /* 1: C1 lleva su cobertura; -1: no; 0: no se ha mirado */
    uint32_t lote; /* el número del lote de C1 en el que se ha metido; 0: en ninguno */
    bool suelto;   /* los píxeles de px no van en orden */
    bool pintado;  /* ese lote se ha cerrado con rellenos, que llevan ya su cobertura */
    int nivel;     /* cuántos q hay abiertos donde se recorta (bp_rs_estado) */
    int caja[4];   /* [x0, y0, x1, y1): fuera, la cobertura es 0 */
    uint64_t firma; /* 0: ninguna */
    bp_rs_px *px;
    size_t n, cap;
} bp_rs_entrada;

/* El recorte de los textos con modo 4 a 7 que espera a su ET (kripta_texto.inc). */
typedef struct bp_kf_recorte {
    bp_path ruta; /* en píxeles */
    bool activo;
    int w, h;
} bp_kf_recorte;
static _Thread_local bp_kf_recorte bp_kf_rec_tls;

struct bp_v4_lote;
struct bp_gs_hondos;

/* Los recortes del contenido que se interpreta. Cada intérprete tiene el suyo. */
typedef struct bp_rs_marco {
    const struct bp_rs_marco *fuera; /* el de quien pinta este contenido, o NULL */
    bp_gstate *base; /* su pila de estados */
    size_t recuerda; /* tope de mem->n */
    int niveles;     /* los que tiene */
    const struct bp_gs_hondos *hondos; /* y los que no caben en ella */
    bp_surface *surf;
    struct bp_v4_lote *rectas; /* las que tiene aplazadas */
    int nt, depth;
    int n, usadas, pendientes; /* apuntados, con memoria, y sin activar */
    int omitidos;              /* recortes de fuera sin apuntar porque no cortan nada de lo que se ve (bp_ld_apartar) */
    int roto;                  /* desde este nivel hay recortes sin apuntar (BP_RS_SANO: ninguno) */
    const uint8_t *bajo;       /* la máscara que había antes del primero (NULL: ninguna) y su caja */
    int bajo_caja[4];
    bp_rs_memoria *mem;        /* la de surf: propia, la de quien llama si pinta en la misma o la que él haya prestado */
    bp_rs_memoria propia;
    bool en_patron;
    bp_rs_entrada patron;      /* el trayecto de un relleno con patrón, o el borde de un formulario, mientras se pinta */
    bp_kf_recorte texto_de_fuera; /* el de quien llama: cada contenido tiene su objeto de texto, aunque le falte el ET */
    bp_rs_entrada e[BP_RS_ENTRADAS];
} bp_rs_marco;
#define BP_RS_SANO INT_MAX

static _Thread_local bp_rs_marco *bp_rs_tls;
/* La memoria con la que empieza el siguiente intérprete, que la recoge y lo borra. */
static _Thread_local bp_rs_memoria *bp_rs_prestada;
/* Dentro de un grupo knockout: las imágenes, por centros (kripta_imagen_borde.inc). */
static _Thread_local bool bp_rs_sin_imagenes;
/* Un grupo knockout sin cupo, que se pinta como un formulario cualquiera: sin juntas (kripta_relleno_junta.inc), como con él. */
static _Thread_local bool bp_jt_sin_cupo;

/* Los lados de un cuadrilátero cuyo borde lleva ya un recorte: en fuera, los que lo tienen del lado de la imagen; en dentro, del otro.
 * El bit i es el del vértice i al siguiente, y alarga y encoge, cuánto se puede mover hacia fuera y hacia dentro, en píxeles. */
typedef struct bp_ib_lados {
    unsigned fuera, dentro;
    double alarga[4], encoge[4];
} bp_ib_lados;

static int bp_rs_nivel(const bp_rs_marco *m, const bp_gstate *gs);
static bool bp_rs_activar(bp_rs_marco *m, int nivel, int tope);
static bool bp_rs_apuntar(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h);
static bool bp_rs_apuntar_debajo(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h);
static bool bp_rs_de_ejes(const bp_path *path, bp_mat m);
static bool bp_rs_mismo(const bp_path *a, const bp_mat *ma, bool ea, const bp_path *b, const bp_mat *mb, bool eb);
static int bp_rs_medir(const bp_path *path, bp_mat m, int ancho, int alto, int caja[4]);
static bool bp_rs_encajar(const bp_path *path, bp_mat m, int ancho, int alto, int caja[4]) {
    return bp_rs_medir(path, m, ancho, alto, caja) == 1 && path->sub_len > 0;
}
static bool bp_rs_puede_fino(const bp_path *path, bp_mat m, int ancho, int alto);
/* c, la caja que deja viva la máscara del último recorte de gs, con lo que él cubra sin llegar a ella: aún se puede activar. */
static bool bp_rs_caja_viva(const bp_gstate *gs, int c[4]);
static void bp_rs_patron_acabar(void);
/* fino: con lados de ejes, o demasiados bordes, lo más fino que un píxel también (bp_rs_barrer_fino); si no, nada. */
static bool bp_rs_patron_en(bp_path *path, bp_mat ctm, bool even_odd, bool fino, uint8_t *mask, const bp_surface *surf, int caja[4]);
static bool bp_rs_de_recorte(const bp_path *path, bp_mat ctm, bool even_odd);
static bool bp_rs_c1_vale(bp_rs_entrada *e);
static bool bp_rs_misma_regla(const bp_path *path, bp_mat ctm);
static bool bp_rs_c1_lleva(bp_rs_marco *m, const bp_gstate *gs);
static void bp_rs_c1_ante_otro(bp_rs_marco *m, const bp_gstate *gs);
static void bp_rs_c1_repite(bp_rs_marco *m, const bp_gstate *gs, bp_rs_entrada *e, bool oculta);
static void bp_rs_c1_ajeno(bp_rs_marco *m, const bp_gstate *gs);
static void bp_rs_c1_abrir(const bp_rs_marco *m);
static bp_gstate *bp_rs_estado(const bp_rs_marco *m, int nivel);
static void bp_rs_saldar(const bp_rs_marco *m);
static void bp_rs_aplicar(bp_rs_marco *m, int k, uint8_t *mask, int caja[4]);
static void bp_rs_recorte_duro(const bp_rs_marco *m, const bp_rs_entrada *e, uint8_t *mask, int caja[4]);
static bool bp_rs_componer(const bp_rs_memoria *de, const float *pintado, bp_surface *t, const bp_surface *surf, int x0, int y0);
static bool bp_rs_pocas(const bp_doc *doc, const uint8_t *d, size_t n);

/* gs va a pintar algo que no lleva la cobertura de su recorte. */
static inline void bp_rs_ante(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->pendientes == 0 || m->roto != BP_RS_SANO || !gs->clip_mask) return;
    const int nivel = bp_rs_nivel(m, gs);
    if (nivel >= 0) bp_rs_activar(m, nivel, m->n);
}

/* gs va a pintar un relleno liso: con C1, si lleva la cobertura de todos los recortes pendientes. */
static inline void bp_rs_ante_liso(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->pendientes == 0 || m->roto != BP_RS_SANO) return;
    bp_rs_c1_ajeno(m, gs);
    for (int k = 0; k < m->n; k++) {
        if (m->e[k].duro || m->e[k].activo || bp_rs_c1_vale(&m->e[k])) continue;
        bp_rs_ante(gs);
        bp_rs_c1_abrir(m);
        return;
    }
}

static void bp_rs_ante_imagen(const bp_gstate *gs);
static unsigned bp_rs_lados(const bp_rs_entrada *e, const bp_pt p[4]);
static bool bp_rs_imagen_comparte(const bp_gstate *gs);
static void bp_ib_ensanchar(bp_rs_marco *m, bp_rs_entrada *e);
static void bp_ib_ensanchar_bbox(const bp_gstate *gs, const bp_rs_memoria *t, const bp_surface *surf, double caja[4]);

/* gs va a pintar un sombreado o, si no lo es, un formulario, que solo activa los girados: los de lados rectos de una textura van por
 * centros, como los de la página. */
static void bp_rs_ante_rectos(const bp_gstate *gs, bool sombreado) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->roto != BP_RS_SANO) return;
    for (int k = m->n - 1; k >= 0 && !m->e[k].activo; k--) { /* debajo de uno activo ya no se puede */
        if (!m->e[k].recto || (!sombreado && bp_rs_de_ejes(&m->e[k].ruta, m->e[k].ctm))) continue;
        bp_ib_ensanchar(m, &m->e[k]);
        m->e[k].recto = m->e[k].duro = false;
        m->pendientes++;
    }
    bp_rs_ante(gs);
}
static void bp_rs_ante_sombreado(const bp_gstate *gs) { bp_rs_ante_rectos(gs, true); }

/* gs va a poner en surf un formulario que tiene dentro una imagen con su borde. */
static bool bp_rs_imagen_dentro(const bp_gstate *gs, const bp_surface *surf) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf->rgba != surf->rgba || surf->muestras > 1.0f || bp_rs_nivel(m, gs) < 0) return false;
    m->mem->imagen = true;
    bp_rs_ante_sombreado(gs);
    return true;
}

/* La máscara del nivel de gs cambia por otro camino: mientras dure, sus recortes siguen como estén. */
static void bp_rs_romper(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m) return;
    const int nivel = bp_rs_nivel(m, gs);
    if (nivel >= 0 && nivel < m->roto) m->roto = nivel;
}

static void bp_rs_quitar(bp_rs_marco *m, int quedan);
static void bp_rs_cerrar_desde(bp_rs_marco *m, int nivel);

/* Se quita gs y todo lo de encima: antes de soltar sus máscaras. */
static inline void bp_rs_cerrar(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || (m->n == 0 && m->roto == BP_RS_SANO)) return;
    const int nivel = bp_rs_nivel(m, gs);
    if (nivel >= 0) bp_rs_cerrar_desde(m, nivel);
}

/* ¿Quitaría algo bp_rs_cerrar con gs? Entonces otro q no puede quedarse en su nivel. */
static inline bool bp_rs_en_nivel(const bp_gstate *gs) {
    const bp_rs_marco *m = bp_rs_tls;
    if (!m || (m->n == 0 && m->roto == BP_RS_SANO)) return false;
    const int nivel = bp_rs_nivel(m, gs);
    return nivel < 0 || (m->n > 0 && m->e[m->n - 1].nivel >= nivel) || (m->roto != BP_RS_SANO && m->roto >= nivel);
}

/* Han desaparecido los q que no cabían: lo que haya en el nivel de la pila que compartían es suyo. */
static void bp_rs_podar(int tope) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m) return;
    for (int k = 0; k < m->n; k++) if (m->e[k].nivel > tope) m->e[k].nivel = tope;
    if (m->roto != BP_RS_SANO && m->roto > tope) m->roto = tope;
}

static void bp_rs_memoria_soltar(bp_rs_memoria *t) {
    free(t->cob);
    free(t->fina);
    free(t->orla);
    free(t->costado);
    free(t->marco);
    free(t->dentro);
    free(t->lugar);
    free(t->v);
}

static void bp_rs_iniciar(bp_rs_marco *m, bp_gstate *base, int niveles, const struct bp_gs_hondos *hondos, bp_surface *surf,
                          struct bp_v4_lote *rectas, int nt, int depth, size_t presupuesto) {
    m->base = base;
    m->niveles = niveles;
    m->hondos = hondos;
    m->surf = surf;
    m->rectas = rectas;
    m->nt = nt;
    m->depth = depth;
    m->n = m->usadas = m->pendientes = m->omitidos = 0;
    const size_t caben = presupuesto / (2u * sizeof(bp_rs_pieza));
    m->recuerda = presupuesto == 0 || caben > BP_RS_RECUERDA ? BP_RS_RECUERDA : caben < BP_RS_RECUERDA_MIN ? BP_RS_RECUERDA_MIN : caben;
    m->roto = BP_RS_SANO;
    m->bajo = NULL;
    const bp_rs_marco *fuera = bp_rs_tls;
    m->fuera = fuera;
    memset(&m->propia, 0, sizeof(m->propia));
    m->mem = bp_rs_prestada ? bp_rs_prestada : fuera && fuera->surf->rgba == surf->rgba && fuera->surf->w == surf->w &&
                                               fuera->surf->h == surf->h ? fuera->mem : &m->propia;
    bp_rs_prestada = NULL;
    m->en_patron = false;
    memset(&m->patron, 0, sizeof(m->patron));
    m->texto_de_fuera = bp_kf_rec_tls;
    memset(&bp_kf_rec_tls, 0, sizeof(bp_kf_rec_tls));
}

static void bp_rs_liberar(bp_rs_marco *m) {
    bp_path_free(&bp_kf_rec_tls.ruta);
    bp_kf_rec_tls = m->texto_de_fuera;
    for (int k = 0; k < m->usadas; k++) {
        free(m->e[k].ruta.pts);
        free(m->e[k].ruta.subs);
        free(m->e[k].px);
    }
    free(m->patron.px);
    bp_rs_memoria_soltar(&m->propia);
}
