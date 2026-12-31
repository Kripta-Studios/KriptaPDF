/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18): lienzo diferido de la página, que con LD1 (2026-12-20) es una lista de
 * dibujo. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye solo con KRIPTA_B1 o
 * KRIPTA_GU1, antes de bp_paint_fill; la grabación de lotes de rectángulos y formularios está en
 * kripta_lienzo_grabar.inc y la tubería por franjas en kripta_lienzo_franjas.inc (los dos después de bp_conv_worker,
 * que la tubería usa tal cual).
 *
 * Contrato (ver kripta_lienzo.h). bp_render_page abre el lienzo en lugar de escribir el fondo, y solo para el
 * intérprete de la página (profundidad 0, sobre esa superficie). Mientras el lienzo está pendiente, la
 * superficie no tiene ningún valor válido y solo se admiten los operadores de bp_bg1_diferible. Los que pintan
 * pasan por un gancho que guarda la operación en la lista, con sus argumentos ya resueltos, si sabe pintarla
 * por filas igual que K0; si no, vacía antes el lienzo y sigue la ruta de K0:
 *   - `S`: el lote de rectángulos (núcleo de K42) o, con GU1, el trazo que V4G aceptaría;
 *   - `f`/`F`/`f*`: el lote de rectángulos, el polígono de un píxel del intérprete, el relleno sólido sin
 *     recorte ni máscara suave que iría por la ruta estándar de bp_rast_fill_path y, con B1, el relleno con
 *     patrón de mosaico (con su máscara de recorte), también el que pinta el intérprete (kripta_patron_mosaico.inc);
 *   - texto que no es Type3 ni recorta (Tr 0..3): el relleno de cada cadena, como relleno sólido
 *     (bp_kf_pintar), y su trazo, si bp_a70_stroke_band sabe pintarlo por filas (menos de 2 px de grosor);
 *   - `Do` de un formulario sin recorte: las composiciones que haría K0 con texturas de la caché, con su máscara
 *     suave (grabadora de FRANJAS, kripta_formulario_franjas.inc) o, en la ruta ajustada (formulario mayor que la
 *     caché), un lienzo hijo con el contenido del formulario.
 * Un recorte con un rectángulo de ejes no lo vacía ni crea su máscara: kripta_lienzo_recortes.inc.
 * Cualquier otro operador vacía antes el lienzo (bp_bg1_vaciar(ld, false)): fondo y operaciones guardadas por
 * franjas, y desde ahí todo sigue como sin BG1, hasta que una cadena de texto (bp_ld_texto) o un recorte (bp_ld_reabrir)
 * vuelve a abrirlo sobre lo ya pintado, sin fondo. El final del contenido lo vacía con conversión
 * (bp_bg1_vaciar(ld, true)): cada franja, además, pasa a RGBA8 con bp_conv_worker, y bp_render_page no vuelve a
 * convertir. Entre el final del contenido y la conversión de K0 nadie toca la superficie.
 *
 * Un lienzo hijo cumple el mismo contrato sobre la superficie del formulario (la de K0, a cero), con dos
 * diferencias: no tiene fondo ni conversión, y no guarda patrones (sus franjas no empiezan en múltiplos de
 * KRIPTA_BG1_FILAS de su superficie; las sumas por fila de un trazo, por eso, las repite cada franja). Si el formulario termina con el hijo pendiente, el padre lo
 * pinta en cada franja en una tesela propia y la compone como K0 compone la superficie del formulario. */
typedef enum bp_bg1_tipo {
    BP_BG1_TRAZO = 1,  /* trazo de V4G (GU1) */
    BP_BG1_PATRON,     /* relleno con patrón de mosaico (B1) */
    BP_LD_MOSAICO,     /* relleno con un mosaico que pinta el intérprete */
    BP_LD_RELLENO,     /* relleno sólido de la ruta estándar, con las aristas preparadas una vez */
    BP_LD_CONTORNO,    /* trazo del contorno de una cadena de texto, de menos de 2 px */
    BP_LD_RECTS,       /* lote de rectángulos, relleno o trazo (núcleo de K42) */
    BP_LD_PIXEL,       /* polígono de un píxel */
    BP_LD_FORMULARIO,  /* composiciones grabadas de un Do de formulario en caché */
    BP_LD_GRUPO,       /* formulario de la ruta ajustada: lienzo hijo pendiente */
    BP_LD_PAPEL,       /* el papel de la página, debajo de todo lo anterior */
    BP_LD_SUPERFICIE,  /* formulario de la ruta ajustada ya pintado en su superficie float */
    BP_LD_LINEA,       /* trazo de cualquier forma, ya preparado (kripta_trazo_diferido.inc) */
    BP_LD_LOTE,        /* lote de C1 con sus recortes, que se ejecuta por filas (kripta_lienzo_lote.inc) */
    BP_LD_IMAGEN,      /* imagen leída, que se pinta por filas (kripta_lienzo_imagen.inc) */
} bp_bg1_tipo;

/* Los argumentos de bp_a70_stroke_band para un trazo sin guiones ni recorte; la ruta, tras la estructura. */
typedef struct bp_ld_contorno {
    bp_path ruta;
    bp_mat ctm;
    double grosor, inglete;
    int remate, junta;
    float r, g, b, a;
    bp_blend_mode bm;
} bp_ld_contorno;

typedef struct bp_ld_recorte bp_ld_recorte; /* kripta_lienzo_recortes.inc */

typedef struct bp_bg1_item {
    bp_bg1_tipo tipo;
    const bp_ld_recorte *rec; /* el recorte cuyo borde puede tocar, o NULL */
    bool listo;        /* sus aristas están hechas */
    const uint8_t *clip; /* sin rec: la máscara de K0, con el lienzo abierto dentro de un recorte (bp_ld_mascara_tls), o NULL */
    int y0, y1;        /* filas a las que puede llegar */
    int x0, x1;        /* columnas a las que puede llegar */
    float r, g, b, a;  /* color y alfa (RECTS, PIXEL); alfa del grupo (GRUPO, SUPERFICIE) */
    bp_blend_mode bm;
    union {
        struct { bp_v4_trazo t; bp_bg1_geo g; } trazo;
        struct { bp_bg1_patron *pj; uint8_t *clip; /* máscara del relleno, propiedad del lienzo */ } patron;
        struct { struct bp_patron_filas *q; uint8_t *clip; } mosaico; /* propiedad del lienzo; clip, solo de la caja de q, o NULL: todo */
        bp_ld_relleno *relleno;
        bp_ld_contorno *contorno;
        struct {
            void *rects;          /* copia de bp_dev_rect o bp_dev_rect16 */
            int n;
            bool f32, trazo;
            bool llena;           /* con una máscara que no corta nada */
            float half_w;         /* trazo: mitad del grosor, como en bp_k42_paint_stroke */
            bool cubre;           /* un rectángulo opaco que tapa entera la anchura en las filas [cy0, cy1] */
            float cy0, cy1;
        } rects;
        int pixel;                /* índice del píxel */
        bp_fj_rec *formulario;
        struct { struct bp_bg1_lienzo *hijo; int dx0, dy0; const float *lum; const uint8_t *clip; /* o NULL */ } grupo;
        struct { float *rgba; int w, h, dx0, dy0; } superficie;
        bp_trazo_plan *linea;
        struct { bp_c1_lote *lote; int caja[4]; } lote; /* caja: lo vivo de su primer recorte */
        struct { bp_imagen_plan *plan; bool aparte; } imagen; /* aparte: con un recorte, por su propia superficie */
    } u;
} bp_bg1_item;

typedef struct bp_bg1_lienzo {
    bp_surface *surf;
    float bg[4];
    uint8_t *rgba_out;
    int num_threads;
    bool pendiente;  /* abierto: la superficie no vale hasta vaciarlo */
    bool fondo;      /* página: el fondo aún no está escrito */
    bp_lienzo *estreno; /* página: su superficie, por si aún no la ha tocado nadie (bp_lienzo_estrenar) */
    bool convertido; /* rgba_out ya tiene la página */
    bool sigue;      /* página: al acabar su contenido faltan el papel o las anotaciones, que van a la misma lista */
    const float *papel; /* página con modos de fusión, que se pinta sobre transparente: lo que va debajo al acabar su contenido */
    bp_bg1_item *it;
    int n, cap;
    int trazos;        /* BP_BG1_TRAZO en it */
    bool corta;        /* el trazo que venga empieza otra serie (bp_op_corta) */
    bp_trama *tramas;  /* al vaciar: los que se pintan juntos */
    int cubiertas;     /* lotes de it con rects.cubre (bp_ld_cubierta no busca si no hay) */
    size_t clip_bytes; /* máscaras (una por relleno, de w x h bytes) y tablas de patrón guardadas */
    bp_doc *doc;
    int prof;          /* profundidad del intérprete que lo llena */
    bool hijo;         /* lienzo de un formulario (BP_LD_GRUPO) */
    bp_surface superficie_hijo;
    bool sucia;        /* hijo suelto: su superficie es de otro que ya ha acabado; se borra al escribir en ella (bp_ld_escribir) */
    float *otra;       /* página: la superficie escrita de un hijo suelto que ya ha acabado, para el siguiente de sus bytes, otra_n */
    size_t otra_n;
    bool escrita;      /* hijo: algo se ha pintado ya en su superficie, que desde entonces cuenta en copias (bp_ld_escribir) */
    bool textura; /* la abre bp_ld_textura_abrir */
    struct bp_fj_rec *graba_antes; /* textura (bp_ld_textura_abrir): el bp_fj_r de quien la abre */
    struct bp_bg1_lienzo *antes; /* hijo suelto (bp_ld_suelto_abrir): el bp_bg1_ld de quien lo abre */
    struct { /* mientras está apartado (bp_ld_apartar) */
        const bp_ld_marco *marco; /* el contenido que lo ha apartado */
        int nivel;                /* el de la pila de estados donde está el recorte */
        const struct bp_ld_recorte *omitido; /* los de fuera sin apuntar en K0 (bp_rs_marco.omitidos), desde el de más dentro; son de este */
        struct bp_bg1_lienzo *fuera, *quieto; /* bp_ld_aparte_tls y bp_ld_quieto_tls de antes: dentro puede ir un lienzo suelto */
    } aparte;
    bool recortado;    /* hijo: recorte a la /BBox, si no tiene los ejes de la superficie */
    bool con_geo;      /* hijo: sus trazos ya tienen su geometría (bp_ld_trazos_geo) */
    bp_recorte recorte;
    struct bp_bg1_lienzo *pagina; /* el lienzo de la página (él mismo, si lo es) */
    size_t copias;     /* página: bytes de lo que guardan sus listas (y las de sus hijos) desde que se vació */
    bool con_grande;   /* página: hay en la lista una imagen que no cabía (bp_ld_cabe_grande) */
    bool llena;        /* página: algo no ha cabido, con más de la mitad del tope ocupado */
    bool sin_memoria;  /* página: una franja no tuvo memoria de trabajo y no se pintó */
    int puntos;        /* de los rellenos de la lista; desde BP_LD_PTS_REPARTO deja de contar */
    int menudas, recortados; /* desde que se miró (bp_ld_menudo): figuras menudas guardadas y recortes apuntados */
    int mirados;       /* las operaciones que había */
    int vanas, saltar; /* veces seguidas que se ha vuelto a abrir para casi nada; las próximas que no se abre (bp_ld_reabre) */
    bp_ld_recorte *recortes; /* los apuntados desde que se vació */
    bp_ld_recorte *lote_de;  /* el recorte sobre el que K0 tendría abierto el lote de C1, o NULL */
    const bp_ld_recorte *lote; /* si es lote_de, la última operación es ese lote, aún abierto (kripta_lienzo_lote.inc) */
    bool lote_lleno;         /* y en ese lote hay un relleno de lado a lado de lo vivo */
    /* Los rellenos de ese lote que van sueltos en la lista desde el primero de lado a lado, también en sombra (bp_ld_a_la_sombra): son
     * las operaciones desde sombra_ini (-1: no hay). */
    bp_c1_lote *sombra;
    int sombra_ini;
    int sombra_faltan;       /* faltan y falta de lote_de al empezar */
    size_t sombra_falta;
    int suelta_n;            /* el último de lote_de no ha entrado en la lista si sigue teniendo suelta_n operaciones (-1: entró) */
    size_t suelta_falta;     /* lo que ha sumado a falta */
    bool suelta_sombra;      /* está también en sombra */
    size_t sombra_bytes;     /* los que cuenta en copias */
    const bp_ld_recorte *rec, *visto; /* bp_ld_ante: el que llevan las operaciones que se guarden, y el que se ha mirado */
    const bp_ld_recorte *trazo_en;    /* el del último trazo guardado */
    int *hechas;    /* vaciado por partes: de cada franja, cuántas operaciones hay ya pintadas en la superficie, o -1; NULL: ninguna */
    struct bp_ld_mano_piso *mano; /* las máscaras de bp_ld_mano_empezar, una por nivel de la pila de estados con recortes */
    int partes;     /* cuántos lleva desde que se vació entero */
    size_t repaso;  /* y las operaciones que ha mirado en ellos */
    int con_muestras[BP_IMG_SITIOS + 4]; /* dónde están en it, más uno, las últimas imágenes reducidas que guardan sus muestras (bp_ld_sumar_imagenes); también las que quita bp_img_guardar */
} bp_bg1_lienzo;


/* Tope de las máscaras y las tablas guardadas: K0 las libera al acabar cada relleno; el lienzo las guarda
 * hasta vaciarse. Pasado el tope, el relleno vacía el lienzo y sigue la ruta de K0. */
#define BP_BG1_CLIP_MAX ((size_t)64u * 1024u * 1024u)
/* Niveles de lienzos hijos anidados (el de la página es el 0). */
#define BP_LD_NIVELES 8
/* Tope de lo que guardan las listas de LD1 (copias de caminos y rectángulos, texturas propias de los
 * formularios y superficies de los grupos), que K0 liberaría al acabar cada operación. Pasado el tope, la
 * operación vacía el lienzo y sigue la ruta de K0. */
size_t bp_ld_copias_max = (size_t)256u * 1024u * 1024u; /* solo la cambian las pruebas */
/* Veces que la lista de una página se ha pintado antes de acabar, con lo que su superficie se escribe entera. Solo lo miran las pruebas. */
unsigned bp_ld_vaciados;
unsigned bp_ld_vaciados_hijos; /* lo mismo, de los lienzos de los grupos */
unsigned bp_ld_repasos; /* y veces que se ha recorrido para pintar solo unas filas, sin vaciarla */

/* ¿Quedan n bytes en el presupuesto de la página? Sin contarlos. */
static inline bool bp_ld_quedan(const struct bp_bg1_lienzo *ld, size_t n) {
    const struct bp_bg1_lienzo *p = ld->pagina;
    return p->copias <= bp_ld_copias_max && n <= bp_ld_copias_max - p->copias;
}

/* Cuenta n bytes más en el presupuesto de la página; false si no caben. */
static inline bool bp_ld_cabe(struct bp_bg1_lienzo *ld, size_t n) {
    if (!bp_ld_quedan(ld, n)) {
        if (ld->pagina->copias > bp_ld_copias_max / 2u) ld->pagina->llena = true;
        return false;
    }
    ld->pagina->copias += n;
    return true;
}

/* El trozo i de una superficie de un hijo que ya se ha usado, a cero. */
#define BP_LD_BORRA ((size_t)1 << 20)
static void bp_ld_borrar_trozo(void *arg, int i) {
    const bp_surface *s = (const bp_surface *)arg;
    const size_t n = (size_t)s->w * (size_t)s->h * 4u * sizeof(float), de = (size_t)i * BP_LD_BORRA;
    memset((char *)s->rgba + de, 0, n - de < BP_LD_BORRA ? n - de : BP_LD_BORRA);
}

/* ¿Vale guardar en ld una imagen que no cabe? Pintarla a mano pide sus mismas muestras y, además, escribir la superficie de la página: si
 * aún no se ha escrito y no hay otra así, en la lista ocupa menos. */
static inline bool bp_ld_admite_grande(const struct bp_bg1_lienzo *ld) {
    return ld->pagina == ld && ld->fondo && !ld->hechas && !ld->con_grande;
}

/* La cuenta. Para lo que venga detrás queda, como mucho, lo que ocuparía esa superficie. */
static inline void bp_ld_cabe_grande(struct bp_bg1_lienzo *ld) {
    const size_t s = (size_t)ld->surf->w * (size_t)ld->surf->h * 4u * sizeof(float);
    ld->con_grande = true;
    if (s < bp_ld_copias_max && ld->copias < bp_ld_copias_max - s) ld->copias = bp_ld_copias_max - s;
}

/* Se va a pintar en la superficie de ld. La de un hijo, hasta aquí solo reservada, ocupa memoria desde ahora, quepa o no: lo siguiente
 * ya no cabrá. */
static inline void bp_ld_escribir(struct bp_bg1_lienzo *ld) {
    if (!ld->hijo || ld->escrita) return;
    ld->escrita = true;
    const size_t n = (size_t)ld->surf->w * (size_t)ld->surf->h * 4u * sizeof(float);
    ld->pagina->copias += n;
    if (ld->sucia) bp_p_repartir(bp_ld_borrar_trozo, ld->surf, (int)((n + BP_LD_BORRA - 1u) / BP_LD_BORRA), ld->num_threads);
    else bp_memoria_partir(ld->surf->rgba, n);
    ld->sucia = false;
}

/* El lienzo que está llenando el intérprete de este hilo (lo fijan bp_render_page y la captura de un grupo). */
static _Thread_local bp_bg1_lienzo *bp_bg1_ld;
#define BP_BG1_LD (KRIPTA_WEB ? NULL : bp_bg1_ld) /* sin hilos no hay lienzo */
static _Thread_local bp_bg1_lienzo *bp_bg1_pagina; /* el de la página que dibuja este hilo, esté pendiente o no */

/* El lienzo pendiente de esta superficie, si el intérprete es el que lo llena. */
static inline bp_bg1_lienzo *bp_bg1_activo(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    return (ld && depth == ld->prof && ld->pendiente && ld->surf == surf) ? ld : NULL;
}

/* Operadores que pueden llegar con el lienzo pendiente: los que no leen ni escriben la superficie y los que
 * pintan solo a través de un gancho del lienzo. Mostrar texto, si no es Type3 (sus CharProcs son contenido
 * que pinta en su sitio) ni recorta (Tr 4..7: el recorte de ET); el resto del texto solo cambia el estado. */
static inline bool bp_bg1_diferible(const bp_gstate *gs, uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP2('g', 's'):
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'):
    case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
    case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
    case BP_OP2('M', 'P'): case BP_OP2('D', 'P'): case BP_OP2('B', 'X'): case BP_OP2('E', 'X'):
    case BP_OP1('W'): case BP_OP2('W', '*'): case BP_OP1('n'): /* bp_ld_recortar */
    case BP_OP1('S'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
        return true;
    case BP_OP2('D', 'o'): case BP_OP2('B', 'I'): case BP_OP2('s', 'h'):
    case BP_OP1('s'): case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
        return true;
    case BP_OP2('B', 'T'): case BP_OP2('E', 'T'): case BP_OP2('T', 'f'): case BP_OP2('T', 'd'):
    case BP_OP2('T', 'D'): case BP_OP2('T', 'm'): case BP_OP2('T', '*'): case BP_OP2('T', 'c'):
    case BP_OP2('T', 'w'): case BP_OP2('T', 'z'): case BP_OP2('T', 'L'): case BP_OP2('T', 's'):
    case BP_OP2('T', 'r'):
        return true;
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        return !gs->t3_font && !(gs->render_mode >= 4 && gs->render_mode <= 7);
    default:
        return false;
    }
}

static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final);
static bool bp_bg1_volcar(bp_bg1_lienzo *ld, bool final, const int parte[2]);
static void bp_ld_vaciar_para(bp_bg1_lienzo *ld, const bp_gstate *gs);
static void bp_ld_cerrar_lote(bp_bg1_lienzo *ld);
static void bp_ld_sombra_quitada(bp_bg1_lienzo *ld);
static bool bp_bg1_vaciar_filas(bp_bg1_lienzo *ld, int f0, int f1);
static bool bp_ld_hasta(bp_bg1_lienzo *ld, int n, int f0, int f1);
static void bp_tk_rescatar(const bp_bg1_lienzo *ld); /* kripta_texto_junto.inc: se va a pintar algo de la lista */

/* El lienzo aplazado que llena en surf lo que está a profundidad de lo sigue llenando lo que está a profundidad a; con a
 * negativa, se vacía. false si no lo hay. */
static bool bp_sitio_lienzo(const bp_surface *surf, int de, int a) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, de);
    if (ld && a < 0) {
        bp_bg1_vaciar(ld, false);
    } else if (ld) {
        if (a != de) bp_ld_cerrar_lote(ld); /* K0 no pasa el lote de C1 de un contenido a otro */
        ld->prof = a;
    }
    return ld != NULL;
}

/* Aparta el lienzo de surf, ya vacío, mientras un contenido pinta en ella directamente: si un texto o un formulario suyo lo volviera a
 * abrir, lo que guardara quedaría encima de lo que se pinta después. Lo devuelve para bp_sitio_con_lienzo; NULL, si no hay. */
static bp_bg1_lienzo *bp_sitio_sin_lienzo(const bp_surface *surf) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    if (!ld || ld->surf != surf) return NULL;
    bp_bg1_ld = NULL;
    return ld;
}
static void bp_sitio_con_lienzo(bp_bg1_lienzo *ld) {
    if (ld) bp_bg1_ld = ld;
}

/* Tope de la lista de un lienzo: 512 MiB de operaciones. Lleno, bp_bg1_hueco da NULL y la operación vacía el lienzo
 * (pinta lo guardado) y sigue la ruta de K0, como sin memoria; la lista vuelve a llenarse desde cero. */
#define BP_BG1_ITEMS_MAX ((size_t)512u * 1024u * 1024u)

/* Un hueco para una operación más, a cero; NULL sin memoria o con la lista llena. */
static bp_bg1_item *bp_bg1_hueco(bp_bg1_lienzo *ld) {
    const bp_ld_marco *m = bp_ld_marco_tls;
    if (ld->lote_de && ld->lote == ld->lote_de) return NULL; /* nada detrás del lote abierto */
    /* con un recorte aplazado, solo lo que ha pasado por bp_ld_ante */
    if (m && m->surf == ld->surf && m->depth == ld->prof && m->pila[*m->tope].aplazado != ld->visto) return NULL;
    if ((size_t)ld->n >= BP_BG1_ITEMS_MAX / sizeof(bp_bg1_item)) return NULL;
    if (ld->n == ld->cap) {
        int nc = ld->cap ? ld->cap * 2 : 1024;
        bp_bg1_item *ni = (bp_bg1_item *)realloc(ld->it, (size_t)nc * sizeof(*ni));
        if (!ni) return NULL;
        ld->it = ni;
        ld->cap = nc;
    }
    bp_bg1_item *it = &ld->it[ld->n];
    memset(it, 0, sizeof(*it));
    it->x1 = ld->surf->w;
    it->y1 = ld->surf->h;
    it->rec = ld->rec;
    return it;
}

static bool bp_ld_ante(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], int que);
/* ¿No toca la caja c el borde del recorte r? (kripta_lienzo_recortes.inc) */
static bool bp_ld_dentro(const bp_ld_recorte *r, const int c[4]);
/* r, que lo va a llevar una operación. */
static const bp_ld_recorte *bp_ld_usar(bp_ld_recorte *r);

/* true si el trazo ha quedado guardado (V4G lo aceptaría); no toca la superficie. */
static bool bp_bg1_meter_trazo(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path,
                               const bp_surface *surf) {
    if (gs->clip_mask) return false;
    bp_v4_trazo t;
    if (!bp_rast_v4_preparar(path, gs->ctm, gs->line_width, gs->line_cap,
                             gs->dash_arr, gs->dash_len,
                             gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                             gs->bm, bp_gs_recorte(gs), surf, &t)) {
        return false;
    }
    if (gs->aplazado) {
        const double m = 1.5 * t.half_w + 4.0, w = surf->w, h = surf->h;
        const int c[4] = {(int)bp_clampd(floor(fmin(t.p0.x, t.p1.x) - m), 0.0, w), (int)bp_clampd(floor(fmin(t.p0.y, t.p1.y) - m), 0.0, h),
                          (int)bp_clampd(ceil(fmax(t.p0.x, t.p1.x) + m), 0.0, w), (int)bp_clampd(ceil(fmax(t.p0.y, t.p1.y) + m), 0.0, h)};
        ld->rec = bp_ld_dentro(gs->aplazado, c) ? NULL : bp_ld_usar(gs->aplazado);
        ld->visto = gs->aplazado;
    }
    if (ld->trazo_en != gs->aplazado) ld->corta = true;
    ld->trazo_en = gs->aplazado;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    it->tipo = BP_BG1_TRAZO;
    it->u.trazo.t = t;
    it->u.trazo.t.corta = ld->corta;
    ld->corta = false;
    ld->trazos++;
    ld->n++;
    return true;
}

/* B2: bp_conv_worker sobre npx píxeles (kripta_lienzo_franjas.inc, después de bp_conv_worker). */
static void bp_b2_conv8(const float *src, uint8_t *dst, size_t npx);

/* 1: guardado (el lienzo se queda clip o, si es la prestada del grupo del hilo, una copia, y la devuelve);
 * 0: K0 no pintaría nada (clip sigue siendo del llamador);
 * -1: no se ha podido guardar (el llamador vacía el lienzo y sigue la ruta de K0); -2: es de bp_patron_general. */
static int bp_bg1_meter_patron(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, const bp_val *pat_stm,
                               const float color[3], bp_mat page_ctm, bp_mat fill_ctm,
                               double rx0, double ry0, double rx1, double ry1,
                               uint8_t *clip, bp_mascara *prestada, float alpha, bp_blend_mode bm, bp_surface *surf) {
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    if (ld->hijo || ld->clip_bytes + npx > BP_BG1_CLIP_MAX) return -1;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return -1;
    bp_bg1_patron *pj = NULL;
    int y0 = 0, y1 = 0;
    int r = bp_bg1_patron_preparar(doc, arena, pat_stm, color, page_ctm, fill_ctm, rx0, ry0, rx1, ry1,
                                   clip, alpha, bm, surf, ld->num_threads, &pj, &y0, &y1);
    if (r <= 0) return r;
    if (prestada) {
        clip = (uint8_t *)calloc(npx, 1);
        if (!clip) {
            bp_bg1_patron_liberar(pj);
            return -1;
        }
        const int *c = prestada->caja;
        for (int y = c[1]; y < c[3]; y++) {
            const size_t i = (size_t)y * (size_t)surf->w + (size_t)c[0];
            memcpy(clip + i, prestada->px + i, (size_t)(c[2] - c[0]));
        }
        bp_mascara_soltar(prestada);
        bp_bg1_patron_recorte(pj, clip);
    }
    bp_b2_patron_periodo(pj, bp_b2_conv8);
    it->tipo = BP_BG1_PATRON;
    it->u.patron.pj = pj;
    it->u.patron.clip = clip;
    it->y0 = y0;
    it->y1 = y1;
    ld->n++;
    ld->clip_bytes += npx + bp_bg1_patron_bytes(pj);
    return 1;
}

/* LD1: el polígono de un píxel (bp_composite_pixel en idx). */
static bool bp_ld_meter_pixel(bp_bg1_lienzo *ld, int idx, float r, float g, float b, float a, bp_blend_mode bm) {
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    it->tipo = BP_LD_PIXEL;
    it->u.pixel = idx;
    it->x0 = idx % ld->surf->w;
    it->x1 = it->x0 + 1;
    it->y0 = idx / ld->surf->w;
    it->y1 = it->y0 + 1;
    it->r = r; it->g = g; it->b = b; it->a = a;
    it->bm = bm;
    ld->menudas++;
    ld->n++;
    return true;
}

/* Se ha leído el contenido de la página, que con anotaciones sigue con ellas. true: lo pintado, con su papel si hace falta, está en la
 * lista del lienzo o ya en la salida; false: en la superficie, sin el papel. */
static bool bp_ld_contenido_leido(bool anotaciones) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    if (!ld) return false;
    ld->sigue = false;
    if (ld->pendiente) {
        /* las anotaciones empiezan con otro estado, sin recortes, lote de C1 ni serie de trazos */
        ld->lote_de = NULL;
        ld->corta = true;
        ld->rec = ld->visto = ld->trazo_en = NULL;
        bp_bg1_item *it = ld->papel ? bp_bg1_hueco(ld) : NULL;
        if (it) {
            it->tipo = BP_LD_PAPEL;
            ld->n++;
        }
        if (ld->papel && !it) bp_bg1_vaciar(ld, false);
        else if (!anotaciones) bp_bg1_vaciar(ld, true);
    }
    return ld->pendiente || ld->convertido;
}

/* Puntos de contorno de texto desde los que compensa guardar una cadena: pintarla en un hilo cuesta más que repartir las franjas a
 * las que llega. */
#define BP_LD_PTS_REPARTO 8192
/* Y, contando sus cajas, píxeles; un trazo cuenta como BP_LD_PX_TRAZO. */
#define BP_LD_PX_REPARTO 65536.0
#define BP_LD_PX_TRAZO   2048.0
/* Veces seguidas que se puede volver a abrir para casi nada, y cuántas se dejan pasar, como mucho, después. */
#define BP_LD_VANAS 4
#define BP_LD_SALTOS 64

/* ¿Vuelve a abrirse el lienzo? Abrirlo y vaciarlo cuesta lo suyo aunque guarde una letra: si la página alterna imágenes y palabras
 * sueltas, tras BP_LD_VANAS veces se abre una de cada 2, 4, 8..., hasta que una compense (bp_ld_compensa). */
static bool bp_ld_reabre(bp_bg1_lienzo *ld) {
    if (ld->saltar > 0) {
        ld->saltar--;
        return false;
    }
    ld->pendiente = true;
    return true;
}

/* Al vaciar un lienzo vuelto a abrir: ¿ha servido? */
static void bp_ld_compensa(bp_bg1_lienzo *ld, bool ha_servido) {
    if (ha_servido) {
        ld->vanas = 0;
        return;
    }
    if (ld->vanas < 30) ld->vanas++;
    if (ld->vanas >= BP_LD_VANAS) {
        const int n = ld->vanas - BP_LD_VANAS;
        ld->saltar = n < 6 ? 1 << n : BP_LD_SALTOS;
    }
}

/* Una figura es menuda hasta estos puntos y estos píxeles de caja: guardarla, soltarla y buscarla en las franjas cuesta más que
 * pintarla. Se mira cada BP_LD_MENUDAS operaciones. */
#define BP_LD_MENUDAS 256
#define BP_LD_MENUDA_PTS 8
#define BP_LD_MENUDA_PX  1024
static inline bool bp_ld_menuda(int puntos, int w, int h) {
    return puntos <= BP_LD_MENUDA_PTS && (double)w * h <= BP_LD_MENUDA_PX;
}

/* ¿Es menudo casi todo lo último que ha guardado ld? Entonces guardarlo no compensa, aunque en total haya trabajo de sobra para repartir
 * (bp_ld_ligero). Con muchos recortes sí, que se ahorran sus máscaras, y si entre las demás hay bastante para repartir. */
static double bp_ld_pixeles(const bp_bg1_lienzo *ld, int desde, double menos);
static bool bp_ld_menudo(const bp_bg1_lienzo *ld) {
    const int n = ld->n - ld->mirados;
    return n > 0 && ld->menudas >= n - n / 4 && ld->recortados <= n / 16 &&
           bp_ld_pixeles(ld, ld->mirados, BP_LD_MENUDA_PX) < BP_LD_PX_REPARTO;
}

/* ¿Hay que cerrar ld, que se ha vuelto a abrir, porque se está llenando de figuras menudas? */
static bool bp_ld_harto(bp_bg1_lienzo *ld) {
    if (ld->n - ld->mirados < BP_LD_MENUDAS || ld->fondo || ld->hijo) return false;
    if (bp_ld_menudo(ld)) {
        ld->vanas = 30; /* al vaciarlo, la espera más larga */
        return true;
    }
    ld->mirados = ld->n;
    ld->menudas = ld->recortados = 0;
    return false;
}

/* LD1: relleno sólido sin recorte ni máscara suave (bp_paint_fill). true si ha quedado guardado o K0 no
 * pintaría nada; false: el llamador vacía el lienzo y sigue la ruta de K0. Las aristas se construyen al
 * vaciar, en paralelo (kripta_lienzo_franjas.inc); hasta entonces el relleno puede llegar a todas las filas. */
static bool bp_ld_meter_relleno(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path, bool even_odd,
                                int num_threads, const bp_pt *extremos) {
    if (gs->clip_mask != bp_ld_mascara_tls || gs->smask_dict) return false;
    int px, py;
    float cov;
    if (!gs->clip_mask && gs->fill_alpha > 1e-7f && bp_rast_un_pixel(path, gs->ctm, ld->surf->w, ld->surf->h, &px, &py, &cov) == 2) {
        return bp_ld_meter_pixel(ld, py * ld->surf->w + px, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha * cov, gs->bm);
    }
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    int x0 = 0, x1 = 0;
    bool nada = false;
    bp_ld_relleno *f = bp_ld_relleno_preparar(path, gs->ctm, even_odd, gs->fill_rgb[0], gs->fill_rgb[1],
                                              gs->fill_rgb[2], gs->fill_alpha, gs->bm, ld->surf->w, ld->surf->h,
                                              num_threads, &x0, &x1, &nada, extremos);
    if (!f) return nada;
    /* la copia del camino y, al vaciar, sus aristas (del mismo orden) */
    if (!bp_ld_cabe(ld, 2u * ((size_t)path->pt_len * sizeof(bp_pt) + (size_t)path->sub_len * sizeof(bp_subpath)))) {
        bp_ld_relleno_liberar(f);
        return false;
    }
    it->tipo = BP_LD_RELLENO;
    it->u.relleno = f;
    it->clip = gs->clip_mask;
    if (ld->puntos < BP_LD_PTS_REPARTO) ld->puntos += path->pt_len < BP_LD_PTS_REPARTO ? path->pt_len : BP_LD_PTS_REPARTO;
    it->x0 = x0;
    it->x1 = x1;
    if (path->pt_len <= BP_LD_MENUDA_PTS) { /* it aún no sabe sus filas */
        int c[4];
        bp_caja_ruta(path, gs->ctm, ld->surf->w, ld->surf->h, c);
        ld->menudas += bp_ld_menuda(path->pt_len, c[2] - c[0], c[3] - c[1]);
    }
    ld->n++;
    return true;
}

static bool bp_ld_contorno_filas(const bp_ld_contorno *c, bp_surface *surf, const uint8_t *clip, int Y0, int Y1, bool solo_mirar,
                                 double *medio) {
    return bp_a70_stroke_band(&c->ruta, c->ctm, c->grosor, c->remate, c->junta, c->inglete, NULL, 0, 0.0, c->r, c->g,
                              c->b, c->a, c->bm, clip, surf, Y0, Y1, solo_mirar, medio);
}

/* LD1: el trazo de grosor `grosor` del contorno de una cadena. true si ha quedado guardado o K0 no pintaría nada;
 * false: el llamador vacía el lienzo y sigue la ruta de K0. */
static bool bp_ld_meter_contorno(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path, double grosor) {
    if (gs->clip_mask != bp_ld_mascara_tls || gs->smask_dict || gs->dash_len > 0) return false;
    bp_ld_contorno c = {*path, gs->ctm, grosor, gs->miter_limit, gs->line_cap, gs->line_join,
                        gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha, gs->bm};
    double medio = 0.0;
    if (!bp_ld_contorno_filas(&c, ld->surf, NULL, 0, ld->surf->h, true, &medio)) return false;
    if (medio <= 0.0) return true;
    /* filas y columnas a las que puede llegar: la caja de los puntos con lo que sobresalen trazo y remates */
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (int i = 0; i < path->pt_len; i++) {
        double x, y;
        bp_mat_apply(gs->ctm, path->pts[i].x, path->pts[i].y, &x, &y);
        x0 = fmin(x0, x);
        y0 = fmin(y0, y);
        x1 = fmax(x1, x);
        y1 = fmax(y1, y);
    }
    if (!(x0 > -1e9 && y0 > -1e9 && x1 < 1e9 && y1 < 1e9)) return false;
    const double pad = 2.0 * medio + 3.0, w = (double)ld->surf->w, h = (double)ld->surf->h;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    bp_ld_contorno *g;
    const size_t np = (size_t)path->pt_len * sizeof(bp_pt), ns = (size_t)path->sub_len * sizeof(bp_subpath);
    if (!it || !bp_ld_cabe(ld, sizeof(*g) + np + ns)) return false;
    g = (bp_ld_contorno *)malloc(sizeof(*g) + np + ns);
    if (!g) return false;
    *g = c;
    g->ruta.pts = (bp_pt *)(g + 1);
    g->ruta.subs = (bp_subpath *)(g->ruta.pts + path->pt_len);
    memcpy(g->ruta.pts, path->pts, np);
    memcpy(g->ruta.subs, path->subs, ns);
    it->tipo = BP_LD_CONTORNO;
    it->u.contorno = g;
    it->clip = gs->clip_mask;
    it->x0 = (int)fmin(fmax(floor(x0 - pad), 0.0), w);
    it->y0 = (int)fmin(fmax(floor(y0 - pad), 0.0), h);
    it->x1 = (int)fmin(fmax(ceil(x1 + pad), 0.0), w);
    it->y1 = (int)fmin(fmax(ceil(y1 + pad), 0.0), h);
    ld->menudas += bp_ld_menuda(path->pt_len, it->x1 - it->x0, it->y1 - it->y0);
    ld->n++;
    return true;
}

static inline bool bp_trazo_racha(const bp_gstate *gs, const bp_path *path, const bp_surface *surf); /* kripta_puntos_racha.inc */

/* El trazo de gs, que V4G no toma: por filas, si se puede. false: el llamador vacía el lienzo y sigue la ruta de K0. */
static bool bp_ld_meter_linea(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path, bp_surface *surf, int num_threads, int depth) {
    if (gs->clip_mask || gs->smask_dict || gs->stroke_cs == BP_CS_PATTERN || a70_tls || bp_t3_nivel > 0 || path->pt_len <= 0) return false;
    if (bp_trazo_racha(gs, path, surf)) return false; /* de esos puntos se compone la unión */
    ld->corta = true; /* K0 vacía antes el lote de V4G */
    bool tapado = false;
    if (gs->aplazado) {
        int c[4];
        bp_caja_trazo(path, gs, surf, c);
        tapado = bp_ld_ante(gs, surf, depth, c, BP_LD_DURO);
        if (tapado && gs->dash_len <= 0) return true;
    }
    if (bp_ld_meter_contorno(ld, gs, path, gs->line_width)) return true;
    bool cabe;
    const double guiones = bp_cupo.guiones;
    bp_trazo_plan *p = bp_trazo_diferir(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit, gs->dash_arr, gs->dash_len,
                                        gs->dash_phase, gs->dash_largo, gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2],
                                        gs->stroke_alpha, gs->bm, surf, num_threads, &cabe);
    if (!p && cabe) return true;
    if (p && tapado) { /* no se ve, pero sus guiones se cobran */
        bp_trazo_plan_liberar(p);
        return true;
    }
    float entero_rgba[4];
    bp_blend_mode entero_bm;
    const bp_path *entero = p ? bp_trazo_plan_relleno(p, entero_rgba, &entero_bm) : NULL;
    if (entero) { /* K0 rellena su contorno de una vez: a la lista como ese relleno, con los mismos argumentos */
        bp_gstate g = *gs;
        g.ctm = bp_mat_identity();
        memcpy(g.fill_rgb, entero_rgba, 3u * sizeof(float));
        g.fill_alpha = entero_rgba[3];
        g.bm = entero_bm;
        const bool guardado = bp_ld_meter_relleno(ld, &g, entero, false, num_threads, NULL);
        bp_trazo_plan_liberar(p);
        if (!guardado) bp_cupo.guiones = guiones; /* quien lo pinte lo vuelve a cobrar */
        return guardado;
    }
    bp_bg1_item *it = p && bp_ld_cabe(ld, bp_trazo_plan_bytes(p)) ? bp_bg1_hueco(ld) : NULL;
    if (!it) {
        bp_trazo_plan_liberar(p);
        bp_cupo.guiones = guiones; /* quien lo pinte lo vuelve a cobrar */
        return false;
    }
    int c[4];
    bp_trazo_plan_caja(p, c);
    it->tipo = BP_LD_LINEA;
    it->u.linea = p;
    it->x0 = c[0];
    it->y0 = c[1];
    it->x1 = c[2];
    it->y1 = c[3];
    ld->n++;
    return true;
}

/* LD1: una cadena de texto (bp_kf_pintar) con el lienzo pendiente, o que lo vuelve a abrir. Su relleno va a la lista
 * como cualquier relleno sólido, con los argumentos con que bp_kf_pintar llamaría a bp_rast_fill_path (no par, un
 * hilo), y su trazo, detrás; lo guardado queda en false. Si algo no se puede guardar, antes se vacía el lienzo.
 * Con recorta (Tr 4..7, o un recorte de texto que ET aún no ha aplicado) no se vuelve a abrir: lo que se pinta con ese
 * recorte no pasa por la lista y quedaría debajo de la cadena.
 * Dentro de un recorte que ya tiene máscara también se abre: cada cadena lleva esa máscara, que K0 no cambia ni suelta sin pasar por
 * bp_ld_ante_mascara. Mientras tanto a la lista solo va texto (bp_ld_pinta_figura). */
static void bp_ld_texto(const bp_gstate *gs, const bp_path *ruta, bool *rellena, bool *traza, double grosor,
                        bool recorta, bp_surface *surf, int depth, const bp_pt *extremos) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    if (!ld || depth != ld->prof || surf != ld->surf) return;
    if (!ld->pendiente) {
        if (recorta || ld->hijo || gs->smask_dict || ruta->pt_len == 0 || bp_tk_pinta) return;
        if (ruta->pt_len >= BP_LD_PTS_REPARTO) ld->pendiente = true;
        else if (!bp_ld_reabre(ld)) return;
        bp_ld_mascara_tls = gs->clip_mask;
    }
    if (*rellena && bp_ld_meter_relleno(ld, gs, ruta, false, 1, extremos)) *rellena = false;
    if (*traza && !*rellena) {
        bp_gstate g = *gs;
        g.line_width = grosor;
        if (bp_ld_meter_linea(ld, &g, ruta, surf, 1, depth)) *traza = false;
    }
    if (*rellena || *traza) bp_ld_vaciar_para(ld, gs);
}

/* Píxeles de la caja de un formulario para volver a abrir el lienzo: fuera de la lista, su superficie se pone a cero y se
 * compone entera aunque casi todo quede vacío. */
#define BP_LD_REABRIR_PX (1 << 20)

/* Lo mismo con el Do de un formulario, que puede llegar a los píxeles de c. */
static void bp_ld_reabrir_formulario(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4]) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    if (!ld || depth != ld->prof || surf != ld->surf || ld->pendiente || ld->hijo || gs->clip_mask || gs->smask_dict) return;
    if (c[2] > c[0] && c[3] > c[1] && (int64_t)(c[2] - c[0]) * (c[3] - c[1]) >= BP_LD_REABRIR_PX) ld->pendiente = true;
}

/* Un trazo que pinta gs en surf: true si queda guardado en el lienzo pendiente; si no puede ser, lo vacía. */
static bool bp_ld_trazo(const bp_gstate *gs, bp_path *path, bp_surface *surf, int num_threads, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (!ld) return false;
    bp_path_asentar(path);
    if (bp_ld_meter_linea(ld, gs, path, surf, num_threads, depth)) return true;
    bp_ld_vaciar_para(ld, gs);
    return false;
}

/* Lo que pinta, sin ser texto, de lo que admite bp_bg1_diferible: con el lienzo abierto dentro de una máscara, no se guarda. */
static inline bool bp_ld_pinta_figura(uint32_t op) {
    switch (op) {
    case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
    case BP_OP2('D', 'o'): case BP_OP2('B', 'I'): case BP_OP2('s', 'h'):
        return true;
    default:
        return false;
    }
}

static void bp_ld_ante_mascara(void) {
    if (BP_BG1_LD) bp_bg1_vaciar(bp_bg1_ld, false);
}

/* Pinta lo pendiente en surf: lo que sigue la lee. */
static void bp_ld_leer(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld) bp_bg1_vaciar(ld, false);
}

/* El lienzo pendiente de surf, para guardar en él un texto de gs, y cuántas operaciones tiene; NULL si no lo hay. Con un lote de C1 de por
 * medio, que pinta aparte de la lista, se vacía. */
static bp_bg1_lienzo *bp_ld_para_texto(const bp_gstate *gs, const bp_surface *surf, int depth, int *n) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (!ld) return NULL;
    if (ld->lote_de) {
        bp_ld_vaciar_para(ld, gs);
        return NULL;
    }
    *n = ld->n;
    return ld;
}

/* El lienzo que espera mientras K0 pinta en unas filas suyas (bp_ld_mano_empezar, bp_ld_apartar): bp_bg1_ld es NULL. */
static _Thread_local bp_bg1_lienzo *bp_ld_quieto_tls;
static void bp_bg1_filas(bp_bg1_lienzo *ld, int f0, int f1);
static bool bp_ld_omitido(const bp_path *path, const bp_mat *ctm, bool even_odd);

/* Lo mismo, solo en las filas [f0, f1), y también con el lienzo quieto: quien pinta en unas puede mirar qué hay en otras. Siempre true. */
static bool bp_ld_leer_filas(const bp_surface *surf, int depth, int f0, int f1) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld && !bp_bg1_vaciar_filas(ld, f0, f1)) bp_bg1_vaciar(ld, false);
    if (ld || !bp_ld_quieto_tls || bp_ld_quieto_tls->surf->rgba != surf->rgba) return true;
    ld = bp_ld_quieto_tls;
    /* Con todo lo guardado ya pintado en ellas no se repasa la lista: puede haber miles de grupos seguidos. */
    if (f0 < 0) f0 = 0;
    if (f1 > surf->h) f1 = surf->h;
    int b = f0 / KRIPTA_BG1_FILAS;
    while (b * KRIPTA_BG1_FILAS < f1 && ld->hechas[b] == ld->n) b++;
    if (b * KRIPTA_BG1_FILAS < f1) bp_bg1_filas(ld, f0, f1);
    return true;
}

/* En kripta_lienzo_grabar.inc. */
static bool bp_patron_guardar(const bp_surface *surf, int depth, bool por_filas, const struct bp_patron_filas *z, const uint8_t *clip,
                              float alfa, bp_blend_mode bm);
static bool bp_ld_meter_rects(bp_bg1_lienzo *ld, const struct bp_rect_batch *rb, const uint8_t *clip_mask, bool trazo,
                              float half_w, float r, float g, float b, float alpha);
static bool bp_ld_meter_formulario(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                   const bp_val *xobj, const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, bool hoja,
                                   int num_threads, int depth);

