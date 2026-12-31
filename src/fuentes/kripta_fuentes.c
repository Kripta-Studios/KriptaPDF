/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fuentes de un PDF, incrustadas o servidas por una cara del sistema; ver kripta_fuentes.h.
 * Código propio de Kripta Studios (2026-12-20), escrito a partir de ISO 32000-1 (9.6 a 9.8 y 9.7.5/9.7.6 para los
 * CMap) y de la nota técnica 5014 de Adobe (formato de los CMap). */
#include "kripta_fuentes.h"
#include "kripta_fnt_prog.h"

#include <errno.h>
#include <stdatomic.h>

/* topes */
#define KF_MAX_COLECCION ((size_t)256u << 20)   /* una del sistema, proyectada: las chinas de macOS pasan de 60 MB */
#define KF_MAX_PROG_BYTES ((size_t)64u << 20)   /* un programa de fuente descomprimido */
/* Lo descodificado (programas, CMap, CIDToGIDMap, aunque no sirvan) y las tablas de /W y CMap, por documento:
 * KF_MAX_TOTAL_BYTES o KF_TOTAL_POR_BYTE veces el tamaño del fichero, lo que sea más, sin pasar de
 * KF_MAX_TOTAL_TOPE (kf_tope_total). Un documento de miles de páginas con un subconjunto de fuente por página
 * descomprime unas pocas veces lo que sus fuentes ocupan en el fichero; una bomba de Flate, miles de veces. */
#define KF_MAX_TOTAL_BYTES ((size_t)256u << 20)
#define KF_TOTAL_POR_BYTE 4u
#define KF_MAX_TOTAL_TOPE ((size_t)2u << 30)
#define KF_MAX_MEDIAS ((size_t)32 << 20) /* lo que guarda un documento de las que se quedaron a medias, que solo valen en su página; pasado, ni en ella */
#define KF_MAX_FALTAS 64 /* pasadas estas en una página, no intenta cargar más: se queda sin ello, y lo dice */
#define KF_LIBRE_INSTRUCCIONES ((size_t)64u << 20)
#define KF_MAX_CACHE_GLIFOS ((size_t)48u << 20) /* contornos guardados por programa */
#define KF_MAX_CACHE_PLANOS ((size_t)32u << 20) /* contornos aplanados guardados por documento */
#define KF_MAX_CACHE_DOC ((size_t)512u << 20)   /* contornos guardados por documento */
#define KF_MAX_CMAP_BYTES ((size_t)16u << 20)
#define KF_NOMBRE_CARA 64 /* bytes del nombre de una cara del sistema, con su cero (kf_prog_llamado) */
#define KF_MAX_RANGOS 200000
#define KF_MAX_ESPACIOS 32 /* rangos de códigos de un CMap */
#define KF_MAX_ANCHOS 200000
#define KF_CARA 2048            /* los de una letra que se paga; la más cara de 560 PDF corrientes cuesta 1630 */
/* Pintura de texto por página (bp_kf_gastar), en las unidades de kripta_fuentes.h: KF_MAX_PINTURA o
 * KF_PINTURA_LIENZOS veces los píxeles del lienzo, lo que sea más. 2e9 unidades son unos 6 s de relleno en un
 * núcleo de rendimiento y alcanzan para unos 800.000 rótulos de 6 pt en una página Carta a 1000 px de alto; un
 * TJ que apila millones de glifos en el mismo sitio se para antes. */
#define KF_PINTURA_LIENZOS 256.0

/* Caras del sistema para las fuentes sin programa incrustado: familia (palo seco, con serifa,
 * monoespaciada) más negrita (+1) y cursiva (+2). Son las que usa PDFium en cada plataforma para las 14
 * estándar (Helvetica y Courier se sirven con Arial y Courier New, que tienen sus mismas métricas; Times, en
 * una fuente simple, con la de la reserva: ver kf_prog_times). Los ficheros se abren solo para leer. */
enum { KF_SANS = 0, KF_SERIF = 4, KF_MONO = 8, KF_NEGRITA = 1, KF_CURSIVA = 2, KF_N_CARAS = 12 };
#if defined(__APPLE__)
static const char *const kf_dir_sistema = "/System/Library/Fonts/Supplemental";
static const char *const kf_ficheros[KF_N_CARAS] = {
    "Arial.ttf", "Arial Bold.ttf", "Arial Italic.ttf", "Arial Bold Italic.ttf",
    "Times New Roman.ttf", "Times New Roman Bold.ttf", "Times New Roman Italic.ttf",
    "Times New Roman Bold Italic.ttf", "Courier New.ttf", "Courier New Bold.ttf",
    "Courier New Italic.ttf", "Courier New Bold Italic.ttf"};
#else
/* En Linux y otros Unix cada distribución pone las fuentes en su carpeta y no todas traen las mismas familias. Estas
 * son, por orden de preferencia, las que sirven y las carpetas (bajo kf_dir_sistema) en que las instalan los
 * paquetes de Debian, Ubuntu, Fedora, RHEL, Amazon Linux, Arch, openSUSE y Alpine. Solo están las que tienen los
 * anchos de Helvetica, Times y Courier y un 'cmap' Unicode: a falta de todas ellas, las caras de reserva del motor
 * se parecen más a lo pedido que FreeFont o DejaVu, que tienen otros anchos. */
#if defined(_WIN32)
static const char *const kf_dir_sistema = "C:/Windows/Fonts";
#define KF_FAMILIA_WINDOWS {{"arial", "times", "cour"}, {"", "bd", "i", "bi"}, ".ttf", {"."}},
#else
static const char *const kf_dir_sistema = "/usr/share/fonts";
#define KF_FAMILIA_WINDOWS
#endif
enum { KF_MAX_CARPETAS = 16 };
static const struct {
    const char *nombre[3]; /* palo seco, con serifa y monoespaciada; NULL si va en otra fila */
    const char *estilo[4]; /* normal, negrita, cursiva y negrita cursiva: se añade al nombre */
    const char *ext;
    const char *carpeta[KF_MAX_CARPETAS]; /* hasta el primer NULL */
} kf_familias[] = {
    {{"LiberationSans", "LiberationSerif", "LiberationMono"},
     {"-Regular", "-Bold", "-Italic", "-BoldItalic"},
     ".ttf",
     {"liberation", "truetype/liberation", "truetype/liberation2", "liberation-sans", "liberation-serif",
      "liberation-mono", "liberation-sans-fonts", "liberation-serif-fonts", "liberation-mono-fonts", "truetype",
      "ttf-liberation"}},
    {{"Arimo", "Tinos", "Cousine"},
     {"-Regular", "-Bold", "-Italic", "-BoldItalic"},
     ".ttf",
     {"truetype/croscore", "croscore", "google-arimo-fonts", "google-tinos-fonts", "google-cousine-fonts",
      "truetype", "arimo", "noto", "texlive-arimo", "texlive-tinos"}},
    {{"NimbusSans", "NimbusRoman", "NimbusMonoPS"},
     {"-Regular", "-Bold", "-Italic", "-BoldItalic"},
     ".otf",
     {"opentype/urw-base35", "urw-base35", "gsfonts", "truetype", "font-urw-base35"}},
    {{"texgyreheros", "texgyretermes", "texgyrecursor"},
     {"-regular", "-bold", "-italic", "-bolditalic"},
     ".otf",
     {"../texmf/fonts/opentype/public/tex-gyre", "tex-gyre", "texlive-tex-gyre"}},
    KF_FAMILIA_WINDOWS
};
enum { KF_N_FAMILIAS = sizeof(kf_familias) / sizeof(kf_familias[0]) };
/* Dónde empieza la búsqueda de cada cara (familia * KF_MAX_CARPETAS + carpeta): en la que se abrió la última vez
 * en este proceso, o tras la última si no hubo ninguna. Así solo busca el primer documento que la necesita. */
static _Atomic int kf_desde[KF_N_CARAS];
#endif
#include "fuentes/kripta_fnt_reserva.inc"
#include "fuentes/kripta_cmaps.inc" /* CMap predefinidos de Adobe */

/* estructuras */
typedef struct kf_glifo {
    int n_ops, n_xy;
    float avance; /* unidades de glifo; < 0 si el programa no lo da */
    float x0, y0, x1, y1;
    int32_t coste;   /* pasos que costó construirla */
    uint32_t pagina; /* la última que la pagó (bp_cuenta.pagina), con __atomic */
    bool a_medias;   /* le faltó memoria: no se guarda, ni su contorno aplanado */
    const struct kf_plano *ultimo; /* el último contorno de la tabla de su programa que se ha usado, o NULL; con kf_prog.mu */
    uint8_t *ops;
    float *xy;
} kf_glifo;

/* Contorno de un glifo ya aplanado para una parte lineal de la matriz glifo -> usuario y una tolerancia
 * (clave): puntos sin la traslación, que se suma al ponerlo en la cadena. */
typedef struct kf_plano {
    int gid;
    double clave[5]; /* a, b, c, d, tolerancia */
    int n_pts, n_subs;
    bp_pt *pts;
    uint32_t *subs; /* número de puntos y bit de cerrado de cada subtrayecto, como bp_subpath */
    bp_kf_resumen res;
} kf_plano;

typedef struct kf_prog {
    int obj_num;
    unsigned reservas; /* bp_reserva_faltas al pedir el hueco */
    const uint8_t *datos;
    size_t n;
    bool proyectado; /* datos proyectados de un fichero (cara del sistema), no en el montón */
    bool sin_memoria; /* no se abrió porque faltó memoria */
    int cara;        /* la que se usa de una colección */
    kfp_fuente *fp;
    pthread_mutex_t mu;
    kf_glifo **g; /* n_glifos punteros; NULL = sin construir */
    uint8_t *caras; /* un bit por glifo del que ya se sabe que es caro; NULL si ninguno */
    int n_glifos;
    size_t bytes;
    kf_plano **planos; /* tabla abierta de cap_planos huecos (potencia de 2) */
    int n_planos, cap_planos;
    size_t bytes_planos;
    int memos; /* bp_kf_memo que apuntan aquí */
    struct bp_kf_cache *doc; /* la del documento */
    bp_cuenta *cuenta;       /* la del documento (bp_kf_cache.cuenta) */
    _Atomic size_t *glifos_doc; /* contornos guardados de todos los programas del documento, para el tope */
} kf_prog;
/* Lo que mide cuenta para kf_tope_total: si creciera, a un documento de miles de fuentes le cabrían menos. */
_Static_assert(sizeof(void *) != 8 || sizeof(kf_prog) == 128 + sizeof(pthread_mutex_t), "kf_prog cobra otra cosa");

/* Donde se lee un glifo y donde se aplana, antes de guardarlos con su tamaño justo. El documento se queda con uno; el hilo que lo
 * encuentra cogido usa otro. */
typedef struct kf_taller {
    kfp_contorno_t contorno;
    bp_path plano;
} kf_taller;

typedef struct kf_rango {
    uint32_t lo, hi, val; /* códigos lo..hi -> val, val + 1, ... */
    uint32_t orden; /* en que se añadió */
    uint8_t nbytes;
    bool largo; /* val no es un Unicode, sino el sitio de un texto (kripta_lectura.inc) */
} kf_rango;
#define KF_N_COLECCIONES 4
typedef struct kf_rangos {
    kf_rango *v; /* ordenados por (nbytes, lo) */
    int n, cap;
    bool falta; /* no hubo memoria para algún rango o para quitar los solapes */
} kf_rangos;
typedef struct kf_espacio {
    uint32_t lo, hi;
    uint8_t nbytes;
} kf_espacio;
typedef struct kf_ancho {
    uint32_t c0, c1;
    float w;
} kf_ancho;
typedef struct kf_vert { /* /W2: avance vertical y vector de posición, en em */
    uint32_t c0, c1;
    float w1, vx, vy;
} kf_vert;

struct bp_kf_fuente {
    kf_prog *prog;
    bool compuesta, vertical;
    bool sustituta; /* sin programa incrustado utilizable: se dibuja con una cara del sistema */
    bool estrechar; /* sustituta de otra familia: sus letras no pasan de los anchos del PDF (bp_kf_trazar) */
    bool la_suya;   /* la cara del sistema que se llama como pide el PDF */
    double fm[6]; /* espacio de glifo -> espacio de texto con em = 1 */
    /* simple */
    uint16_t gid[256];
    float ancho[256]; /* en em; < 0 = usar el avance del programa */
    /* compuesta */
    bool cmap_identidad;
    kf_espacio esp[KF_MAX_ESPACIOS];
    int n_esp;
    kf_rangos cmap;    /* código -> CID */
    kf_rangos notdef;  /* código -> CID de lo que no tiene pareja o glifo; val vale para todo el rango (9.7.6.3) */
    kf_rangos unicode; /* código -> Unicode (/ToUnicode), para la cara sustituta */
    bool sin_tablas;      /* el documento ya lleva KF_MAX_TABLAS de CMap predefinidos */
    bool con_tablas;      /* lleva alguno */
    bool unicode_por_cid; /* unicode va por CID y no por código (kf_unicode_de_cid) */
    bool unicode_prestado; /* unicode es de la caché del documento */
    uint8_t asia;         /* de una sustituta de Asia oriental: su escritura más 1; lo que su cara no tiene se busca en otras (kf_otra_cara) */
    uint8_t estilo_asia;  /* y la cara que pide el PDF (kf_cara), y 16 veces el estilo de kf_asia */
    bool sin_asia;        /* de Asia oriental, y el sistema no tiene cara para su escritura: se pregunta antes a quien da letras (kf_prog_pedido) */
    kf_rangos giro;       /* de una sustituta vertical con /ToUnicode: el Unicode de sus CID, por los que son de una forma vertical; prestado */
    uint8_t por_glifo;    /* de una sustituta: qué se hace con un código sin Unicode, KF_SIN_GLIFO y siguientes */
    int n_padre;          /* con un CMap predefinido: cuántos rangos de cmap son del CMap del que parte */
    uint16_t *c2g; /* /CIDToGIDMap en flujo */
    size_t n_c2g;
    bool por_charset; /* CID -> glifo por el charset del CFF */
    kf_ancho *anchos;
    int n_anchos;
    kf_vert *verts;
    int n_verts;
    double dw, dw2_vy, dw2_w1;
};

/* Índice de dispersión de claves de 64 bits (distintas de 0) a posiciones de una tabla: direccionamiento abierto
 * con sondeo lineal, a lo sumo medio lleno. Los diccionarios de fuente y los programas de un documento de
 * decenas de miles de páginas se buscan así en tiempo constante. */
typedef struct kf_indice {
    uint64_t *k;
    int *v;
    size_t cap; /* potencia de dos, o 0 */
    size_t n;
} kf_indice;

static inline size_t kf_indice_hueco(const kf_indice *t, uint64_t k) {
    size_t i = (size_t)((k * 0x9E3779B97F4A7C15ULL) >> 17) & (t->cap - 1);
    while (t->k[i] != 0 && t->k[i] != k) i = (i + 1) & (t->cap - 1);
    return i;
}

/* La posición guardada para k, o -1. */
static int kf_indice_buscar(const kf_indice *t, uint64_t k) {
    if (t->cap == 0) return -1;
    size_t i = kf_indice_hueco(t, k);
    return t->k[i] == k ? t->v[i] : -1;
}

/* Guarda k -> v (k no estaba); false sin memoria. */
static bool kf_indice_poner(kf_indice *t, uint64_t k, int v) {
    if (2 * (t->n + 1) > t->cap) {
        kf_indice nt = {NULL, NULL, t->cap ? 2 * t->cap : 64, 0};
        nt.k = (uint64_t *)calloc(nt.cap, sizeof(uint64_t));
        nt.v = (int *)malloc(nt.cap * sizeof(int));
        if (!nt.k || !nt.v) {
            free(nt.k);
            free(nt.v);
            return false;
        }
        for (size_t i = 0; i < t->cap; i++) {
            if (t->k[i] == 0) continue;
            size_t j = kf_indice_hueco(&nt, t->k[i]);
            nt.k[j] = t->k[i];
            nt.v[j] = t->v[i];
        }
        nt.n = t->n;
        free(t->k);
        free(t->v);
        *t = nt;
    }
    size_t i = kf_indice_hueco(t, k);
    t->k[i] = k;
    t->v[i] = v;
    t->n++;
    return true;
}

static void kf_indice_vaciar(kf_indice *t) {
    if (t->n > 0) memset(t->k, 0, t->cap * sizeof(*t->k));
    t->n = 0;
}

static void kf_indice_liberar(kf_indice *t) {
    free(t->k);
    free(t->v);
}

struct bp_kf_cache {
    pthread_mutex_t mu;
    bp_kf_fuente **ent;
    int n, cap;
    kf_indice ent_ind; /* clave -> posición en ent */
    kf_prog **progs;
    int n_progs, cap_progs;
    kf_indice prog_ind; /* número de objeto del flujo -> posición en progs */
    size_t bytes;
    size_t bytes_instr; /* lo que guardan, o guardarían, las fuentes que ejecutan instrucciones */
    kf_indice letras; /* letra que no tiene su cara -> en qué otra de Asia está y con qué glifo (kf_otra_cara) */
    uint8_t *sin_cara; /* un bit por letra: no está en ninguna cara de Asia */
    unsigned sin_letra; /* un bit por escritura: se ha dejado alguna letra suya sin dibujar (bp_missing_scripts) */
    unsigned latinas;  /* un bit por cara latina en la que ya se ha buscado alguna */
    struct kf_orden *orden[16]; /* las caras de Asia en las que se busca, por escritura y estilo (kf_letra_sitio) */
    const char *dir;  /* la carpeta de fuentes, para buscarlas */
    kf_rangos de_cid[KF_N_COLECCIONES]; /* CID -> Unicode de las colecciones de Adobe (kf_unicode_de_cid) */
    size_t tablas;     /* los de los CMap de las fuentes que llevan uno predefinido, que no cuentan en bytes */
    _Atomic size_t bytes_planos; /* los de todos los programas, para el tope */
    kf_taller *_Atomic taller;   /* el que no usa nadie, o NULL */
    _Atomic size_t bytes_glifos; /* contornos guardados, de todos los programas (KF_MAX_CACHE_DOC) */
    kf_prog *sistema[KF_N_CARAS]; /* caras del sistema ya abiertas (también están en progs) */
    bool sistema_probada[KF_N_CARAS];
    bp_kf_fuente *defecto; /* para un Tf sin fuente en los recursos */
    bool defecto_probada;
    unsigned defecto_falla; /* la última página (bp_reserva.pagina) a la que le ha faltado memoria para ella */
    kf_indice fallan[2];    /* lo que se quedó a medias en una página (kf_fallo) -> posición en ent ([0]) o en progs ([1]), o -1 */
    size_t medias;          /* bytes de eso, hasta KF_MAX_MEDIAS */
    size_t antes_bytes, antes_instr; /* bytes y bytes_instr antes del último kf_prog_nuevo */
    int faltas; /* veces que a la página no se le ha cargado algo por falta de memoria, hasta KF_MAX_FALTAS */
    bp_cuenta *cuenta; /* la del documento, para quien no está en una página (bp_cuenta_de) */
    struct kf_adelanto *ade; /* kripta_fuentes_adelantadas.inc; NULL si no hubo memoria */
};
/* La clave de una fuente que es un objeto. */
#define KF_CLAVE_REF(num) (0x8000000000000000ULL | (uint64_t)(uint32_t)(num))

#include "fuentes/kripta_fuentes_adelantadas.inc"

/* programas */
static void kf_soltar(const uint8_t *datos, size_t n, bool proyectado) {
    if (proyectado) bp_soltar_proyeccion(datos, n);
    else free((void *)datos);
}

static void kf_taller_liberar(kf_taller *t) {
    if (!t) return;
    kfp_contorno_liberar(&t->contorno);
    bp_path_free(&t->plano);
    free(t);
}

static kf_taller *kf_taller_tomar(struct bp_kf_cache *c) {
    kf_taller *t = atomic_exchange_explicit(&c->taller, NULL, memory_order_acquire);
    if (!t && (t = (kf_taller *)malloc(sizeof(*t)))) {
        kfp_contorno_ini(&t->contorno);
        bp_path_init(&t->plano);
    }
    return t;
}

static void kf_taller_dejar(struct bp_kf_cache *c, kf_taller *t) {
    enum { GUARDAR = 8192 }; /* elementos de cada lista; con más no se guarda */
    const bool grande = t->contorno.cap_xy > GUARDAR || t->contorno.cap_ops > GUARDAR || t->plano.pt_cap > GUARDAR || t->plano.sub_cap > GUARDAR;
    kf_taller_liberar(grande ? t : atomic_exchange_explicit(&c->taller, t, memory_order_acq_rel));
}

static void kf_planos_vaciar(kf_prog *p) {
    for (int i = 0; i < p->cap_planos; i++) free(p->planos[i]);
    atomic_fetch_sub_explicit(&p->doc->bytes_planos, p->bytes_planos, memory_order_relaxed);
    free(p->planos);
    p->planos = NULL;
    p->n_planos = p->cap_planos = 0;
    p->bytes_planos = 0;
}

static void kf_prog_liberar(kf_prog *p) {
    if (!p) return;
    if (p->g) {
        for (int i = 0; i < p->n_glifos; i++) free(p->g[i]);
        free(p->g);
        free(p->caras);
    }
    kf_planos_vaciar(p);
    kfp_cerrar(p->fp);
    kf_soltar(p->datos, p->n, p->proyectado);
    pthread_mutex_destroy(&p->mu);
    free(p);
}

/* Deja el hueco de un programa recién abierto como si no se hubiera abierto. */
static void kf_prog_vaciar(kf_prog *p) {
    kfp_cerrar(p->fp);
    kf_soltar(p->datos, p->n, p->proyectado);
    free(p->g);
    p->fp = NULL;
    p->datos = NULL;
    p->g = NULL;
    p->n = 0;
    p->n_glifos = 0;
}

/* Lo que se puede descodificar en total para las fuentes del documento (ver KF_MAX_TOTAL_BYTES). */
/* CMap predefinidos de un documento, de unos 0,3 MB por fuente; pasado el tope, las siguientes se leen como Identity. */
#define KF_MAX_TABLAS ((size_t)128 << 20)

static size_t kf_tope_total(const bp_doc *doc) {
    size_t t = doc->data_len < KF_MAX_TOTAL_TOPE / KF_TOTAL_POR_BYTE ? doc->data_len * KF_TOTAL_POR_BYTE
                                                                       : KF_MAX_TOTAL_TOPE;
    return t > KF_MAX_TOTAL_BYTES ? t : KF_MAX_TOTAL_BYTES;
}

/* Descodifica un flujo (programa, CMap, CIDToGIDMap) de hasta `tope` bytes. Lo descodificado cuenta para
 * kf_tope_total aunque luego no sirva: miles de flujos distintos que inflan hasta el tope y no son fuentes no
 * pueden descodificarse uno tras otro. */
static uint8_t *kf_leer_flujo(bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t tope, size_t *n_out) {
    *n_out = 0;
    if (!stm || stm->type != BP_VAL_STREAM || doc->kf->bytes >= kf_tope_total(doc)) return NULL;
    size_t off = stm->u.stream.data_off, len = stm->u.stream.data_len;
    if (off > doc->data_len || len > doc->data_len - off) return NULL;
    const bp_val *d = stm->u.stream.dict;
    bp_val *fil = d ? bp_dict_get_resolved(doc, arena, d, "Filter") : NULL;
    bp_val *dp = d ? bp_dict_get_resolved(doc, arena, d, "DecodeParms") : NULL;
    if (fil && fil->type == BP_VAL_ARRAY && fil->u.arr.len == 1) {
        fil = bp_resolve(doc, arena, fil->u.arr.items[0]);
        if (dp && dp->type == BP_VAL_ARRAY) dp = dp->u.arr.len == 1 ? bp_resolve(doc, arena, dp->u.arr.items[0]) : NULL;
    }
    bool pred = false;
    if (dp && dp->type == BP_VAL_DICT) pred = bp_val_int(bp_dict_get_resolved(doc, arena, dp, "Predictor"), 1) > 1;
    if (fil && fil->type == BP_VAL_NAME && !pred &&
        (strcmp(fil->u.str.s, "FlateDecode") == 0 || strcmp(fil->u.str.s, "Fl") == 0)) {
        uint8_t *todo = NULL;
        if ((doc->kf->ade && kf_ade_tomar(doc->kf->ade, off, len, &todo, n_out, tope - 1)) ||
            bp_flate_doc(doc, off, len, &todo, n_out, tope - 1)) { /* entero y sin fallos, que es lo normal */
            doc->kf->bytes += *n_out;
            return todo;
        }
        *n_out = 0;
        /* Flate en flujo: se corta en el tope en vez de inflar una bomba entera */
        bp_flate_stream *fs = bp_flate_stream_open(doc, off, len);
        if (!fs) return NULL;
        size_t cap = len * 3u + 4096u, n = 0;
        if (cap > tope) cap = tope;
        uint8_t *buf = (uint8_t *)malloc(cap ? cap : 1);
        bool eof = false, ok = buf != NULL;
        while (ok && !eof) {
            if (n == cap) {
                if (cap >= tope) {
                    ok = false;
                    break;
                }
                size_t nc = cap * 2u > tope ? tope : cap * 2u;
                uint8_t *nb = (uint8_t *)realloc(buf, nc);
                if (!nb) {
                    ok = false;
                    break;
                }
                buf = nb;
                cap = nc;
            }
            int64_t r = bp_flate_stream_read(fs, buf + n, cap - n, &eof);
            if (r < 0 || (r == 0 && !eof)) break; /* flujo truncado o corrupto: se usa lo que haya salido */
            n += (size_t)r;
        }
        bp_flate_stream_close(fs);
        doc->kf->bytes += n;
        if (!ok || n == 0) {
            free(buf);
            return NULL;
        }
        *n_out = n;
        return buf;
    }
    /* sin filtro, o filtros poco habituales en una fuente: se limita el tamaño de entrada */
    if (len > tope || (fil && len > ((size_t)4u << 20))) return NULL;
    size_t n = 0;
    uint8_t *buf = bp_decode_stream(doc, arena, stm, &n);
    if (!buf) return NULL;
    doc->kf->bytes += n;
    if (n == 0 || n > tope) {
        free(buf);
        return NULL;
    }
    *n_out = n;
    return buf;
}

/* Faltó memoria al cargar algo de la caché: queda apuntado en ella, y no en errno. */
static void kf_falta(struct bp_kf_cache *c) {
    errno = 0;
    if (c->faltas < KF_MAX_FALTAS) c->faltas++;
}

/* Lo que se queda a medias, o no se carga, por falta de memoria, vale para la página que lo pidió y no se vuelve a intentar en ella: cada
 * intento lo leería entero. Otra página no lo ve, y lo carga de nuevo. La clave lleva el número de la página. */
static uint64_t kf_fallan_clave(uint64_t clave) {
    const uint64_t k = clave ^ (uint64_t)bp_reserva_hilo.pagina << 33; /* las de los programas llegan al bit 32, y las de por nombre llevan el 63 */
    return k ? k : 1u;
}

/* ¿Le ha fallado ya a esta página? En *v, dónde está lo que hay, o -1. */
static bool kf_fallo(const kf_indice *t, uint64_t clave, int *v) {
    if (t->n == 0 || bp_reserva_hilo.pagina == 0) return false;
    const uint64_t k = kf_fallan_clave(clave);
    const size_t i = kf_indice_hueco(t, k);
    if (t->k[i] != k) return false;
    *v = t->v[i];
    return true;
}

static void kf_fallan_poner(struct bp_kf_cache *c, kf_indice *t, uint64_t clave, int v) {
    if (bp_reserva_hilo.pagina == 0) return;
    if (t->n >= 4096) kf_indice_vaciar(t);
    if (!kf_indice_poner(t, kf_fallan_clave(clave), v)) c->faltas = KF_MAX_FALTAS; /* ni para apuntarlo: la página no carga ninguna más */
}

/* ¿Se ha buscado ya el programa de esa clave? En *p, el que hay, o NULL. */
static bool kf_prog_ya(struct bp_kf_cache *c, uint64_t clave, kf_prog **p) {
    int i = kf_indice_buscar(&c->prog_ind, clave);
    if (i < 0) {
        if (!kf_fallo(&c->fallan[1], clave, &i)) return false;
        bp_reserva_falto(); /* la fuente que lo use también está a medias */
        if (i < 0) kf_falta(c);
    }
    *p = i >= 0 && c->progs[i]->fp ? c->progs[i] : NULL;
    return true;
}

/* Hueco nuevo en la lista de programas del documento (obj_num 0: no viene de un flujo). Quien lo pide acaba con kf_prog_acabar. */
static kf_prog *kf_prog_nuevo(struct bp_kf_cache *c, int obj_num) {
    if (c->n_progs >= INT32_MAX / 2) return NULL;
    if (c->faltas >= KF_MAX_FALTAS) {
        bp_reserva_falto();
        return NULL;
    }
    if (c->n_progs >= c->cap_progs) {
        int nc = c->cap_progs ? c->cap_progs * 2 : 16;
        kf_prog **np = (kf_prog **)realloc(c->progs, (size_t)nc * sizeof(*np));
        if (!np) {
            kf_falta(c);
            return NULL;
        }
        c->progs = np;
        c->cap_progs = nc;
    }
    kf_prog *p = (kf_prog *)calloc(1, sizeof(kf_prog));
    if (!p) {
        kf_falta(c);
        return NULL;
    }
    p->obj_num = obj_num;
    p->doc = c;
    p->reservas = bp_reserva_faltas();
    pthread_mutex_init(&p->mu, NULL);
    c->antes_bytes = c->bytes;
    c->antes_instr = c->bytes_instr;
    c->bytes += sizeof(kf_prog);
    c->progs[c->n_progs++] = p;
    return p;
}

/* p no se abre por falta de memoria. */
static void kf_prog_falto(kf_prog *p) { p->sin_memoria = true; }

/* Lo que pide memoria al buscar un programa va entre errno = 0 y esto. */
static void kf_prog_mirar_memoria(kf_prog *p) {
    if (errno == ENOMEM) kf_prog_falto(p);
}

/* Acaba la búsqueda que empezó con kf_prog_nuevo: el resultado se apunta en `clave` (0: en ningún sitio), también que no lo hay, para
 * no buscarlo otra vez. Si lo que faltó fue memoria, o si se abrió con alguna reserva fallida, vale solo para esta página (kf_fallo), y no
 * suma en bytes: otra lo volverá a leer y a contar. Devuelve p, o NULL. */
static kf_prog *kf_prog_acabar(struct bp_kf_cache *c, kf_prog *p, uint64_t clave) {
    const bool a_medias = p->sin_memoria || bp_reserva_faltas() != p->reservas;
    if (!a_medias) {
        if (clave && !kf_indice_poner(&c->prog_ind, clave, c->n_progs - 1)) kf_fallan_poner(c, &c->fallan[1], clave, c->n_progs - 1);
        return p->fp ? p : NULL;
    }
    c->bytes = c->antes_bytes;
    c->bytes_instr = c->antes_instr;
    const size_t suyo = sizeof(kf_prog) + (p->proyectado ? 0u : p->n) + (size_t)p->n_glifos * sizeof(kf_glifo *);
    if (!p->sin_memoria && c->medias + suyo <= KF_MAX_MEDIAS) {
        c->medias += suyo;
        if (clave) kf_fallan_poner(c, &c->fallan[1], clave, c->n_progs - 1);
        return p->fp ? p : NULL;
    }
    kf_falta(c);
    bp_reserva_falto(); /* una proyección que no cabe no se cuenta sola */
    if (clave) kf_fallan_poner(c, &c->fallan[1], clave, -1);
    c->n_progs--; /* es el último */
    kf_prog_liberar(p);
    return NULL;
}

/* Abre el programa (se queda con `datos`). NULL si no se reconoce o falta memoria (p->sin_memoria). */
static kf_prog *kf_prog_abrir(struct bp_kf_cache *c, kf_prog *p, const uint8_t *datos, size_t n, bool proyectado,
                              int pista) {
    if (!datos) return NULL;
    errno = 0;
    kfp_fuente *fp = kfp_abrir_cara(datos, n, pista, p->cara);
    if (!fp) {
        kf_prog_mirar_memoria(p);
        kf_soltar(datos, n, proyectado);
        return NULL;
    }
    p->cuenta = c->cuenta;
    p->glifos_doc = &c->bytes_glifos;
    int ng = kfp_n_glifos(fp);
    p->g = (kf_glifo **)calloc((size_t)ng, sizeof(kf_glifo *));
    if (!p->g) {
        kf_prog_falto(p);
        kfp_cerrar(fp);
        kf_soltar(datos, n, proyectado);
        return NULL;
    }
    p->datos = datos;
    p->n = n;
    p->proyectado = proyectado;
    p->fp = fp;
    /* Lo que guardan las que ejecutan instrucciones, desde ya: que quepan no puede depender de cuáles se hayan usado. Lo que cabe en
     * KF_LIBRE_INSTRUCCIONES no quita sitio a las demás. */
    const size_t mem = kfp_memoria(fp), libre = c->bytes_instr < KF_LIBRE_INSTRUCCIONES ? KF_LIBRE_INSTRUCCIONES - c->bytes_instr : 0u;
    c->bytes_instr += mem;
    c->bytes += mem > libre ? mem - libre : 0u;
    p->n_glifos = ng;
    return p;
}

static kf_prog *kf_prog_de(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *stm, int pista) {
    int num = stm->u.stream.obj_num;
    kf_prog *p;
    if (num > 0 && kf_prog_ya(c, (uint64_t)num, &p)) return p;
    p = kf_prog_nuevo(c, num);
    if (!p) return NULL;
    size_t n = 0;
    errno = 0;
    uint8_t *datos = kf_leer_flujo(doc, arena, stm, KF_MAX_PROG_BYTES, &n);
    if (!datos) kf_prog_mirar_memoria(p);
    kf_prog_abrir(c, p, datos, n, false, pista);
    if (!p->fp && bp_cuenta_perdida(doc)) kf_prog_falto(p); /* el fichero ha encogido: puede que sí haya programa */
    return kf_prog_acabar(c, p, num > 0 ? (uint64_t)num : 0u);
}

/* El fichero `ruta` abierto en el hueco p, o NULL. Proyectado y no leído: de casi 1 MB solo se tocan las tablas y los glifos usados. */
static kf_prog *kf_prog_fichero(struct bp_kf_cache *c, kf_prog *p, const char *ruta, size_t tope) {
    size_t n = 0;
    errno = 0;
    const uint8_t *datos = bp_proyectar_lectura(ruta, tope, &n);
    if (!datos) kf_prog_mirar_memoria(p);
    return kf_prog_abrir(c, p, datos, n, true, KFP_PISTA_SFNT);
}

/* Una página paga los pasos de una letra cara (KF_CARA) la primera vez que la usa, esté ya guardada o no, y una textura que la lleve
 * vale solo en ella (bp_cupo.usos): así, las que le caben no dependen de lo que se haya dibujado antes. Las demás solo se pagan al
 * construirlas, de otra bolsa (bp_cuenta.baratas) en la que caben más de 100.000. true si la letra de clave k ya está pagada; con apuntar, desde ahora lo está. */
static bool kf_pagada(bp_cuenta *c, uint64_t k, bool apuntar) {
    if (apuntar && 2u * (c->n_letras + 1u) > c->cap_letras) {
        const uint32_t cap = c->cap_letras ? 2u * c->cap_letras : 256u;
        uint64_t *v = (uint64_t *)calloc(cap, sizeof(*v));
        if (!v) return false; /* si se vuelve a preguntar por ella, se paga otra vez */
        for (uint32_t i = 0; i < c->cap_letras; i++) {
            if (!c->letras[i]) continue;
            uint32_t h = (uint32_t)(c->letras[i] * 0x9E3779B97F4A7C15u >> 32) & (cap - 1u);
            while (v[h]) h = (h + 1u) & (cap - 1u);
            v[h] = c->letras[i];
        }
        free(c->letras);
        c->letras = v;
        c->cap_letras = cap;
    }
    if (c->cap_letras == 0u) return false;
    uint32_t h = (uint32_t)(k * 0x9E3779B97F4A7C15u >> 32) & (c->cap_letras - 1u);
    for (; c->letras[h]; h = (h + 1u) & (c->cap_letras - 1u))
        if (c->letras[h] == k) return true;
    if (apuntar) {
        c->letras[h] = k;
        c->n_letras++;
    }
    return false;
}

/* Lo que cuesta preparar una fuente que ejecuta instrucciones (kfp_preparar) se paga como una letra cara más, y las suyas lo son
 * todas. false si a la página no le quedan pasos. */
static bool kf_preparar(const kf_prog *p, bp_cuenta *cuenta, bool lleva) {
    const uint64_t clave = (uint64_t)(uintptr_t)p;
    if (!kfp_se_prepara(p->fp) || (lleva && kf_pagada(cuenta, clave, false))) return true;
    if (__atomic_load_n(&cuenta->pasos, __ATOMIC_RELAXED) <= 0) return false;
    bool ahora;
    const long pasos = kfp_preparar(p->fp, &ahora);
    if (lleva || ahora) __atomic_sub_fetch(&cuenta->pasos, pasos, __ATOMIC_RELAXED);
    if (lleva) (void)kf_pagada(cuenta, clave, true);
    return true;
}

/* El glifo `gid` ya construido, con p->mu tomado. Si la caché del programa está llena, o faltó memoria y puede estar a medias,
 * devuelve uno temporal (*temporal). NULL si a la página no le quedan pasos para él. */
static kf_glifo *kf_glifo_de(kf_prog *p, int gid, bool *temporal) {
    *temporal = false;
    if (gid < 0 || gid >= p->n_glifos) return NULL;
    kf_glifo *g = p->g[gid];
    bp_cuenta *const cuenta = bp_cuenta_hilo ? bp_cuenta_hilo : p->cuenta; /* la del documento no lleva letras: paga al construir */
    const bool lleva = cuenta != p->cuenta;
    if (g && (!lleva || g->coste <= KF_CARA)) return g;
    const uint64_t clave = (uint64_t)(uintptr_t)&p->g[gid];
    const bool pagada = lleva && ((g && __atomic_load_n(&g->pagina, __ATOMIC_RELAXED) == cuenta->pagina) || kf_pagada(cuenta, clave, false));
    if (!pagada && !kf_preparar(p, cuenta, lleva)) {
        bp_cupo.usos++;
        return NULL;
    }
    const bool puede = pagada || __atomic_load_n(&cuenta->pasos, __ATOMIC_RELAXED) > 0;
    if (g) {
        bp_cupo.usos++;
        if (!puede) return NULL;
        if (!pagada) {
            __atomic_sub_fetch(&cuenta->pasos, g->coste, __ATOMIC_RELAXED);
            (void)kf_pagada(cuenta, clave, true);
        }
        __atomic_store_n(&g->pagina, cuenta->pagina, __ATOMIC_RELAXED);
        return g;
    }
    const bool sabida = p->caras && (p->caras[gid >> 3] >> (gid & 7) & 1);
    const bool hay_baratas = __atomic_load_n(&cuenta->baratas, __ATOMIC_RELAXED) > 0;
    /* ni probarla; las de una fuente que ejecuta instrucciones son todas caras */
    if (!hay_baratas ? __atomic_load_n(&cuenta->pasos, __ATOMIC_RELAXED) <= 0 : !puede && (sabida || kfp_se_prepara(p->fp))) {
        bp_cupo.usos++;
        return NULL;
    }
    const unsigned reservas = bp_reserva_faltas();
    kf_taller *const taller = kf_taller_tomar(p->doc);
    if (!taller) return NULL;
    kfp_contorno_t *const co = &taller->contorno;
    kfp_contorno_vaciar(co);
    double av = -1.0;
    long quedan = 1;
    kfp_presupuesto(p->fp, &quedan, puede ? 0 : KF_CARA); /* con pasos, una letra empezada se acaba; sin ellos, solo si es barata */
    (void)kfp_contorno(p->fp, gid, co, &av);
    kfp_presupuesto(p->fp, NULL, 0);
    const long coste = kfp_se_prepara(p->fp) && 1 - quedan <= KF_CARA ? KF_CARA + 1 : 1 - quedan;
    const bool cara = coste > KF_CARA, a_medias = bp_reserva_faltas() != reservas;
    if (cara && !a_medias) {
        bp_cupo.usos++;
        if (!p->caras) p->caras = (uint8_t *)calloc((size_t)p->n_glifos / 8u + 1u, 1);
        if (p->caras) p->caras[gid >> 3] |= (uint8_t)(1u << (gid & 7));
    }
    if (cara && !puede) {
        __atomic_sub_fetch(&cuenta->baratas, coste, __ATOMIC_RELAXED);
        kf_taller_dejar(p->doc, taller);
        return NULL;
    }
    size_t bytes = sizeof(kf_glifo) + (size_t)co->n_ops + (size_t)co->n_xy * sizeof(float);
    g = (kf_glifo *)malloc(bytes);
    bytes -= sizeof(g->ultimo); /* no cuenta: de cuántas quepan depende lo que paga la página */
    if (g) {
        g->n_ops = co->n_ops;
        g->n_xy = co->n_xy;
        g->avance = (float)av;
        g->coste = (int32_t)coste;
        g->pagina = cuenta->pagina;
        g->a_medias = a_medias;
        g->ultimo = NULL;
        g->xy = (float *)(g + 1);
        g->ops = (uint8_t *)(g->xy + co->n_xy);
        if (co->n_xy) memcpy(g->xy, co->xy, (size_t)co->n_xy * sizeof(float));
        if (co->n_ops) memcpy(g->ops, co->ops, (size_t)co->n_ops);
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        for (int i = 0; i + 1 < co->n_xy; i += 2) {
            float x = co->xy[i], y = co->xy[i + 1];
            if (i == 0) {
                x0 = x1 = x;
                y0 = y1 = y;
            } else {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
        g->x0 = x0;
        g->y0 = y0;
        g->x1 = x1;
        g->y1 = y1;
        bool guarda = !a_medias && p->bytes + bytes <= KF_MAX_CACHE_GLIFOS;
        if (guarda &&
            atomic_fetch_add_explicit(p->glifos_doc, bytes, memory_order_relaxed) + bytes > KF_MAX_CACHE_DOC) {
            atomic_fetch_sub_explicit(p->glifos_doc, bytes, memory_order_relaxed);
            guarda = false;
        }
        if (guarda) {
            __atomic_store_n(&p->g[gid], g, __ATOMIC_RELEASE); /* bp_kf_memo lo lee sin el cerrojo */
            p->bytes += bytes;
        } else {
            *temporal = true;
        }
    }
    /* Se paga siempre, también si es una que ya estaba y se ha soltado (bp_trim_caches). */
    __atomic_sub_fetch((cara && !pagada) || !hay_baratas ? &cuenta->pasos : &cuenta->baratas, coste, __ATOMIC_RELAXED);
    if (cara && lleva && !pagada && g && !*temporal) (void)kf_pagada(cuenta, clave, true);
    kf_taller_dejar(p->doc, taller);
    return g;
}

/* CMap */
typedef struct kf_lex {
    const uint8_t *p, *e;
    int tipo; /* 0 fin, 1 hex, 2 entero, 3 nombre, 4 palabra, 5 otro */
    uint32_t val;
    int nbytes;
    const uint8_t *s;
    size_t n;
} kf_lex;

static inline bool kf_ws(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0; }
static inline bool kf_del(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

static void kf_lex_sig(kf_lex *l) {
    const uint8_t *p = l->p, *e = l->e;
    for (;;) {
        while (p < e && kf_ws(*p)) p++;
        if (p < e && *p == '%') {
            while (p < e && *p != '\n' && *p != '\r') p++;
            continue;
        }
        break;
    }
    if (p >= e) {
        l->p = e;
        l->tipo = 0;
        return;
    }
    l->s = p;
    int c = *p;
    if (c == '<' && !(p + 1 < e && p[1] == '<')) {
        uint32_t v = 0;
        int nd = 0;
        p++;
        while (p < e && *p != '>') {
            int d = -1, ch = *p++;
            if (ch >= '0' && ch <= '9') d = ch - '0';
            else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
            if (d >= 0) {
                if (nd < 8) v = (v << 4) | (uint32_t)d;
                nd++;
            }
        }
        if (p < e) p++;
        if (nd & 1) {
            if (nd < 8) v <<= 4;
            nd++;
        }
        l->tipo = 1;
        l->val = v;
        l->nbytes = nd / 2;
    } else if (c == '/') {
        p++;
        while (p < e && !kf_ws(*p) && !kf_del(*p)) p++;
        l->tipo = 3;
    } else if (c == '(') {
        int prof = 0;
        while (p < e) {
            if (*p == '\\' && p + 1 < e) p++;
            else if (*p == '(') prof++;
            else if (*p == ')' && --prof == 0) {
                p++;
                break;
            }
            p++;
        }
        l->tipo = 5;
    } else if (kf_del(c)) {
        p++;
        if ((c == '<' || c == '>') && p < e && *p == (uint8_t)c) p++;
        l->tipo = 5;
    } else {
        const uint8_t *s = p;
        while (p < e && !kf_ws(*p) && !kf_del(*p)) p++;
        bool num = true;
        uint32_t v = 0;
        for (const uint8_t *q = s; q < p; q++) {
            if (*q < '0' || *q > '9' || q - s > 9) {
                num = false;
                break;
            }
            v = v * 10u + (uint32_t)(*q - '0');
        }
        l->tipo = num ? 2 : 4;
        l->val = v;
    }
    l->n = (size_t)(p - l->s);
    l->p = p;
}
static inline bool kf_lex_es(const kf_lex *l, const char *s) {
    return l->tipo == 4 && strlen(s) == l->n && memcmp(l->s, s, l->n) == 0;
}

static int kf_cmp_rango(const void *a, const void *b) {
    const kf_rango *x = (const kf_rango *)a, *y = (const kf_rango *)b;
    if (x->nbytes != y->nbytes) return x->nbytes < y->nbytes ? -1 : 1;
    if (x->lo != y->lo) return x->lo < y->lo ? -1 : 1;
    return x->orden < y->orden ? -1 : (x->orden > y->orden ? 1 : 0);
}
/* Los pone por (nbytes, lo) sin cambiar el orden de los que empatan, que es como los deja kf_cmp_rango: una pasada por
 * cada octeto de la clave que cambie. Los CMap de Adobe traen miles y sus CID casi nunca pasan de dos octetos. */
static bool kf_rangos_por_octetos(kf_rangos *t) {
    kf_rango *a = t->v, *b = (kf_rango *)malloc((size_t)t->cap * sizeof(kf_rango));
    if (!b) return false;
    uint32_t dif = 0, difn = 0;
    for (int i = 1; i < t->n; i++) {
        dif |= a[i].lo ^ a[0].lo;
        difn |= (uint32_t)(a[i].nbytes ^ a[0].nbytes);
    }
    for (int k = 0; k < 5; k++) {
        if (!((k < 4 ? dif >> (8 * k) : difn) & 255u)) continue;
        uint32_t en[256] = {0};
        for (int i = 0; i < t->n; i++) en[k < 4 ? (a[i].lo >> (8 * k)) & 255u : a[i].nbytes]++;
        for (uint32_t j = 0, suma = 0; j < 256; j++) {
            const uint32_t n = en[j];
            en[j] = suma;
            suma += n;
        }
        for (int i = 0; i < t->n; i++) b[en[k < 4 ? (a[i].lo >> (8 * k)) & 255u : a[i].nbytes]++] = a[i];
        kf_rango *const c = a;
        a = b;
        b = c;
    }
    free(b);
    t->v = a;
    return true;
}


/* Deja t ordenada y sin solapes: donde coinciden varios rangos manda el último que se añadió, que es el que cambia lo que
 * trae /UseCMap (9.7.5.4). Los de `fijo` dan el mismo valor a todos sus códigos. */
static void kf_rangos_ordenar(kf_rangos *t, bool fijo) {
    bool ordenados = true, solapan = false;
    for (int i = 0; i < t->n; i++) t->v[i].orden = (uint32_t)i;
    for (int i = 1; i < t->n && ordenados; i++) ordenados = kf_cmp_rango(&t->v[i - 1], &t->v[i]) < 0;
    if (!ordenados && !(t->n > 64 && kf_rangos_por_octetos(t))) qsort(t->v, (size_t)t->n, sizeof(kf_rango), kf_cmp_rango);
    for (int i = 1; i < t->n && !solapan; i++) solapan = t->v[i].nbytes == t->v[i - 1].nbytes && t->v[i].lo <= t->v[i - 1].hi;
    if (!solapan) return;
    /* un barrido: los rangos que cubren el código p, en un montón con el último añadido arriba. Cada trozo acaba con su
     * rango o donde empieza otro: son menos del doble. */
    kf_rango *r = (kf_rango *)malloc((size_t)t->n * 2u * sizeof(kf_rango));
    int *m = (int *)malloc((size_t)t->n * sizeof(int));
    int nr = 0, nm = 0, i = 0;
    uint64_t p = 0;
    if (!r || !m) {
        free(r);
        free(m);
        t->falta = true;
        return;
    }
    while (i < t->n || nm > 0) {
        if (nm == 0) p = t->v[i].lo;
        const int nb = nm > 0 ? t->v[m[0]].nbytes : t->v[i].nbytes;
        for (; i < t->n && t->v[i].nbytes == nb && t->v[i].lo <= p; i++) {
            int k = nm++;
            for (; k > 0 && t->v[m[(k - 1) / 2]].orden < t->v[i].orden; k = (k - 1) / 2) m[k] = m[(k - 1) / 2];
            m[k] = i;
        }
        const kf_rango q = t->v[m[0]];
        if (q.hi >= p) {
            uint64_t fin = q.hi;
            if (i < t->n && t->v[i].nbytes == nb && t->v[i].lo <= fin) fin = (uint64_t)t->v[i].lo - 1u;
            r[nr] = q;
            r[nr].lo = (uint32_t)p;
            r[nr].hi = (uint32_t)fin;
            if (!fijo) r[nr].val += (uint32_t)(p - q.lo);
            nr++;
            p = fin + 1u;
            if (fin < q.hi) continue; /* empieza otro */
        }
        const int u = m[--nm]; /* el de arriba ya no cubre p */
        int k = 0;
        for (int h; (h = 2 * k + 1) < nm; k = h) {
            if (h + 1 < nm && t->v[m[h + 1]].orden > t->v[m[h]].orden) h++;
            if (t->v[u].orden > t->v[m[h]].orden) break;
            m[k] = m[h];
        }
        if (nm > 0) m[k] = u;
    }
    free(m);
    free(t->v);
    t->v = r;
    t->cap = 2 * t->n;
    t->n = nr;
}

static bool kf_rango_mas(kf_rangos *t, uint32_t lo, uint32_t hi, uint32_t val, int nb) {
    if (t->n >= KF_MAX_RANGOS || hi < lo || nb < 1 || nb > 4) return false;
    if (t->n >= t->cap) {
        int nc = t->cap ? t->cap * 2 : 64;
        kf_rango *np = (kf_rango *)realloc(t->v, (size_t)nc * sizeof(kf_rango));
        if (!np) {
            t->falta = true;
            return false;
        }
        t->v = np;
        t->cap = nc;
    }
    kf_rango *r = &t->v[t->n++];
    r->lo = lo;
    r->hi = hi;
    r->val = val;
    r->nbytes = (uint8_t)nb;
    r->largo = false;
    return true;
}

/* El rango del código `cod` de `nb` bytes en la tabla ordenada; NULL si ninguno lo cubre. */
static const kf_rango *kf_rango_de(const kf_rangos *t, uint32_t cod, int nb) {
    int lo = 0, hi = t->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        const kf_rango *r = &t->v[mid];
        if (r->nbytes < nb || (r->nbytes == nb && r->hi < cod)) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= t->n) return NULL;
    const kf_rango *r = &t->v[lo];
    return r->nbytes != nb || cod < r->lo || cod > r->hi ? NULL : r;
}

/* Su valor; false si ningún rango lo cubre. */
static bool kf_rango_buscar(const kf_rangos *t, uint32_t cod, int nb, uint32_t *val) {
    const kf_rango *r = kf_rango_de(t, cod, nb);
    if (!r) return false;
    uint64_t v = (uint64_t)r->val + (cod - r->lo);
    *val = v <= 0xFFFFFFFFu ? (uint32_t)v : 0;
    return true;
}

/* Primer carácter de un destino de /ToUnicode (UTF-16BE en hexadecimal; se queda con el primero de una
 * ligadura). 0 si no es válido. */
static uint32_t kf_utf16_primero(const kf_lex *l) {
    if (l->nbytes <= 1) return l->nbytes == 1 ? l->val : 0;
    int nb = l->nbytes < 4 ? l->nbytes : 4;
    uint32_t u = (l->val >> (8 * (nb - 2))) & 0xFFFFu;
    if (u >= 0xD800 && u <= 0xDBFF) {
        if (nb < 4) return 0;
        uint32_t b = l->val & 0xFFFFu;
        return (b >= 0xDC00 && b <= 0xDFFF) ? 0x10000u + ((u - 0xD800u) << 10) + (b - 0xDC00u) : 0;
    }
    return u;
}

/* Un rango de códigos (9.7.6.2). */
static void kf_espacio_mas(bp_kf_fuente *f, uint32_t lo, uint32_t hi, int nb) {
    if (f->n_esp < KF_MAX_ESPACIOS && nb >= 1 && nb <= 4 && hi >= lo) f->esp[f->n_esp++] = (kf_espacio){lo, hi, (uint8_t)nb};
}

/* El siguiente número de una tabla de kripta_cmaps.inc; al final, ceros. */
static uint64_t kf_tabla_num64(const uint8_t **p, const uint8_t *e) {
    uint64_t v = 0;
    for (unsigned corre = 0; *p < e; corre += 7) {
        const uint8_t b = *(*p)++;
        if (corre < 63) v |= (uint64_t)(b & 127u) << corre;
        if (b < 128) break;
    }
    return v;
}
static inline uint32_t kf_tabla_num(const uint8_t **p, const uint8_t *e) { return (uint32_t)kf_tabla_num64(p, e); }
/* Una diferencia, con su signo en el bit bajo: se suma sin él, módulo 2^32. */
static inline uint32_t kf_tabla_signo(const uint8_t **p, const uint8_t *e) {
    const uint64_t v = kf_tabla_num64(p, e);
    return v & 1u ? ~(uint32_t)(v >> 1) : (uint32_t)(v >> 1);
}

/* En la web las tablas grandes no van dentro del programa: su sitio está a cero hasta que se lee su fichero, la primera vez que hacen
 * falta. Ninguna empieza por cero. false si no se puede. */
static inline bool kf_traer(const char *que, int i, const uint8_t *datos, size_t n) {
    if (datos[0]) return true;
    char ruta[40];
    snprintf(ruta, sizeof(ruta), "/letras/%s-%d.bin", que, i);
    size_t hay = 0;
    const uint8_t *f = bp_proyectar_lectura(ruta, n, &hay);
    if (f && hay == n) memcpy((uint8_t *)(uintptr_t)datos, f, n);
    bp_soltar_proyeccion(f, hay);
    return datos[0] != 0;
}

/* Añade a f la tabla i de kf_cmaps, detrás de la del CMap del que parte. El formato está en el guion generar_cmaps de tools. */
static bool kf_cmap_tabla(bp_kf_fuente *f, size_t i) {
    if (f->sin_tablas) return false;
    uint8_t *d = NULL;
    size_t n = 0;
    if (KRIPTA_WEB && !kf_traer("cmap", (int)i, kf_cmaps[i].datos, kf_cmaps[i].n)) {
        f->cmap.falta = true;
        return false;
    }
    if (bp_flate_decompress(kf_cmaps[i].datos, kf_cmaps[i].n, &d, &n, kf_cmaps[i].entero) != 0 || n != kf_cmaps[i].entero) {
        free(d);
        f->cmap.falta = true;
        return false;
    }
    const uint8_t *p = d, *const e = d + n;
    const bool vertical = kf_tabla_num(&p, e) == 1;
    const uint32_t padre = kf_tabla_num(&p, e);
    f->con_tablas = true;
    bool bien = padre == 0 || (padre - 1 != i && kf_cmap_tabla(f, padre - 1));
    f->n_padre = f->cmap.n;
    f->vertical = vertical;
    for (uint32_t k = kf_tabla_num(&p, e); k > 0; k--) {
        const uint32_t nb = kf_tabla_num(&p, e), lo = kf_tabla_num(&p, e), hi = kf_tabla_num(&p, e);
        kf_espacio_mas(f, lo, hi, (int)nb);
    }
    for (uint32_t k = kf_tabla_num(&p, e); k > 0; k--) {
        const uint32_t nb = kf_tabla_num(&p, e), lo = kf_tabla_num(&p, e), hi = kf_tabla_num(&p, e), cid = kf_tabla_num(&p, e);
        bien = kf_rango_mas(&f->notdef, lo, hi, cid, (int)nb) && bien;
    }
    uint32_t de[4], total = 0;
    for (int nb = 0; nb < 4; nb++) total += de[nb] = kf_tabla_num(&p, e);
    /* tres listas seguidas: dónde empieza cada rango, cuánto mide y su CID */
    const uint8_t *largo = p, *cid;
    for (uint32_t k = 0; k < total; k++) (void)kf_tabla_num(&largo, e);
    cid = largo;
    for (uint32_t k = 0; k < total; k++) (void)kf_tabla_num(&cid, e);
    uint32_t fin = 0, v = 0;
    for (int nb = 0; nb < 4; nb++) {
        for (uint32_t k = 0; k < de[nb]; k++) {
            const uint32_t lo = fin + kf_tabla_signo(&p, e);
            fin = lo + kf_tabla_num(&largo, e);
            v += kf_tabla_signo(&cid, e);
            bien = kf_rango_mas(&f->cmap, lo, fin, v, nb + 1) && bien;
            v += fin - lo;
        }
    }
    free(d);
    return bien;
}

/* Añade a f el CMap predefinido con ese nombre (9.7.5.2); false si no es ninguno de la tabla 118. */
static bool kf_cmap_predefinido(bp_kf_fuente *f, const char *nombre, size_t n) {
    if (n == 10 && memcmp(nombre, "Identity-", 9) == 0 && (nombre[9] == 'H' || nombre[9] == 'V')) {
        kf_espacio_mas(f, 0, 0xFFFF, 2);
        f->vertical = nombre[9] == 'V';
        return kf_rango_mas(&f->cmap, 0, 0xFFFF, 0, 2);
    }
    for (size_t i = 0; i < sizeof(kf_cmaps) / sizeof(kf_cmaps[0]); i++) {
        if (strlen(kf_cmaps[i].nombre) == n && memcmp(kf_cmaps[i].nombre, nombre, n) == 0) return kf_cmap_tabla(f, i);
    }
    return false;
}

/* Quien da letras: bp_set_font_source, más abajo. */
static _Atomic(bp_font_source_fn) kf_dar;
static inline bool kf_hay_quien_de(void) { return atomic_load_explicit(&kf_dar, memory_order_acquire) != NULL; }

/* Para la cara sustituta de una fuente sin /ToUnicode: el Unicode de los CID de la colección `orden` de Adobe (9.7.3),
 * que es el CMap que va de UTF-16 a CID al revés; el vertical, que parte del horizontal y trae además los CID de las formas
 * verticales. Los de media anchura (letras latinas, cifras y silabario) no están en él: son los códigos de un byte del CMap de
 * Windows de esa colección. Tampoco los que UTF-16 cambió por otra forma de la misma letra, como las comillas japonesas de ancho
 * completo: ésos los da el de UCS-2. Y de los caracteres con el mismo CID, los radicales sueltos y los de uso privado solo valen si no
 * hay otro: pocas caras los llevan. En f->unicode, ya ordenado y con los CID por códigos de 4 bytes; con KF_GIRA, los de una forma
 * vertical. Solo depende de la colección, no de si la fuente escribe en vertical: es de `hechas`, la caché del documento, y lo
 * comparten todas las fuentes de la colección. Si falta memoria y sale a medias, es solo de esta fuente. */
#define KF_GIRA 0x80000000u
static void kf_unicode_de_cid(kf_rangos hechas[KF_N_COLECCIONES], bp_kf_fuente *f, const bp_val *orden) {
    static const char *const de[KF_N_COLECCIONES][4] = {{"Japan1", "UniJIS-UCS2-H", "90ms-RKSJ-H", "UniJIS-UTF16-V"},
                                                        {"GB1", "UniGB-UCS2-H", "GBK-EUC-H", "UniGB-UTF16-V"},
                                                        {"CNS1", "UniCNS-UCS2-H", "ETen-B5-H", "UniCNS-UTF16-V"},
                                                        {"Korea1", "UniKS-UCS2-H", "KSCms-UHC-HW-H", "UniKS-UTF16-V"}};
    size_t k = 0;
    if (!orden || orden->type != BP_VAL_STR || f->sin_tablas) return;
    while (k < KF_N_COLECCIONES && (orden->u.str.len != strlen(de[k][0]) || memcmp(orden->u.str.s, de[k][0], orden->u.str.len) != 0)) k++;
    if (k == KF_N_COLECCIONES) return;
    for (int paso = 1; !hechas[k].v && paso < 4; paso++) { /* de dos caracteres con el mismo CID, el primero de UTF-16: se añade el último */
        bp_kf_fuente *g = (bp_kf_fuente *)calloc(1, sizeof(*g));
        if (!g) {
            f->unicode.falta = true;
            break;
        }
        const bool hay = kf_cmap_predefinido(g, de[k][paso], strlen(de[k][paso]));
        if (!hay) f->unicode.falta = true;
        for (int j = hay ? 2 * g->cmap.n - 1 : -1; j >= 0; j--) { /* dos vueltas: antes, los que ceden */
            const kf_rango *r = &g->cmap.v[j % g->cmap.n];
            uint32_t u = r->lo;
            if (((u >= 0x2E80 && u < 0x2FE0) || (u >= 0xE000 && u < 0xF900)) != (j >= g->cmap.n)) continue;
            if (paso == 2) {
                if (r->nbytes != 1 || (u >= 0x80 && k != 0)) continue;
                if (u >= 0x80) u += 0xFF61u - 0xA1u; /* JIS X 0201: el silabario de media anchura */
            } else if (r->nbytes == 4 && (r->lo >> 16) == (r->hi >> 16)) { /* un par subrogado */
                u = 0x10000u + (((r->lo >> 16) - 0xD800u) << 10) + ((r->lo & 0xFFFFu) - 0xDC00u);
            } else if (r->nbytes != 2) {
                continue;
            }
            if (paso == 3 && j % g->cmap.n >= g->n_padre) u |= KF_GIRA;
            (void)kf_rango_mas(&f->unicode, r->val, r->val + (r->hi - r->lo), u, 4);
        }
        if (hay && paso == 2 && k == 0) { /* en JIS X 0201, 5C es el yen y 7E, la raya alta */
            (void)kf_rango_mas(&f->unicode, 291, 291, 0xA5, 4);
            (void)kf_rango_mas(&f->unicode, 325, 325, 0x203E, 4);
        }
        free(g->cmap.v);
        free(g->notdef.v);
        free(g);
    }
    if (!hechas[k].v) {
        kf_rangos_ordenar(&f->unicode, false);
        if (!f->unicode.falta) hechas[k] = f->unicode;
    }
    if (hechas[k].v) {
        f->unicode = hechas[k];
        f->unicode_prestado = true;
    }
    if (f->unicode.v) f->unicode_por_cid = f->con_tablas = true;
}

/* CMap incrustado (codespacerange, cidrange, cidchar, notdefrange, notdefchar y, si no ha dicho ya /UseCMap de quién
 * parte, usecmap) o /ToUnicode (bfrange, bfchar). */
static void kf_cmap_leer(bp_kf_fuente *f, const uint8_t *d, size_t n, bool a_unicode, bool con_padre) {
    kf_lex l = {d, d + n, 0, 0, 0, NULL, 0};
    kf_rangos *t = a_unicode ? &f->unicode : &f->cmap; /* con /UseCMap puede traer ya los rangos del padre */
    const uint8_t *nombre = NULL; /* el último nombre leído, sin la barra */
    size_t n_nombre = 0;
    long vueltas = 0;
    bool wmode_sig = false;
    for (;;) {
        kf_lex_sig(&l);
        if (l.tipo == 0 || ++vueltas > 40000000L) break;
        if (l.tipo == 3) {
            wmode_sig = (l.n == 6 && memcmp(l.s, "/WMode", 6) == 0);
            nombre = l.s + 1;
            n_nombre = l.n - 1;
            continue;
        }
        if (wmode_sig && l.tipo == 2) {
            if (l.val == 1 && !a_unicode) f->vertical = true;
            wmode_sig = false;
            continue;
        }
        wmode_sig = false;
        if (kf_lex_es(&l, "begincodespacerange")) {
            for (;;) {
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                uint32_t lo = l.val;
                int nb = l.nbytes;
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                if (!a_unicode) kf_espacio_mas(f, lo, l.val, nb);
            }
        } else if (!a_unicode && !con_padre && nombre && kf_lex_es(&l, "usecmap")) {
            const bool vertical = f->vertical; /* el modo de escritura es el suyo */
            (void)kf_cmap_predefinido(f, (const char *)nombre, n_nombre);
            con_padre = true; /* uno por CMap, aunque no quepa entero */
            f->vertical = vertical;
        } else if (kf_lex_es(&l, a_unicode ? "beginbfrange" : "begincidrange") || (!a_unicode && kf_lex_es(&l, "beginnotdefrange"))) {
            kf_rangos *const q = l.s[5] == 'n' ? &f->notdef : t;
            for (;;) {
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                uint32_t lo = l.val;
                int nb = l.nbytes;
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                uint32_t hi = l.val;
                kf_lex_sig(&l);
                if (a_unicode && l.tipo == 5 && l.n == 1 && l.s[0] == '[') { /* un destino por código */
                    for (uint32_t cod = lo;; cod++) {
                        kf_lex_sig(&l);
                        if (l.tipo != 1) break;
                        if (cod <= hi) (void)kf_rango_mas(t, cod, cod, kf_utf16_primero(&l), nb);
                    }
                    continue;
                }
                if (l.tipo != (a_unicode ? 1 : 2)) break;
                uint32_t val = a_unicode ? kf_utf16_primero(&l) : l.val;
                if (!kf_rango_mas(q, lo, hi, val, nb) && q->n >= KF_MAX_RANGOS) return;
            }
        } else if (kf_lex_es(&l, a_unicode ? "beginbfchar" : "begincidchar") || (!a_unicode && kf_lex_es(&l, "beginnotdefchar"))) {
            kf_rangos *const q = l.s[5] == 'n' ? &f->notdef : t;
            for (;;) {
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                uint32_t lo = l.val;
                int nb = l.nbytes;
                kf_lex_sig(&l);
                if (l.tipo != (a_unicode ? 1 : 2)) break;
                uint32_t val = a_unicode ? kf_utf16_primero(&l) : l.val;
                if (!kf_rango_mas(q, lo, lo, val, nb) && q->n >= KF_MAX_RANGOS) return;
            }
        }
    }
}

/* El CID que ponen las notdef del CMap en lugar del código que no tiene pareja o glifo (9.7.6.3). */
static uint32_t kf_cid_notdef(const bp_kf_fuente *f, uint32_t cod, int nb) {
    const kf_rango *r = f->notdef.n > 0 ? kf_rango_de(&f->notdef, cod, nb) : NULL;
    return r ? r->val : 0;
}

/* Siguiente código de una cadena de fuente compuesta: bytes consumidos, el código y su CID. */
static int kf_sig_cid(const bp_kf_fuente *f, const uint8_t *b, size_t len, size_t pos, uint32_t *cod_out,
                      uint32_t *cid, bool *espacio) {
    *espacio = false;
    if (f->cmap_identidad) {
        if (len - pos >= 2) {
            *cid = *cod_out = ((uint32_t)b[pos] << 8) | b[pos + 1];
            return 2;
        }
        *cid = *cod_out = 0;
        return 1;
    }
    /* El código mide lo que el rango más corto en el que caben todos sus bytes, cada uno entre los que le tocan (9.7.6.2).
     * Si no cabe en ninguno, lo que el que acierta más bytes seguidos y, a igualdad, el más corto (9.7.6.3); entonces solo
     * tiene pareja si, aun así, la tabla la trae. */
    const size_t quedan = len - pos;
    int n = 1, mejor = -1;
    bool cabe = false;
    for (int i = 0; i < f->n_esp; i++) {
        const kf_espacio *s = &f->esp[i];
        const int nb = s->nbytes;
        int k = 0;
        for (; k < nb && (size_t)k < quedan; k++) {
            const unsigned corre = 8u * (unsigned)(nb - 1 - k), v = b[pos + (size_t)k];
            if (v < ((s->lo >> corre) & 0xFFu) || v > ((s->hi >> corre) & 0xFFu)) break;
        }
        if (k == nb ? (!cabe || nb < n) : (!cabe && (k > mejor || (k == mejor && nb < n)))) {
            n = nb;
            mejor = k;
            cabe = k == nb;
        }
    }
    if ((size_t)n > quedan) {
        *cid = *cod_out = 0;
        return (int)quedan;
    }
    uint32_t cod = 0;
    for (int k = 0; k < n; k++) cod = (cod << 8) | b[pos + (size_t)k];
    *cod_out = cod;
    if (!kf_rango_buscar(&f->cmap, cod, n, cid)) *cid = kf_cid_notdef(f, cod, n);
    *espacio = (n == 1 && cod == 32);
    return n;
}

/* carga de fuente */
static int kf_cmp_vert(const void *a, const void *b) {
    const kf_vert *x = (const kf_vert *)a, *y = (const kf_vert *)b;
    return x->c0 < y->c0 ? -1 : (x->c0 > y->c0 ? 1 : 0);
}
static int kf_cmp_ancho(const void *a, const void *b) {
    const kf_ancho *x = (const kf_ancho *)a, *y = (const kf_ancho *)b;
    return x->c0 < y->c0 ? -1 : (x->c0 > y->c0 ? 1 : 0);
}

static void kf_fuente_liberar(bp_kf_fuente *f) {
    if (!f) return;
    free(f->cmap.v);
    free(f->notdef.v);
    if (!f->unicode_prestado) free(f->unicode.v);
    free(f->c2g);
    free(f->anchos);
    free(f->verts);
    free(f);
}

static inline double kf_num_ok(const bp_val *v, double def) {
    double r = bp_val_num(v, def);
    return (fabs(r) < 1e9) ? r : def;
}

/* Lo mismo en las subtablas de plataforma 0, que son todas Unicode; la 5 no va de carácter a glifo, sino de variantes.
 * 0 si el carácter no está y -1 si la fuente no trae ninguna. */
static int kf_tt_plataforma0(const kfp_fuente *fp, uint32_t u) {
    static const uint8_t cod[] = {3, 4, 2, 1, 0, 6};
    int g = -1;
    for (size_t i = 0; i < sizeof(cod) && g <= 0; i++) {
        int h = kfp_cmap(fp, 0, cod[i], u);
        if (h > g) g = h;
    }
    return g;
}

/* glifo de un carácter en el cmap Unicode de una fuente TrueType; 0 si no está */
static int kf_tt_por_unicode(const kfp_fuente *fp, uint32_t u) {
    int g = 0;
    if (u) {
        g = kfp_cmap(fp, 3, 1, u);
        if (g <= 0) g = kfp_cmap(fp, 3, 10, u);
        if (g <= 0) g = kf_tt_plataforma0(fp, u);
        if (g <= 0) {
            /* parejas que las fuentes mezclan: mu/micro, Delta/incremento, Omega/ohmio */
            static const uint16_t alt[][2] = {{0x00B5, 0x03BC}, {0x2206, 0x0394}, {0x2126, 0x03A9}, {0x00A0, 0x0020}, {0x00AD, 0x002D}, {0x2215, 0x002F}, {0x2219, 0x00B7}};
            for (size_t i = 0; i < sizeof(alt) / sizeof(alt[0]) && g <= 0; i++) {
                uint32_t o = alt[i][0] == u ? alt[i][1] : (alt[i][1] == u ? alt[i][0] : 0);
                if (o) g = kfp_cmap(fp, 3, 1, o);
            }
        }
    }
    return g > 0 ? g : 0;
}

/* glifo de un nombre (de Unicode u) en una fuente TrueType: cmap Unicode, cmap Mac, nombres de 'post' */
static int kf_tt_por_nombre(const kfp_fuente *fp, const char *nm, uint32_t u) {
    int g = kf_tt_por_unicode(fp, u);
    if (g <= 0) {
        const int c = kfp_cmap(fp, 1, 0, 0) >= 0 ? kfp_codigo_mac(nm) : -1;
        if (c >= 0) g = kfp_cmap(fp, 1, 0, (uint32_t)c);
    }
    if (g <= 0) g = kfp_gid_nombre(fp, nm);
    return g > 0 ? g : 0;
}

/* El glifo que dice un nombre hecho con su índice («g123», «glyph00123»), los que ponen los productores a los glifos
 * de una TrueType que no los nombra; 0 si no es de esos. Quien llama comprueba que el programa tenga ese glifo. */
static int kf_tt_por_indice(const char *nm) {
    if (nm[0] != 'g') return 0;
    nm += strncmp(nm, "glyph", 5) == 0 ? 5 : 1;
    int g = 0, n = 0;
    while (n < 6 && nm[n] >= '0' && nm[n] <= '9') g = 10 * g + (nm[n++] - '0');
    return n > 0 && nm[n] == '\0' ? g : 0;
}

/* El código c en la (3,0), suelto o en una de sus tres zonas. */
static int kf_tt_30(const kfp_fuente *fp, int c) {
    int g = kfp_cmap(fp, 3, 0, (uint32_t)c);
    if (g <= 0) g = kfp_cmap(fp, 3, 0, 0xF000u | (uint32_t)c);
    if (g <= 0) g = kfp_cmap(fp, 3, 0, 0xF100u | (uint32_t)c);
    if (g <= 0) g = kfp_cmap(fp, 3, 0, 0xF200u | (uint32_t)c);
    return g > 0 ? g : 0;
}

static int kf_tt_simbolico(const kfp_fuente *fp, int c) {
    int g = kf_tt_30(fp, c);
    if (g <= 0) g = kfp_cmap(fp, 1, 0, (uint32_t)c);
    return g > 0 ? g : 0;
}

/* En una CIDFontType2 sin /CIDToGIDMap el CID es el número del glifo en su TrueType. Si esa fuente no va en el PDF, la norma no
 * deja escribirla así (9.7.4.2), pero se hace, y muchas veces sin /ToUnicode: el número es lo único que dice qué letra es. Vale en la
 * cara del sistema si es la fuente que se pide, la que lleva su nombre (KF_SU_GLIFO). Como entre versiones de una fuente cambian
 * los números, el glifo ha de tener el ancho que el PDF da a ese CID; en Arial, Times New Roman y Courier New (KF_GLIFO_ARIAL) solo
 * se mira a partir del 653, que hasta ahí numeran todas igual. Las que hacen sus veces, como las Liberation, numeran de otra
 * forma, y se pasa por el Unicode del glifo (KF_GLIFO_CORE). De cualquier otra no se sabe nada, y no se pinta una letra por otra. */
enum { KF_SIN_GLIFO, KF_SU_GLIFO, KF_GLIFO_ARIAL, KF_GLIFO_CORE };
#include "fuentes/kripta_glifos_core.inc"
#define KF_N_CORE (sizeof(kf_core) / sizeof(kf_core[0]))

static int kf_tt_por_cid(const kfp_fuente *fp, int modo, uint32_t cid) {
    if (modo == KF_SU_GLIFO || modo == KF_GLIFO_ARIAL) return cid < (uint32_t)kfp_n_glifos(fp) ? (int)cid : 0;
    return modo == KF_GLIFO_CORE && cid - KF_CORE_PRIMERO < KF_N_CORE ? kf_tt_por_unicode(fp, kf_core[cid - KF_CORE_PRIMERO]) : 0;
}

/* ¿Es ese glifo el del CID? w: el ancho del CID en el PDF, en em; redondeado, puede irse una milésima. */
static bool kf_tt_cuadra(const bp_kf_fuente *f, uint32_t cid, int gid, double w) {
    if (f->por_glifo != KF_SU_GLIFO && (f->por_glifo != KF_GLIFO_ARIAL || cid - KF_CORE_PRIMERO < KF_N_CORE)) return true;
    return fabs(kfp_avance(f->prog->fp, gid) * f->fm[0] - w) < 0.002;
}

/* ¿Numera sus glifos como Arial? Se ve en una letra de las que cada fuente pone donde quiere, la U cirílica. */
static bool kf_numera_como_core(const kfp_fuente *fp) { return kf_tt_por_unicode(fp, 0x0423) == 589; }

static void kf_cargar_simple(bp_doc *doc, bp_arena *arena, const bp_val *fd, const bp_val *desc,
                             bp_kf_fuente *f, bool es_truetype) {
    const kfp_fuente *fp = f->prog->fp;
    int ng = kfp_n_glifos(fp);
    /* --- codificación: nombres por código --- */
    const char *nom[256];
    bool dif[256];
    memset(nom, 0, sizeof(nom));
    memset(dif, 0, sizeof(dif));
    bp_val *enc = fd ? bp_dict_get_resolved(doc, arena, fd, "Encoding") : NULL;
    bp_val *base = (enc && enc->type == BP_VAL_DICT) ? bp_dict_get_resolved(doc, arena, enc, "BaseEncoding") : enc;
    int tabla = -1;
    if (base && base->type == BP_VAL_NAME) {
        if (strcmp(base->u.str.s, "WinAnsiEncoding") == 0) tabla = 1;
        else if (strcmp(base->u.str.s, "MacRomanEncoding") == 0) tabla = 2;
        else if (strcmp(base->u.str.s, "StandardEncoding") == 0) tabla = 0;
        else if (strcmp(base->u.str.s, "MacExpertEncoding") == 0) tabla = 3;
    }
    int flags = (int)(bp_val_int(desc ? bp_dict_get_resolved(doc, arena, desc, "Flags") : NULL, 0) & 0xFFFF);
    bool simbolica = (flags & 4) != 0 && (flags & 32) == 0;
    if (tabla < 0 && es_truetype && enc && enc->type == BP_VAL_DICT && !simbolica) tabla = 0; /* 9.6.6.4 */
    /* la cara sustituta no trae la codificación propia de la fuente: la de las estándar latinas (9.6.6.2) */
    if (tabla < 0 && f->sustituta && !simbolica) tabla = 0;
    if (f->sustituta && f->prog->obj_num < 0) tabla = -1; /* Symbol y ZapfDingbats: la del programa (kf_prog_simbolos) */
    if (tabla >= 0) {
        for (int c = 0; c < 256; c++) {
            const char *s = kfp_nombre_base(tabla, c);
            nom[c] = s[0] ? s : NULL;
        }
    }
    if (enc && enc->type == BP_VAL_DICT) {
        bp_val *dv = bp_dict_get_resolved(doc, arena, enc, "Differences");
        if (dv && dv->type == BP_VAL_ARRAY) {
            int64_t cod = 0;
            for (int i = 0; i < dv->u.arr.len; i++) {
                bp_val *v = bp_resolve(doc, arena, dv->u.arr.items[i]);
                if (!v) continue;
                if (v->type == BP_VAL_INT || v->type == BP_VAL_REAL) cod = bp_val_int(v, 0);
                else if (v->type == BP_VAL_NAME) {
                    if (cod >= 0 && cod < 256) {
                        nom[cod] = v->u.str.s;
                        dif[cod] = true;
                    }
                    if (cod < 100000) cod++;
                }
            }
        }
    }
    /* --- código -> glifo --- */
    int clase = kfp_clase(fp);
    bool sfnt_cmap = kfp_cmap(fp, 3, 1, 0) >= 0 || kfp_cmap(fp, 3, 0, 0) >= 0 || kfp_cmap(fp, 1, 0, 0) >= 0;
    /* la de plataforma 0 cuenta si da algún glifo de un alfabeto: hay programas que la traen vacía */
    const bool hay0 = !sfnt_cmap && kf_tt_plataforma0(fp, 0) >= 0;
    for (uint32_t u = 1; hay0 && !sfnt_cmap && u < 0x2000; u++) sfnt_cmap = kf_tt_plataforma0(fp, u) > 0;
    bool tt_modo = (clase == KFP_GLYF) || (es_truetype && sfnt_cmap);
    const int falta_glifo = clase == KFP_TYPE1 ? -1 : 0; /* en Type 1 el glifo 0 es uno cualquiera */
    const bool hay30 = tt_modo && kfp_cmap(fp, 3, 0, 0) >= 0;
    for (int c = 0; c < 256; c++) {
        int g = falta_glifo;
        const char *nm = nom[c];
        /* Sin programa, lo que es .notdef no pinta y ocupa lo que un espacio: el .notdef de la cara sustituta no es el
         * de la fuente. Lo es el nombre .notdef y, en una fuente que no es TrueType, el código al que su codificación
         * no da nombre (9.6.6.2); buscar ese código en los 'cmap' de la cara es la regla de las TrueType (9.6.6.4). Una
         * cara de símbolos no sigue la codificación, sino sus códigos. */
        const bool hueco = f->sustituta && (nm ? strcmp(nm, ".notdef") == 0 : tabla >= 0 && !es_truetype && !hay30);
        if (hueco) nm = "space";
        if (tt_modo) {
            /* los nombres de la codificación base tienen su Unicode en tabla; los de /Differences, en la AGL */
            uint32_t uc = !nm ? 0 : (dif[c] || hueco ? kfp_unicode_de_nombre(nm) : kfp_unicode_base(tabla, c));
            if (simbolica && hay30) { /* 9.6.6.4: en una fuente simbólica manda el código, no el nombre de /Encoding */
                g = kf_tt_simbolico(fp, c);
                if (g <= 0 && nm) g = kf_tt_por_nombre(fp, nm, uc);
            } else {
                if (nm) g = kf_tt_por_nombre(fp, nm, uc);
                if (g <= 0 && (!nm || simbolica || !enc)) g = kf_tt_simbolico(fp, c);
                if (g <= 0 && !nm) {
                    int u = kfp_cmap(fp, 3, 1, (uint32_t)c);
                    if (u <= 0) u = kf_tt_plataforma0(fp, (uint32_t)c);
                    if (u > 0) g = u;
                }
            }
            if (g <= 0 && dif[c] && !f->sustituta) g = kf_tt_por_indice(nm);
            /* La (3,0) va por código: sirve a Wingdings, que no tiene nombres, y a un programa que solo trae esa aunque
             * /Flags diga que no es simbólico. En las no simbólicas, el código al que /Differences llama .notdef no pinta. */
            if (g <= 0 && hay30 && f->sustituta) g = kf_tt_simbolico(fp, c);
            if (g <= 0 && hay30 && (!nm || strcmp(nm, ".notdef") != 0)) g = kf_tt_30(fp, c);
            if (g <= 0 && !sfnt_cmap && c < ng) g = c; /* sin cmap: el código es el glifo */
        } else if (kfp_es_cid(fp)) {
            g = kfp_gid_cid(fp, (uint32_t)c);
        } else {
            if (nm) {
                g = kfp_gid_nombre(fp, nm);
                if (g < 0 && !dif[c] && tabla < 0) g = kfp_gid_propio(fp, c);
            } else if (tabla < 0 || !enc) {
                g = kfp_gid_propio(fp, c);
            }
            if (g < 0 && nm) { /* nombres uniXXXX <-> AGL en subconjuntos generados */
                uint32_t u = kfp_unicode_de_nombre(nm);
                if (u && u <= 0xFFFF) {
                    static const char hex[] = "0123456789ABCDEF";
                    const char alt[] = {'u', 'n', 'i', hex[u >> 12], hex[u >> 8 & 15u], hex[u >> 4 & 15u], hex[u & 15u], '\0'};
                    g = kfp_gid_nombre(fp, alt);
                }
                /* la cara sustituta puede llamar de otra forma a la letra (afii10021 a la uni0414): por su Unicode */
                const int gu = g < 0 && f->sustituta ? kf_tt_por_unicode(fp, u) : 0;
                if (gu > 0) g = gu;
            }
        }
        f->gid[c] = (uint16_t)((g > 0 && g < ng && g <= 65535) ? g : 0);
        if (g < 0 && clase == KFP_TYPE1) {
            int nd = kfp_gid_nombre(fp, ".notdef");
            f->gid[c] = (uint16_t)(nd >= 0 ? nd : 0xFFFF);
        }
    }
    /* --- anchos --- */
    for (int c = 0; c < 256; c++) f->ancho[c] = -1.0f;
    bp_val *wv = fd ? bp_dict_get_resolved(doc, arena, fd, "Widths") : NULL;
    if (wv && wv->type == BP_VAL_ARRAY) {
        int64_t first = bp_val_int(bp_dict_get_resolved(doc, arena, fd, "FirstChar"), 0);
        double falta = kf_num_ok(desc ? bp_dict_get_resolved(doc, arena, desc, "MissingWidth") : NULL, 0.0);
        for (int c = 0; c < 256; c++) {
            /* c - first sin desbordar: /FirstChar puede valer INT64_MIN (un real enorme y negativo) */
            uint64_t i = (uint64_t)c - (uint64_t)first;
            if (first <= c && i < (uint64_t)wv->u.arr.len) {
                bp_val *v = bp_resolve(doc, arena, wv->u.arr.items[i]);
                f->ancho[c] = (float)(kf_num_ok(v, 0.0) / 1000.0);
            } else {
                f->ancho[c] = (float)(falta / 1000.0);
            }
        }
    } else if (clase == KFP_GLYF) { /* sin /Widths: el avance de 'hmtx', que se lee sin construir el glifo */
        for (int c = 0; c < 256; c++) {
            double a = kfp_avance(fp, f->gid[c]);
            if (a >= 0.0) f->ancho[c] = (float)(a * f->fm[0]);
        }
    }
}

/* ¿El programa de la fuente cidf es un OpenType entero? Con uno, /CIDToGIDMap vale también en una CIDFontType0. */
static bool kf_es_opentype(bp_doc *doc, bp_arena *arena, const bp_val *cidf) {
    const bp_val *ff = bp_dict_get_resolved(doc, arena, bp_dict_get_resolved(doc, arena, cidf, "FontDescriptor"), "FontFile3");
    return ff && ff->type == BP_VAL_STREAM &&
           bp_val_is_name(bp_dict_get_resolved(doc, arena, ff->u.stream.dict, "Subtype"), "OpenType");
}

static void kf_cargar_compuesta(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *fd, const bp_val *cidf,
                                bp_kf_fuente *f, bool tipo2) {
    const kfp_fuente *fp = f->prog->fp;
    /* --- CMap --- */
    bp_val *enc = bp_dict_get_resolved(doc, arena, fd, "Encoding");
    f->cmap_identidad = true;
    if (enc && enc->type == BP_VAL_NAME) {
        const char *nm = enc->u.str.s;
        const size_t l = strlen(nm);
        if (strncmp(nm, "Identity-", 9) != 0 && kf_cmap_predefinido(f, nm, l)) {
            f->cmap_identidad = false;
        } else { /* Identity-H o -V; el que no se conoce se lee igual, dos bytes por código */
            f->vertical = l >= 2 && nm[l - 2] == '-' && nm[l - 1] == 'V';
        }
    } else if (enc && enc->type == BP_VAL_STREAM) {
        /* la cadena de /UseCMap, del más lejano, que puede ser un predefinido, al propio: cada uno cambia lo que diga */
        const bp_val *cadena[4];
        int nc = 0;
        const bp_val *cm = enc;
        while (cm && cm->type == BP_VAL_STREAM && nc < 4) {
            cadena[nc++] = cm;
            cm = bp_dict_get_resolved(doc, arena, cm->u.stream.dict, "UseCMap");
            for (int k = 0; k < nc; k++) {
                if (cm == cadena[k]) cm = NULL;
            }
        }
        bool leido = false, con_padre = cm && cm->type == BP_VAL_NAME && kf_cmap_predefinido(f, cm->u.str.s, strlen(cm->u.str.s));
        for (int k = nc - 1; k >= 0; k--) {
            size_t n = 0;
            uint8_t *d = kf_leer_flujo(doc, arena, cadena[k], KF_MAX_CMAP_BYTES, &n);
            if (d) {
                f->vertical = false; /* /WMode no se hereda */
                kf_cmap_leer(f, d, n, false, con_padre);
                free(d);
                leido = true;
            }
            con_padre = true;
        }
        if (bp_val_int(bp_dict_get_resolved(doc, arena, enc->u.stream.dict, "WMode"), 0) == 1) f->vertical = true;
        if (leido && f->cmap.n > 0) {
            f->cmap_identidad = false;
            if (f->n_esp == 0) kf_espacio_mas(f, 0, 0xFFFF, 2);
        }
    }
    kf_rangos_ordenar(&f->cmap, false);
    kf_rangos_ordenar(&f->notdef, true);
    /* --- CID -> glifo --- */
    if (f->sustituta) { /* los CID no dicen nada a la cara sustituta: código -> Unicode -> glifo */
        bp_val *tu = bp_dict_get_resolved(doc, arena, fd, "ToUnicode");
        size_t n = 0;
        uint8_t *d = (tu && tu->type == BP_VAL_STREAM) ? kf_leer_flujo(doc, arena, tu, KF_MAX_CMAP_BYTES, &n) : NULL;
        if (d) kf_cmap_leer(f, d, n, true, false);
        free(d);
        /* /ToUnicode es un flujo (9.10.3). Con el nombre de un CMap predefinido de identidad (9.7.5.2) en su lugar, lo
         * que dice es que cada código de dos bytes es su Unicode. */
        if (bp_val_is_name(tu, "Identity-H") || bp_val_is_name(tu, "Identity-V"))
            (void)kf_rango_mas(&f->unicode, 0, 0xFFFF, 0, 2);
        if (f->unicode.n == 0)
            kf_unicode_de_cid(c->de_cid, f, bp_dict_get_resolved(doc, arena, bp_dict_get_resolved(doc, arena, cidf, "CIDSystemInfo"), "Ordering"));
        if (!f->unicode_por_cid) kf_rangos_ordenar(&f->unicode, false);
        if (f->vertical && !f->unicode_por_cid && f->unicode.n > 0 && kf_hay_quien_de()) { /* /ToUnicode dice la letra, pero no que el CID es el de su forma vertical */
            bp_kf_fuente *g = (bp_kf_fuente *)calloc(1, sizeof(*g));
            if (g) kf_unicode_de_cid(c->de_cid, g, bp_dict_get_resolved(doc, arena, bp_dict_get_resolved(doc, arena, cidf, "CIDSystemInfo"), "Ordering"));
            if (g && g->unicode_prestado) f->giro = g->unicode;
            else if (g) free(g->unicode.v);
            free(g);
        }
    } else if (tipo2 || kfp_clase(fp) == KFP_GLYF || (!kfp_es_cid(fp) && kf_es_opentype(doc, arena, cidf))) {
        bp_val *m = bp_dict_get_resolved(doc, arena, cidf, "CIDToGIDMap");
        if (m && m->type == BP_VAL_STREAM) {
            size_t n = 0;
            uint8_t *d = kf_leer_flujo(doc, arena, m, 131072, &n);
            if (d && n >= 2) {
                f->n_c2g = n / 2;
                f->c2g = (uint16_t *)malloc(f->n_c2g * sizeof(uint16_t));
                if (f->c2g) {
                    for (size_t i = 0; i < f->n_c2g; i++) f->c2g[i] = (uint16_t)((d[2 * i] << 8) | d[2 * i + 1]);
                } else {
                    f->n_c2g = 0;
                }
            }
            free(d);
        }
    } else {
        f->por_charset = kfp_es_cid(fp);
    }
    /* --- anchos --- */
    f->dw = kf_num_ok(bp_dict_get_resolved(doc, arena, cidf, "DW"), 1000.0) / 1000.0;
    f->dw2_vy = 0.880;
    f->dw2_w1 = -1.0;
    bp_val *dw2 = bp_dict_get_resolved(doc, arena, cidf, "DW2");
    if (dw2 && dw2->type == BP_VAL_ARRAY && dw2->u.arr.len >= 2) {
        f->dw2_vy = kf_num_ok(bp_resolve(doc, arena, dw2->u.arr.items[0]), 880.0) / 1000.0;
        f->dw2_w1 = kf_num_ok(bp_resolve(doc, arena, dw2->u.arr.items[1]), -1000.0) / 1000.0;
    }
    bp_val *w = bp_dict_get_resolved(doc, arena, cidf, "W");
    if (w && w->type == BP_VAL_ARRAY) {
        int cap = 0;
        int i = 0, n = w->u.arr.len;
        while (i < n && f->n_anchos < KF_MAX_ANCHOS) {
            bp_val *a = bp_resolve(doc, arena, w->u.arr.items[i]);
            if (!a || (a->type != BP_VAL_INT && a->type != BP_VAL_REAL) || i + 1 >= n) break;
            int64_t c0 = bp_val_int(a, 0);
            bp_val *b = bp_resolve(doc, arena, w->u.arr.items[i + 1]);
            if (!b) break;
            int cuantos;
            int64_t c1 = c0;
            float wfijo = 0.0f;
            if (b->type == BP_VAL_ARRAY) {
                cuantos = b->u.arr.len;
                i += 2;
            } else {
                if (i + 2 >= n) break;
                c1 = bp_val_int(b, 0);
                wfijo = (float)(kf_num_ok(bp_resolve(doc, arena, w->u.arr.items[i + 2]), 0.0) / 1000.0);
                cuantos = -1;
                i += 3;
            }
            if (c0 < 0 || c0 > 0xFFFFFFFFLL || c1 < c0 || c1 > 0xFFFFFFFFLL) continue;
            int nuevos = cuantos < 0 ? 1 : cuantos;
            if (nuevos > KF_MAX_ANCHOS - f->n_anchos) nuevos = KF_MAX_ANCHOS - f->n_anchos;
            if (f->n_anchos + nuevos > cap) {
                int nc = cap ? cap * 2 : 64;
                while (nc < f->n_anchos + nuevos) nc *= 2;
                kf_ancho *np = (kf_ancho *)realloc(f->anchos, (size_t)nc * sizeof(kf_ancho));
                if (!np) break;
                f->anchos = np;
                cap = nc;
            }
            if (cuantos < 0) {
                kf_ancho *e = &f->anchos[f->n_anchos++];
                e->c0 = (uint32_t)c0;
                e->c1 = (uint32_t)c1;
                e->w = wfijo;
            } else {
                for (int k = 0; k < nuevos; k++) {
                    if (c0 + k > 0xFFFFFFFFLL) break;
                    kf_ancho *e = &f->anchos[f->n_anchos++];
                    e->c0 = e->c1 = (uint32_t)(c0 + k);
                    e->w = (float)(kf_num_ok(bp_resolve(doc, arena, b->u.arr.items[k]), 0.0) / 1000.0);
                }
            }
        }
        if (f->n_anchos > 1) qsort(f->anchos, (size_t)f->n_anchos, sizeof(kf_ancho), kf_cmp_ancho);
    }
    /* /W2: «c [w1 vx vy ...]» o «c0 c1 w1 vx vy» */
    bp_val *w2 = f->vertical ? bp_dict_get_resolved(doc, arena, cidf, "W2") : NULL;
    if (w2 && w2->type == BP_VAL_ARRAY) {
        int cap = 0;
        int i = 0, n = w2->u.arr.len;
        while (i < n && f->n_verts < KF_MAX_ANCHOS) {
            bp_val *a = bp_resolve(doc, arena, w2->u.arr.items[i]);
            if (!a || (a->type != BP_VAL_INT && a->type != BP_VAL_REAL) || i + 1 >= n) break;
            int64_t c0 = bp_val_int(a, 0);
            bp_val *b = bp_resolve(doc, arena, w2->u.arr.items[i + 1]);
            if (!b) break;
            int64_t c1 = c0;
            const bp_val *lista = NULL;
            int cuantos = 1, base = 0;
            if (b->type == BP_VAL_ARRAY) {
                lista = b;
                cuantos = b->u.arr.len / 3;
                i += 2;
            } else {
                if (i + 4 >= n) break;
                c1 = bp_val_int(b, 0);
                lista = w2;
                base = i + 2;
                i += 5;
            }
            if (c0 < 0 || c0 > 0xFFFFFFFFLL || c1 < c0 || c1 > 0xFFFFFFFFLL || cuantos <= 0) continue;
            if (cuantos > KF_MAX_ANCHOS - f->n_verts) cuantos = KF_MAX_ANCHOS - f->n_verts;
            if (f->n_verts + cuantos > cap) {
                int nc = cap ? cap * 2 : 64;
                while (nc < f->n_verts + cuantos) nc *= 2;
                kf_vert *np = (kf_vert *)realloc(f->verts, (size_t)nc * sizeof(kf_vert));
                if (!np) break;
                f->verts = np;
                cap = nc;
            }
            for (int k = 0; k < cuantos; k++) {
                if (c0 + k > 0xFFFFFFFFLL) break;
                kf_vert *e = &f->verts[f->n_verts++];
                e->c0 = (uint32_t)(c0 + k);
                e->c1 = (lista == w2) ? (uint32_t)c1 : e->c0;
                e->w1 = (float)(kf_num_ok(bp_resolve(doc, arena, lista->u.arr.items[base + 3 * k]), -1000.0) / 1000.0);
                e->vx = (float)(kf_num_ok(bp_resolve(doc, arena, lista->u.arr.items[base + 3 * k + 1]), 0.0) / 1000.0);
                e->vy = (float)(kf_num_ok(bp_resolve(doc, arena, lista->u.arr.items[base + 3 * k + 2]), 880.0) / 1000.0);
            }
        }
        if (f->n_verts > 1) qsort(f->verts, (size_t)f->n_verts, sizeof(kf_vert), kf_cmp_vert);
    }
}

/* fuentes del sistema */
/* Abre en el hueco p una copia de una cara de la reserva (son unos 50 KB): se suelta como las demás. */
static kf_prog *kf_prog_reserva(struct bp_kf_cache *c, kf_prog *p, const uint8_t *cara, size_t n) {
    uint8_t *datos = (uint8_t *)malloc(n);
    if (!datos) {
        kf_prog_falto(p);
        return NULL;
    }
    memcpy(datos, cara, n);
    return kf_prog_abrir(c, p, datos, n, false, KFP_PISTA_AUTO);
}

/* En la web las doce caras de la reserva no van dentro: son ficheros aparte, que se piden solo si hacen falta. */
static inline kf_prog *kf_prog_reserva_web(struct bp_kf_cache *c, kf_prog *p, int cara) {
    char ruta[32];
    snprintf(ruta, sizeof(ruta), "/letras/reserva-%d.otf", cara);
    return kf_prog_fichero(c, p, ruta, KF_MAX_PROG_BYTES);
}
#define KF_PROG_RESERVA(c, p, cara) \
    (KRIPTA_WEB ? kf_prog_reserva_web(c, p, cara) : kf_prog_reserva(c, p, kf_reserva[cara].datos, kf_reserva[cara].n))

/* El /BaseFont de fd sin la etiqueta de subconjunto; "" si no lo tiene. */
static const char *kf_nombre(bp_doc *doc, bp_arena *arena, const bp_val *fd) {
    bp_val *bf = bp_dict_get_resolved(doc, arena, fd, "BaseFont");
    const char *nm = (bf && bf->type == BP_VAL_NAME && bf->u.str.s) ? bf->u.str.s : "";
    return strlen(nm) > 7 && nm[6] == '+' ? nm + 7 : nm;
}

/* El programa de Symbol o ZapfDingbats si `fd` es una de las dos (9.6.2.2), o NULL. Sus glifos no están en ninguna
 * de las doce caras y su codificación es la del propio programa. Su obj_num es negativo. */
static kf_prog *kf_prog_simbolos(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *fd) {
    const char *nm = kf_nombre(doc, arena, fd);
    int k = strncmp(nm, "Symbol", 6) == 0 ? 0 : (strncmp(nm, "ZapfDingbats", 12) == 0 ? 1 : -1);
    if (k < 0) return NULL;
    const uint64_t clave = ((uint64_t)1 << 32) + (uint64_t)k; /* mayor que cualquier número de objeto */
    kf_prog *p;
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, -1 - k);
    if (!p) return NULL;
    if (!KRIPTA_WEB || kf_traer("simbolos", k, kf_simbolos[k].datos, kf_simbolos[k].n)) kf_prog_reserva(c, p, kf_simbolos[k].datos, kf_simbolos[k].n);
    return kf_prog_acabar(c, p, clave);
}

/* ¿Es una de las familias que las caras del sistema sirven tal cual (Helvetica, Arial, Times, Times New Roman, Courier
 * y Courier New, en cualquiera de sus estilos)? No lo son ArialNarrow ni HelveticaNeue. */
static bool kf_familia_estandar(const char *nm) {
    static const char *const familias[] = {"Helvetica", "Arial", "Times", "Courier", NULL};
    static const char *const resto[] = {"New", "Roman", "PS", "MT", "Regular", "Bold", "Italic", "Oblique",
                                        "-",   ",",     " ",  NULL};
    for (const char *const *lista = familias;; lista = resto) {
        int i = 0;
        while (lista[i] && strncmp(nm, lista[i], strlen(lista[i])) != 0) i++;
        if (!lista[i]) return false;
        nm += strlen(lista[i]);
        if (!*nm) return true;
    }
}

/* La cara con serifa de la reserva para una Times estándar (9.6.2.2) sin incrustar, o NULL si `fd` pide otra. Es un
 * dibujo de la propia Times; Times New Roman tiene sus anchos, pero no sus formas, y es otra fuente: quien la pide por
 * su nombre recibe la del sistema. */
static kf_prog *kf_prog_times(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *fd, int cara) {
    const char *nm = kf_nombre(doc, arena, fd);
    if ((cara & ~(KF_NEGRITA | KF_CURSIVA)) != KF_SERIF || strncmp(nm, "Times", 5) != 0 || strstr(nm, "New")) return NULL;
    if (!kf_familia_estandar(nm)) return NULL;
    const uint64_t clave = ((uint64_t)1 << 32) + 2u + (uint64_t)cara; /* tras las de kf_prog_simbolos */
    kf_prog *p;
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    KF_PROG_RESERVA(c, p, cara);
    return kf_prog_acabar(c, p, clave);
}

#define KF_CLAVE_SISTEMA(cara) (((uint64_t)1 << 32) + 1024u + (uint64_t)(cara)) /* tras las de kf_prog_asia */
/* kf_prog_acabar para la cara del sistema `cara`. */
static kf_prog *kf_prog_sistema_acabar(struct bp_kf_cache *c, kf_prog *p, int cara) {
    const int antes = c->faltas;
    const unsigned reservas = p->reservas;
    p = kf_prog_acabar(c, p, KF_CLAVE_SISTEMA(cara));
    c->sistema_probada[cara] = c->faltas == antes && bp_reserva_faltas() == reservas;
    return c->sistema[cara] = p;
}

#if defined(__APPLE__)
static kf_prog *kf_prog_sistema(struct bp_kf_cache *c, const char *dir, int cara) {
    if (c->sistema_probada[cara]) return c->sistema[cara];
    kf_prog *p, *r = NULL;
    if (kf_prog_ya(c, KF_CLAVE_SISTEMA(cara), &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    /* en la carpeta que pide quien llama; si no la tiene, vale la del sistema */
    for (const char *d = dir; d && !r && !p->sin_memoria; d = d != kf_dir_sistema ? kf_dir_sistema : NULL) {
        char ruta[1024];
        const int k = snprintf(ruta, sizeof(ruta), "%s/%s", d, kf_ficheros[cara]);
        if (k > 0 && (size_t)k < sizeof(ruta)) r = kf_prog_fichero(c, p, ruta, KF_MAX_PROG_BYTES);
    }
    if (!r && !p->sin_memoria) /* el sistema no la tiene ahí: una cara propia, y no en blanco */
        KF_PROG_RESERVA(c, p, cara);
    return kf_prog_sistema_acabar(c, p, cara);
}
#else
static kf_prog *kf_prog_sistema(struct bp_kf_cache *c, const char *dir, int cara) {
    if (c->sistema_probada[cara]) return c->sistema[cara];
    const int grupo = cara / 4, estilo = cara % 4;
    char ruta[1024];
    kf_prog *p, *r = NULL;
    if (kf_prog_ya(c, KF_CLAVE_SISTEMA(cara), &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    /* en la carpeta que pide quien llama las caras están sueltas; si no las tiene, valen las del sistema */
    for (int i = 0; dir != kf_dir_sistema && i < KF_N_FAMILIAS && !r && !p->sin_memoria; i++) {
        if (!kf_familias[i].nombre[grupo]) continue;
        int k = snprintf(ruta, sizeof(ruta), "%s/%s%s%s", dir, kf_familias[i].nombre[grupo],
                         kf_familias[i].estilo[estilo], kf_familias[i].ext);
        if (k > 0 && (size_t)k < sizeof(ruta)) r = kf_prog_fichero(c, p, ruta, KF_MAX_PROG_BYTES);
    }
    if (!r && !p->sin_memoria) {
        int q = atomic_load_explicit(&kf_desde[cara], memory_order_relaxed);
        for (; q < KF_N_FAMILIAS * KF_MAX_CARPETAS; q++) {
            int i = q / KF_MAX_CARPETAS;
            const char *carpeta = kf_familias[i].carpeta[q % KF_MAX_CARPETAS];
            if (!carpeta || !kf_familias[i].nombre[grupo]) continue;
            snprintf(ruta, sizeof(ruta), "%s/%s/%s%s%s", kf_dir_sistema, carpeta, kf_familias[i].nombre[grupo],
                     kf_familias[i].estilo[estilo], kf_familias[i].ext);
            r = kf_prog_fichero(c, p, ruta, KF_MAX_PROG_BYTES);
            if (r || p->sin_memoria) break;
        }
        if (!p->sin_memoria) atomic_store_explicit(&kf_desde[cara], q, memory_order_relaxed);
    }
    if (!r && !p->sin_memoria) KF_PROG_RESERVA(c, p, cara); /* el sistema no tiene ninguna */
    return kf_prog_sistema_acabar(c, p, cara);
}
#endif

/* La cara que en `dir` se llama como pide `fd` (9.6.2.1: /BaseFont es el nombre PostScript de la fuente), o NULL. Los
 * ficheros llevan el nombre de su fuente, tal cual o con sus palabras separadas: «Verdana-Bold» o «Verdana,Bold» es
 * «Verdana Bold.ttf»; «ComicSansMS», «Comic Sans MS.ttf». Solo pasan letras, cifras, espacios, comas y guiones: el
 * nombre sale del PDF y no puede llevar a otra carpeta. */
static kf_prog *kf_prog_llamado(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *fd, const char *dir) {
    const char *nm = kf_nombre(doc, arena, fd);
    char junto[KF_NOMBRE_CARA], suelto[2 * KF_NOMBRE_CARA];
    size_t n = 0, m = 0;
    uint64_t h = 1469598103934665603ULL;
    for (; nm[n]; n++) {
        const char x = nm[n];
        const bool may = x >= 'A' && x <= 'Z', min = x >= 'a' && x <= 'z', cifra = x >= '0' && x <= '9';
        if (n + 1 >= sizeof(junto) || !(may || min || cifra || x == ' ' || x == '-' || x == ',')) return NULL;
        if (may && n > 0 && nm[n - 1] >= 'a' && nm[n - 1] <= 'z') suelto[m++] = ' ';
        suelto[m++] = (x == '-' || x == ',') ? ' ' : x;
        junto[n] = x;
        h = (h ^ (uint8_t)x) * 1099511628211ULL;
    }
    if (n == 0) return NULL;
    junto[n] = suelto[m] = '\0';
    const uint64_t clave = h | ((uint64_t)1 << 63); /* mayor que las de kf_prog_simbolos y kf_prog_times */
    kf_prog *p;
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    const char *const nombres[] = {junto, suelto};
    for (int k = 0; k < (strcmp(junto, suelto) ? 2 : 1) && !p->fp && !p->sin_memoria; k++) {
        char ruta[1024];
        const int l = snprintf(ruta, sizeof(ruta), "%s/%s.ttf", dir, nombres[k]);
        if (l <= 0 || (size_t)l >= sizeof(ruta)) break;
        kf_prog_fichero(c, p, ruta, KF_MAX_PROG_BYTES);
    }
    return kf_prog_acabar(c, p, clave);
}

/* La cara pedida o, si el sistema no la tiene, la más parecida que haya. */
static kf_prog *kf_sustituto(struct bp_kf_cache *c, const char *dir, int cara) {
    const int prueba[] = {cara, cara & ~KF_CURSIVA, cara & ~(KF_CURSIVA | KF_NEGRITA),
                          cara & (KF_CURSIVA | KF_NEGRITA), KF_SANS};
    for (size_t i = 0; i < sizeof(prueba) / sizeof(prueba[0]); i++) {
        kf_prog *p = kf_prog_sistema(c, dir, prueba[i]);
        if (p) return p;
    }
    return NULL;
}

/* ¿Contiene `s` alguna de las palabras (sin distinguir mayúsculas en ASCII)? */
static bool kf_alguna(const char *s, const char *const *palabras) {
    for (; *palabras; palabras++) {
        for (const char *p = s; *p; p++) {
            size_t i = 0;
            while ((*palabras)[i] && p[i] && (p[i] | 0x20) == ((*palabras)[i] | 0x20)) i++;
            if (!(*palabras)[i]) return true;
        }
    }
    return false;
}

/* Cara del sistema para una fuente sin programa: por el nombre (/BaseFont) y por el descriptor (/Flags
 * FixedPitch, Serif, Italic y ForceBold; /FontWeight; /ItalicAngle). */
static int kf_cara(bp_doc *doc, bp_arena *arena, const bp_val *fd, const bp_val *desc) {
    static const char *const mono[] = {"Courier", "Mono", "Consola", "Fixed", "Typewriter", NULL};
    static const char *const serifa[] = {"Times", "Serif", "Roman", "Georgia", "Palatino", "Garamond",
                                         "Bookman", "Century", "Cambria", "Minion", NULL};
    static const char *const palo[] = {"Arial", "Helvetica", "Sans", "Verdana", "Tahoma", "Calibri", "Gothic", NULL};
    static const char *const negrita[] = {"Bold", "Black", "Heavy", "Semibold", "Demi", NULL};
    static const char *const cursiva[] = {"Italic", "Oblique", "Slant", NULL};
    bp_val *bf = bp_dict_get_resolved(doc, arena, fd, "BaseFont");
    const char *nm = (bf && bf->type == BP_VAL_NAME && bf->u.str.s) ? bf->u.str.s : "";
    int64_t flags = desc ? bp_val_int(bp_dict_get_resolved(doc, arena, desc, "Flags"), 0) : 0;
    double peso = desc ? kf_num_ok(bp_dict_get_resolved(doc, arena, desc, "FontWeight"), 0.0) : 0.0;
    double angulo = desc ? kf_num_ok(bp_dict_get_resolved(doc, arena, desc, "ItalicAngle"), 0.0) : 0.0;
    bool es_palo = kf_alguna(nm, palo), es_serifa = !es_palo && kf_alguna(nm, serifa);
    int cara = KF_SANS;
    if (kf_alguna(nm, mono) || (!es_palo && !es_serifa && (flags & 1))) cara = KF_MONO;
    else if (es_serifa || (!es_palo && (flags & 2))) cara = KF_SERIF;
    if (kf_alguna(nm, negrita) || (flags & (1 << 18)) || peso >= 600.0) cara |= KF_NEGRITA;
    if (kf_alguna(nm, cursiva) || (flags & 64) || angulo != 0.0) cara |= KF_CURSIVA;
    return cara;
}

/* --- caras de Asia oriental: japonés, chino simplificado y tradicional, y coreano --- */
enum { KF_JP, KF_SC, KF_TC, KF_KR, KF_N_ASIA };
/* Las letras de una fuente de Asia oriental sin incrustar no están en ninguna de las doce caras. Estas son las que trae
 * cada sistema, por orden de preferencia: el fichero y, para cada escritura, la cara de la colección que la dibuja, o -1 si
 * no la tiene. `estilo`, el de kf_cara: con serifa (las Mincho y Song) y negrita. Las últimas de cada sistema sirven para
 * todo. Van juntas las de todos: las de los demás no están, y mirarlo cuesta una vez por documento. */
#define KF_MAC "/System/Library/Fonts/"
#define KF_WIN "C:/Windows/Fonts/"
#define KF_LIN "/usr/share/fonts/"
static const struct {
    const char *fichero;
    int8_t estilo, cara[KF_N_ASIA];
} kf_asia[] = {
    {KF_MAC "ヒラギノ角ゴシック W3.ttc", KF_SANS, {0, -1, -1, -1}},
    {KF_MAC "ヒラギノ角ゴシック W6.ttc", KF_SANS | KF_NEGRITA, {0, -1, -1, -1}},
    {KF_MAC "ヒラギノ明朝 ProN.ttc", KF_SERIF, {0, -1, -1, -1}},
    {KF_MAC "ヒラギノ明朝 ProN.ttc", KF_SERIF | KF_NEGRITA, {2, -1, -1, -1}},
    {KF_MAC "STHeiti Light.ttc", KF_SANS, {-1, 1, 0, -1}},
    {KF_MAC "STHeiti Medium.ttc", KF_SANS | KF_NEGRITA, {-1, 1, 0, -1}},
    {KF_MAC "Supplemental/Songti.ttc", KF_SERIF, {-1, 6, 7, -1}},
    {KF_MAC "Supplemental/Songti.ttc", KF_SERIF | KF_NEGRITA, {-1, 1, 2, -1}},
    {KF_MAC "AppleSDGothicNeo.ttc", KF_SANS, {-1, -1, -1, 0}},
    {KF_MAC "AppleSDGothicNeo.ttc", KF_SANS | KF_NEGRITA, {-1, -1, -1, 6}},
    {KF_MAC "Supplemental/AppleMyungjo.ttf", KF_SERIF, {-1, -1, -1, 0}},
    {KF_MAC "Supplemental/Arial Unicode.ttf", KF_SANS, {0, 0, 0, 0}},
    {KF_WIN "YuGothR.ttc", KF_SANS, {0, -1, -1, -1}},
    {KF_WIN "YuGothB.ttc", KF_SANS | KF_NEGRITA, {0, -1, -1, -1}},
    {KF_WIN "msmincho.ttc", KF_SERIF, {0, -1, -1, -1}},
    {KF_WIN "msgothic.ttc", KF_SANS, {0, -1, -1, -1}},
    {KF_WIN "msyh.ttc", KF_SANS, {-1, 0, -1, -1}},
    {KF_WIN "msyhbd.ttc", KF_SANS | KF_NEGRITA, {-1, 0, -1, -1}},
    {KF_WIN "simsun.ttc", KF_SERIF, {-1, 0, -1, -1}},
    {KF_WIN "msjh.ttc", KF_SANS, {-1, -1, 0, -1}},
    {KF_WIN "msjhbd.ttc", KF_SANS | KF_NEGRITA, {-1, -1, 0, -1}},
    {KF_WIN "mingliu.ttc", KF_SERIF, {-1, -1, 0, -1}},
    {KF_WIN "malgun.ttf", KF_SANS, {-1, -1, -1, 0}},
    {KF_WIN "malgunbd.ttf", KF_SANS | KF_NEGRITA, {-1, -1, -1, 0}},
    {KF_WIN "batang.ttc", KF_SERIF, {-1, -1, -1, 0}},
    {KF_LIN "opentype/noto/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* Debian y Ubuntu */
    {KF_LIN "opentype/noto/NotoSansCJK-Bold.ttc", KF_SANS | KF_NEGRITA, {0, 2, 3, 1}},
    {KF_LIN "opentype/noto/NotoSerifCJK-Regular.ttc", KF_SERIF, {0, 2, 3, 1}},
    {KF_LIN "opentype/noto/NotoSerifCJK-Bold.ttc", KF_SERIF | KF_NEGRITA, {0, 2, 3, 1}},
    {KF_LIN "noto-cjk/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* Arch */
    {KF_LIN "noto-cjk/NotoSansCJK-Bold.ttc", KF_SANS | KF_NEGRITA, {0, 2, 3, 1}},
    {KF_LIN "noto-cjk/NotoSerifCJK-Regular.ttc", KF_SERIF, {0, 2, 3, 1}},
    {KF_LIN "google-noto-cjk/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* RHEL y Amazon Linux */
    {KF_LIN "google-noto-cjk/NotoSansCJK-Bold.ttc", KF_SANS | KF_NEGRITA, {0, 2, 3, 1}},
    {KF_LIN "google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* Fedora */
    {KF_LIN "google-noto-serif-cjk-fonts/NotoSerifCJK-Regular.ttc", KF_SERIF, {0, 2, 3, 1}},
    {"/system/fonts/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* Android */
    {"/system/fonts/NotoSerifCJK-Regular.ttc", KF_SERIF, {0, 2, 3, 1}},
    {KF_LIN "noto/NotoSansCJK-Regular.ttc", KF_SANS, {0, 2, 3, 1}}, /* Alpine */
    {KF_LIN "noto/NotoSansCJK-Bold.ttc", KF_SANS | KF_NEGRITA, {0, 2, 3, 1}},
    {KF_LIN "noto/NotoSerifCJK-Regular.ttc", KF_SERIF, {0, 2, 3, 1}},
    {KF_LIN "opentype/ipafont-gothic/ipag.ttf", KF_SANS, {0, -1, -1, -1}},
    {KF_LIN "opentype/ipafont-mincho/ipam.ttf", KF_SERIF, {0, -1, -1, -1}},
    {KF_LIN "truetype/fonts-japanese-gothic.ttf", KF_SANS, {0, -1, -1, -1}},
    {KF_LIN "truetype/nanum/NanumGothic.ttf", KF_SANS, {-1, -1, -1, 0}},
    {KF_LIN "truetype/arphic/uming.ttc", KF_SERIF, {-1, 0, 2, -1}},
    {KF_LIN "truetype/wqy/wqy-zenhei.ttc", KF_SANS, {0, 0, 0, 0}},
    {KF_LIN "truetype/wqy/wqy-microhei.ttc", KF_SANS, {0, 0, 0, 0}},
    {KF_LIN "wqy-zenhei/wqy-zenhei.ttc", KF_SANS, {0, 0, 0, 0}},
    {KF_LIN "truetype/droid/DroidSansFallbackFull.ttf", KF_SANS, {0, 0, 0, 0}}, /* sin latinas ni coreano, que está en la otra */
    {"/usr/share/fonts-droid-fallback/truetype/DroidSansFallback.ttf", KF_SANS, {-1, -1, -1, 0}},
};
enum { KF_N_CARAS_ASIA = sizeof(kf_asia) / sizeof(kf_asia[0]) };

/* La escritura de una colección de Adobe (9.7.3), o -1. */
static int kf_asia_de_orden(const bp_val *orden) {
    static const struct {
        const char *nombre;
        int escritura;
    } de[] = {{"Japan1", KF_JP}, {"GB1", KF_SC}, {"CNS1", KF_TC}, {"Korea1", KF_KR}, {"KR", KF_KR}, {"Japan2", KF_JP}};
    for (size_t i = 0; i < sizeof(de) / sizeof(de[0]) && orden && orden->type == BP_VAL_STR; i++)
        if (orden->u.str.len == strlen(de[i].nombre) && memcmp(orden->u.str.s, de[i].nombre, orden->u.str.len) == 0)
            return de[i].escritura;
    return -1;
}

/* La escritura de los caracteres a los que lleva /ToUnicode: la da el silabario o, si no hay, un ideograma; -1 si no hay. */
static int kf_asia_de_unicode(const kf_rangos *t) {
    int escritura = -1;
    for (int i = 0; i < t->n; i++) {
        const uint32_t u = t->v[i].val;
        if (t->v[i].hi - t->v[i].lo >= 0xFFu) continue; /* una fila entera de códigos: no dice qué se usa */
        if (u >= 0x3040 && u <= 0x30FF) return KF_JP;
        if (u >= 0xAC00 && u <= 0xD7A3) return KF_KR;
        if (u >= 0x4E00 && u <= 0x9FFF) escritura = KF_SC;
    }
    return escritura;
}

/* ¿Pide kf_asia[k] ese estilo? 0, el mismo; 1, la misma forma; 2, otra. */
static int kf_asia_va(int k, int estilo) {
    const int e = kf_asia[k].estilo;
    return e == estilo ? 0 : (e & ~KF_NEGRITA) == (estilo & ~KF_NEGRITA) ? 1 : 2;
}

/* El estilo de kf_asia que pide una fuente con ese nombre y esa cara (kf_cara). */
static int kf_asia_estilo(const char *nombre, int cara) {
    static const char *const gotica[] = {"Gothic", NULL}, *const palo[] = {"Hei", "Gulim", "Dotum", NULL};
    static const char *const serifa[] = {"Mincho", "HeiseiMin", "KozMin", "Ryumin", "Ming", "Song", "Sung", "SimSun", "Kai",
                                         "Batang", "Myung", "Myeong", NULL};
    const bool con_serifa = !kf_alguna(nombre, gotica) &&
                            (kf_alguna(nombre, serifa) || (!kf_alguna(nombre, palo) && (cara & ~3) == KF_SERIF));
    return (con_serifa ? KF_SERIF : KF_SANS) | (cara & KF_NEGRITA);
}

/* En `ruta`, el fichero de kf_asia[k]: el suyo o, si suelto, el que se llame igual en la carpeta dir. */
static bool kf_asia_ruta(char ruta[1024], const char *dir, int k, bool suelto) {
    const char *f = kf_asia[k].fichero;
    const int l = suelto ? snprintf(ruta, 1024, "%s%s", dir, strrchr(f, '/')) : snprintf(ruta, 1024, "%s", f);
    return l > 0 && l < 1024;
}

/* La cara del sistema para esa escritura: la de ese estilo si la hay, si no la de su forma y si no otra. Se
 * busca también, por su nombre, en la carpeta de fuentes de quien llama. NULL si no hay ninguna. */
static kf_prog *kf_prog_asia(struct bp_kf_cache *c, const char *dir, int escritura, int estilo) {
    static const uint32_t muestra[KF_N_ASIA] = {0x3042, 0x56FD, 0x570B, 0xD55C};
    const uint64_t clave = ((uint64_t)1 << 32) + 64u + 16u * (uint64_t)escritura + (uint64_t)estilo; /* tras kf_prog_times */
    kf_prog *p;
    if (KRIPTA_WEB) return NULL; /* no hay letras del sistema */
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    for (int busca = dir == kf_dir_sistema ? 3 : 0; busca < 6; busca++) { /* antes en esa carpeta que en las del sistema */
        for (int k = 0; k < KF_N_CARAS_ASIA; k++) {
            char ruta[1024];
            if (kf_asia[k].cara[escritura] < 0 || kf_asia_va(k, estilo) != busca % 3 || !kf_asia_ruta(ruta, dir, k, busca < 3)) continue;
            p->cara = kf_asia[k].cara[escritura];
            if (kf_prog_fichero(c, p, ruta, KF_MAX_COLECCION)) {
                if (kf_tt_por_unicode(p->fp, muestra[escritura]) > 0) return kf_prog_acabar(c, p, clave);
                kf_prog_vaciar(p);
            }
            if (p->sin_memoria) return kf_prog_acabar(c, p, clave); /* otra cara no: se quedaría para todo el documento */
        }
    }
    return kf_prog_acabar(c, p, clave);
}

/* --- la letra que no tiene la cara elegida --- */
/* kf_asia[k] por su cara de la escritura e, abierta una vez por documento. Con c->mu tomado, como kf_letra_sitio. */
static kf_prog *kf_asia_abrir(struct bp_kf_cache *c, int k, int e) {
    const uint64_t clave = ((uint64_t)1 << 32) + 2048u + (uint64_t)(k * KF_N_ASIA + e); /* tras las de kf_prog_sistema */
    kf_prog *p;
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    p->cara = kf_asia[k].cara[e];
    for (int suelto = c->dir != kf_dir_sistema; suelto >= 0 && !p->fp && !p->sin_memoria; suelto--) {
        char ruta[1024];
        if (kf_asia_ruta(ruta, c->dir, k, suelto)) kf_prog_fichero(c, p, ruta, KF_MAX_COLECCION);
    }
    return kf_prog_acabar(c, p, clave);
}

/* Las caras de Asia que hay, en el orden en que se busca en ellas: antes las de la escritura, por su estilo, luego las demás y al final las
 * otras de cada fichero. Se abren según hacen falta: sig es la siguiente posición que mirar (kf_asia_sitio). */
typedef struct kf_orden {
    int n, sig;
    struct {
        const kf_prog *p;
        int sitio;
    } cara[KF_N_CARAS_ASIA * KF_N_ASIA];
} kf_orden;

/* k * KF_N_ASIA + e de la posición t, de 9 * KF_N_CARAS_ASIA * KF_N_ASIA, de ese orden; -1 si en ella no hay nada nuevo. */
static int kf_asia_sitio(int escritura, int estilo, int t) {
    const int busca = t / (KF_N_CARAS_ASIA * KF_N_ASIA), k = t / KF_N_ASIA % KF_N_CARAS_ASIA, e = t % KF_N_ASIA;
    const int8_t *const cara = kf_asia[k].cara;
    const bool suya = cara[escritura] >= 0;
    if (cara[e] < 0 || kf_asia_va(k, estilo) != busca % 3 || (busca < 6 && suya != (busca < 3))) return -1;
    int una = suya ? escritura : 0, igual = 0;
    while (cara[una] < 0) una++;
    while (cara[igual] != cara[e]) igual++; /* una cara que vale para varias escrituras se abre una vez */
    if (igual < e || (cara[e] == cara[una]) != (busca < 6)) return -1;
    return k * KF_N_ASIA + e;
}

/* En qué cara de Asia está u: (1 + su sitio) << 16 | glifo; 0 si no la tiene ninguna, que no depende de escritura, y -1 si faltó memoria. */
static int kf_letra_sitio(struct bp_kf_cache *c, int escritura, int estilo, uint32_t u) {
    if (KRIPTA_WEB) return 0;
    const unsigned reservas = bp_reserva_faltas();
    const int faltas = c->faltas;
    kf_orden **const po = &c->orden[4 * escritura + (estilo & KF_NEGRITA ? 1 : 0) + (estilo & KF_SERIF ? 2 : 0)];
    if (!*po && !(*po = (kf_orden *)calloc(1, sizeof(**po)))) return -1;
    kf_orden *const o = *po;
    for (int i = 0;; i++) {
        for (; i == o->n && o->sig < 9 * KF_N_CARAS_ASIA * KF_N_ASIA; o->sig++) {
            const int s = kf_asia_sitio(escritura, estilo, o->sig);
            const kf_prog *p = s >= 0 ? kf_asia_abrir(c, s / KF_N_ASIA, s % KF_N_ASIA) : NULL;
            if (bp_reserva_faltas() != reservas || c->faltas != faltas) return -1;
            if (!p) continue;
            o->cara[o->n].p = p;
            o->cara[o->n++].sitio = s;
        }
        if (i == o->n) return 0;
        const int gid = kf_tt_por_unicode(o->cara[i].p->fp, u);
        if (gid > 0) return (1 + o->cara[i].sitio) << 16 | gid;
    }
}

/* ¿Deja tinta y significa lo mismo en cualquier fuente? No los espacios, los de control ni los de uso privado. */
enum { KF_FIN_LETRAS = 0xF0000 }; /* detrás, solo uso privado */
static bool kf_letra_visible(uint32_t u) {
    if (u <= 0x20 || (u >= 0x7F && u <= 0xA0) || (u >= 0x2000 && u <= 0x200F) || (u >= 0x2028 && u <= 0x202F) || (u >= 0x205F && u <= 0x206F)) return false;
    return u != 0xAD && u != 0x3000 && u != 0xFEFF && !(u >= 0xD800 && u <= 0xF8FF) && !(u >= 0xFFF0 && u <= 0xFFFF) && u < KF_FIN_LETRAS;
}

/* --- quien da letras: bp_set_font_source --- */
static void *kf_dar_ctx;

void bp_set_font_source(bp_font_source_fn fn, void *ctx) {
    kf_dar_ctx = ctx;
    atomic_store_explicit(&kf_dar, fn, memory_order_release);
}

/* La fuente que ha dado, abierta una vez por documento: por su ruta o por sus bytes. */
static kf_prog *kf_prog_dado(struct bp_kf_cache *c, const bp_font_source *s) {
    uint64_t h = 1469598103934665603ULL ^ (uint64_t)(uint32_t)s->face;
    const uint8_t *const de = s->path[0] ? (const uint8_t *)s->path : s->data;
    const size_t n = s->path[0] ? strlen(s->path) : s->len;
    for (size_t i = 0; de && i < n; i++) h = (h ^ de[i]) * 1099511628211ULL;
    const uint64_t clave = (h & ~((uint64_t)3 << 62)) | ((uint64_t)1 << 62); /* entre las de kf_asia_abrir y las de kf_prog_llamado */
    kf_prog *p;
    if (kf_prog_ya(c, clave, &p)) return p;
    p = kf_prog_nuevo(c, 0);
    if (!p) return NULL;
    p->cara = s->face;
    if (s->path[0]) {
        kf_prog_fichero(c, p, s->path, KF_MAX_COLECCION);
    } else if (s->data && s->len && s->len <= KF_MAX_COLECCION) {
        uint8_t *datos = (uint8_t *)malloc(s->len);
        if (datos) {
            memcpy(datos, s->data, s->len);
            kf_prog_abrir(c, p, datos, s->len, false, KFP_PISTA_SFNT);
        } else {
            kf_prog_falto(p);
        }
    }
    return kf_prog_acabar(c, p, clave);
}

/* La letra u según quien da letras, con c->mu tomado, y su glifo en *gid; NULL si no la tiene, o si aún no: entonces *luego queda en true y
 * se le volverá a preguntar. */
static kf_prog *kf_prog_pedido(struct bp_kf_cache *c, int escritura, int estilo, uint32_t u, int *gid, bool *falta, bool *luego) {
    const bp_font_source_fn dar = atomic_load_explicit(&kf_dar, memory_order_acquire);
    if (!dar) return NULL;
    const uint64_t clave = (uint64_t)1 << 40 | (uint64_t)escritura << 32 | (uint64_t)estilo << 24 | u; /* tras las de kf_otra_cara */
    int v = kf_indice_buscar(&c->letras, clave); /* 1 más el puesto de su programa, o 0 */
    if (v < 0) {
        if (falta) {
            *falta = true;
            return NULL;
        }
        const unsigned reservas = bp_reserva_faltas();
        const int faltas = c->faltas;
        bp_font_source *const s = (bp_font_source *)calloc(1, sizeof(*s));
        const int hay = s ? dar(kf_dar_ctx, escritura, estilo, u, s) : 0;
        if (hay < 0) *luego = true;
        if (s) s->path[sizeof(s->path) - 1] = '\0';
        const kf_prog *const p = hay > 0 ? kf_prog_dado(c, s) : NULL;
        if (hay > 0 && s->owned) free((void *)(uintptr_t)s->data);
        free(s);
        v = p && kf_tt_por_unicode(p->fp, u) > 0 ? c->n_progs : 0;
        while (v > 0 && c->progs[v - 1] != p) v--;
        if (hay >= 0 && bp_reserva_faltas() == reservas && c->faltas == faltas) (void)kf_indice_poner(&c->letras, clave, v);
    }
    kf_prog *const p = v > 0 ? c->progs[v - 1] : NULL;
    *gid = p ? kf_tt_por_unicode(p->fp, u) : 0;
    return *gid > 0 ? p : NULL;
}

/* La cara de donde se saca la letra u de una fuente de esa escritura y ese estilo_asia (bp_kf_fuente), que la suya no tiene, y su glifo en *gid;
 * NULL si no la tiene ninguna. Las de Europa, antes de la latina; las demás, antes de las de Asia, y al final, si hay quien dé letras, la suya; con
 * sin_asia, la suya es la primera. No depende de qué se haya dibujado antes. Lo que se busca en Asia no se olvida, tampoco lo que
 * no está: un PDF que repite miles de letras sin cara las busca una vez. Con *falta, de quien va por delante, no abre nada: si aún no se
 * sabe lo deja en true. Con c->mu tomado. */
static kf_prog *kf_buscar_letra(struct bp_kf_cache *c, int escritura, int estilo_asia, bool sin_asia, uint32_t u, int *gid, bool *falta, bool *luego) {
    const unsigned reservas = bp_reserva_faltas();
    const int cara = estilo_asia & 15, estilo = estilo_asia >> 4;
    kf_prog *p = NULL;
    *gid = 0;
    if (sin_asia) p = kf_prog_pedido(c, escritura, estilo, u, gid, falta, luego);
    for (int vez = 0; vez < 2 && *gid <= 0 && !*luego && !(falta && *falta); vez++) {
        if ((vez == 0) == (u < 0x2000)) {
            if (falta && !(c->latinas >> cara & 1)) {
                *falta = true;
                break;
            }
            p = kf_sustituto(c, c->dir, cara);
            if (bp_reserva_faltas() == reservas) c->latinas |= 1u << cara;
            *gid = p ? kf_tt_por_unicode(p->fp, u) : 0;
        } else if (!c->sin_cara || !(c->sin_cara[u >> 3] >> (u & 7) & 1)) {
            const uint64_t clave = (uint64_t)(escritura + 1) << 32 | (uint64_t)estilo << 24 | u; /* la escritura no es 0 */
            int v = kf_indice_buscar(&c->letras, clave);
            if (v < 0 && falta) {
                *falta = true;
                break;
            }
            if (v < 0 && (v = kf_letra_sitio(c, escritura, estilo, u)) > 0) (void)kf_indice_poner(&c->letras, clave, v); /* si no cabe, se vuelve a buscar */
            if (v == 0 && !c->sin_cara) c->sin_cara = (uint8_t *)calloc(KF_FIN_LETRAS / 8, 1);
            if (v == 0 && c->sin_cara) c->sin_cara[u >> 3] |= (uint8_t)(1u << (u & 7));
            p = v > 0 ? kf_asia_abrir(c, ((v >> 16) - 1) / KF_N_ASIA, ((v >> 16) - 1) % KF_N_ASIA) : NULL;
            *gid = p ? v & 0xFFFF : 0;
        }
    }
    if (!sin_asia && *gid <= 0 && !(falta && *falta)) p = kf_prog_pedido(c, escritura, estilo, u, gid, falta, luego);
    if (*gid <= 0) p = NULL, *gid = 0;
    /* los puntos suspensivos verticales y la virgulilla de los CID, que casi ninguna fuente tiene con ese número */
    const uint32_t otro = !kf_hay_quien_de() ? 0 : u == 0x205D || u == 0x22EE ? 0xFE19 : u == 0x223C ? 0xFF5E : 0;
    if (!p && otro && !*luego && !(falta && *falta)) return kf_buscar_letra(c, escritura, estilo_asia, sin_asia, otro, gid, falta, luego);
    if (!p && !*luego && !(falta && *falta) && u >= 0x1100 && bp_reserva_faltas() == reservas) c->sin_letra |= 1u << escritura;
    return p;
}

/* Lo mismo para la fuente f. Pide el cerrojo de la caché, que va antes que el de un programa: quien llama no puede tener ninguno. */
static kf_prog *kf_otra_cara(const bp_kf_fuente *f, uint32_t u, int *gid, bool *falta) {
    struct bp_kf_cache *const c = f->prog->doc;
    bool luego = false;
    pthread_mutex_lock(&c->mu);
    kf_prog *const p = kf_buscar_letra(c, f->asia - 1, f->estilo_asia, f->sin_asia, u, gid, falta, &luego);
    pthread_mutex_unlock(&c->mu);
    return p;
}

unsigned bp_missing_scripts(bp_doc *doc) {
    struct bp_kf_cache *const c = doc ? __atomic_load_n(&doc->kf, __ATOMIC_ACQUIRE) : NULL;
    if (!c) return 0;
    pthread_mutex_lock(&c->mu);
    const unsigned r = c->sin_letra;
    pthread_mutex_unlock(&c->mu);
    return r;
}

/* La fuente de un Tf que no lleva a ningún diccionario de fuente válido: Helvetica, como PDFium. */
static bp_kf_fuente *kf_defecto(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const char *dir) {
    const unsigned pagina = bp_reserva_hilo.pagina;
    if (!c->defecto_probada && pagina && c->defecto_falla == pagina) {
        bp_reserva_falto(); /* quien la use en vez de la suya también está a medias */
        kf_falta(c);
    } else if (!c->defecto_probada) {
        const int antes = c->faltas;
        const unsigned reservas = bp_reserva_faltas();
        kf_prog *prog = kf_sustituto(c, dir, KF_SANS);
        bp_kf_fuente *f = prog ? (bp_kf_fuente *)calloc(1, sizeof(bp_kf_fuente)) : NULL;
        if (f) {
            f->prog = prog;
            f->sustituta = true;
            kfp_matriz(prog->fp, f->fm);
            kf_cargar_simple(doc, arena, NULL, NULL, f, false);
        }
        if (c->faltas == antes && bp_reserva_faltas() != reservas) kf_falta(c);
        if (f && c->faltas != antes) { /* con otra cara, o a medias, porque faltó memoria para la suya */
            kf_fuente_liberar(f);
            f = NULL;
        }
        c->defecto = f;
        c->defecto_probada = f || (!prog && c->faltas == antes);
        if (!c->defecto_probada) c->defecto_falla = pagina;
    }
    return c->defecto;
}

/* ¿Son los CID de cidf los glifos de su TrueType? No, si son de una colección con nombre o hay un /CIDToGIDMap que los cambia. */
static bool kf_cid_es_glifo(bp_doc *doc, bp_arena *arena, const bp_val *cidf) {
    const bp_val *orden = bp_dict_get_resolved(doc, arena, bp_dict_get_resolved(doc, arena, cidf, "CIDSystemInfo"), "Ordering");
    const bp_val *mapa = bp_dict_get_resolved(doc, arena, cidf, "CIDToGIDMap");
    if (mapa && mapa->type == BP_VAL_STREAM) return false;
    return !orden || orden->type != BP_VAL_STR || (orden->u.str.len == 8 && memcmp(orden->u.str.s, "Identity", 8) == 0);
}

/* *invalida queda en true si el diccionario no es una fuente que se pueda usar (y se dibuja con la de
 * por defecto); una Type3 no es de este módulo. Sin programa incrustado utilizable, cara del sistema. */
static bp_kf_fuente *kf_cargar(struct bp_kf_cache *c, bp_doc *doc, bp_arena *arena, const bp_val *fd,
                               const char *dir, bool *invalida) {
    const unsigned reservas = bp_reserva_faltas();
    *invalida = true;
    if (!fd || fd->type != BP_VAL_DICT || c->bytes >= kf_tope_total(doc)) return NULL;
    bp_val *st = bp_dict_get_resolved(doc, arena, fd, "Subtype");
    const char *sub = (st && st->type == BP_VAL_NAME && st->u.str.s) ? st->u.str.s : "Type1";
    const bp_val *cidf = NULL;
    bool compuesta = false, tipo2 = false, es_tt = false;
    if (strcmp(sub, "Type0") == 0) {
        bp_val *ds = bp_dict_get_resolved(doc, arena, fd, "DescendantFonts");
        if (ds && ds->type == BP_VAL_ARRAY && ds->u.arr.len >= 1) cidf = bp_resolve(doc, arena, ds->u.arr.items[0]);
        else if (ds && ds->type == BP_VAL_DICT) cidf = ds;
        if (!cidf || cidf->type != BP_VAL_DICT) return NULL;
        bp_val *cst = bp_dict_get_resolved(doc, arena, cidf, "Subtype");
        tipo2 = cst && cst->type == BP_VAL_NAME && strcmp(cst->u.str.s, "CIDFontType2") == 0;
        compuesta = true;
    } else if (strcmp(sub, "TrueType") == 0) {
        es_tt = true;
    } else if (strcmp(sub, "Type3") == 0) {
        *invalida = false;
        return NULL;
    }
    *invalida = false;
    bp_val *desc = bp_dict_get_resolved(doc, arena, compuesta ? cidf : fd, "FontDescriptor");
    if (desc && desc->type != BP_VAL_DICT) desc = NULL;
    bp_val *ff = desc ? bp_dict_get_resolved(doc, arena, desc, "FontFile2") : NULL;
    int pista = KFP_PISTA_SFNT;
    if (desc && (!ff || ff->type != BP_VAL_STREAM)) {
        ff = bp_dict_get_resolved(doc, arena, desc, "FontFile3");
        pista = KFP_PISTA_AUTO;
    }
    if (desc && (!ff || ff->type != BP_VAL_STREAM)) {
        ff = bp_dict_get_resolved(doc, arena, desc, "FontFile");
        pista = KFP_PISTA_TYPE1;
    }
    kf_prog *prog = (ff && ff->type == BP_VAL_STREAM) ? kf_prog_de(c, doc, arena, ff, pista) : NULL;
    bool sustituta = !prog, la_suya = false;
    int por_glifo = KF_SIN_GLIFO;
    int asia = -1, estilo_asia = 0;
    c->dir = dir;
    bool sin_asia = false;
    bool puede_asia = false; /* puede acabar siendo de Asia oriental por lo que diga /ToUnicode */
    if (sustituta && !compuesta) prog = kf_prog_simbolos(c, doc, arena, fd);
    if (!prog) {
        const int cara = kf_cara(doc, arena, compuesta ? cidf : fd, desc);
        if (!compuesta) prog = kf_prog_times(c, doc, arena, fd, cara);
        if (!prog && !kf_familia_estandar(kf_nombre(doc, arena, compuesta ? cidf : fd))) {
            prog = kf_prog_llamado(c, doc, arena, compuesta ? cidf : fd, dir);
            la_suya = prog && !compuesta;
        }
        if (prog && compuesta && kfp_cmap(prog->fp, 3, 1, 0) < 0) prog = NULL; /* se busca por Unicode: ha de tenerlo */
        if (prog && compuesta) por_glifo = KF_SU_GLIFO;
        if (!prog && compuesta) {
            puede_asia = true;
            const int e = kf_asia_de_orden(bp_dict_get_resolved(
                doc, arena, bp_dict_get_resolved(doc, arena, cidf, "CIDSystemInfo"), "Ordering"));
            estilo_asia = kf_asia_estilo(kf_nombre(doc, arena, cidf), cara);
            if (e >= 0) prog = kf_prog_asia(c, dir, e, estilo_asia);
            estilo_asia = estilo_asia << 4 | cara;
            asia = e;
            sin_asia = !prog && kf_hay_quien_de();
            if (prog || (sin_asia && e >= 0)) puede_asia = false;
        }
        if (!prog) prog = kf_sustituto(c, dir, cara);
        const char *nm = kf_nombre(doc, arena, compuesta ? cidf : fd);
        if (prog && compuesta && kf_familia_estandar(nm) && (strncmp(nm, "Arial", 5) == 0 || (nm[0] != 'H' && strstr(nm, "New"))))
            por_glifo = kf_numera_como_core(prog->fp) ? KF_GLIFO_ARIAL : KF_GLIFO_CORE;
    }
    if (!prog) return NULL;
    bp_kf_fuente *f = (bp_kf_fuente *)calloc(1, sizeof(bp_kf_fuente));
    if (!f) {
        kf_falta(c);
        return NULL;
    }
    f->prog = prog;
    f->compuesta = compuesta;
    f->sustituta = sustituta;
    f->estrechar = sustituta && prog->obj_num >= 0 && /* Symbol y ZapfDingbats, tampoco */
                   !kf_familia_estandar(kf_nombre(doc, arena, compuesta ? cidf : fd));
    f->la_suya = la_suya;
    kfp_matriz(prog->fp, f->fm);
    f->sin_tablas = c->tablas >= KF_MAX_TABLAS;
    const size_t antes = c->bytes;
    if (compuesta) kf_cargar_compuesta(c, doc, arena, fd, cidf, f, tipo2);
    if (tipo2 && kf_cid_es_glifo(doc, arena, cidf)) f->por_glifo = (uint8_t)por_glifo;
    if (puede_asia) {
        const int e = kf_asia_de_unicode(&f->unicode);
        kf_prog *q = e >= 0 ? kf_prog_asia(c, dir, e, estilo_asia >> 4) : NULL;
        if (e >= 0) asia = e;
        if (q) {
            f->prog = q;
            kfp_matriz(q->fp, f->fm);
            if (f->por_glifo) f->por_glifo = KF_GLIFO_CORE; /* ya no es Arial: por el Unicode del glifo */
            sin_asia = false;
        }
    }
    f->asia = (uint8_t)(asia + 1);
    f->estilo_asia = (uint8_t)estilo_asia;
    f->sin_asia = sin_asia && asia >= 0;
    if (!compuesta) kf_cargar_simple(doc, arena, fd, desc, f, es_tt);
    /* cada diccionario lee su CMap, su /W y su /W2 aunque los comparta con otros: cuentan en el tope */
    const size_t rangos = ((size_t)f->cmap.n + (size_t)f->notdef.n + (size_t)f->unicode.n) * sizeof(kf_rango);
    const size_t suyo = sizeof(bp_kf_fuente) + (f->con_tablas ? 0 : rangos) + (size_t)f->n_anchos * sizeof(kf_ancho) +
                        (size_t)f->n_verts * sizeof(kf_vert) + f->n_c2g * sizeof(uint16_t);
    if (bp_reserva_faltas() != reservas || bp_cuenta_perdida(doc)) { /* vale solo para esta página: otra la volverá a leer y a contar */
        c->bytes = antes;
        c->medias += suyo + (f->con_tablas ? rangos : 0u);
        return f;
    }
    if (f->con_tablas) c->tablas += rangos;
    c->bytes += suyo;
    return f;
}

/* huella de un diccionario de fuente directo (sin resolver referencias: se cuentan por su número) */
static uint64_t kf_huella(const bp_val *v, int prof, uint64_t h, int *presu) {
    if (!v || prof > 8 || (*presu)-- <= 0) return h * 1099511628211ULL + 7u;
    h = (h ^ (uint64_t)v->type) * 1099511628211ULL;
    switch (v->type) {
    case BP_VAL_BOOL: h = (h ^ (uint64_t)v->u.b) * 1099511628211ULL; break;
    case BP_VAL_INT: h = (h ^ (uint64_t)v->u.i) * 1099511628211ULL; break;
    case BP_VAL_REAL: {
        uint64_t b;
        memcpy(&b, &v->u.r, sizeof(b));
        h = (h ^ b) * 1099511628211ULL;
        break;
    }
    case BP_VAL_NAME:
    case BP_VAL_STR:
        for (size_t i = 0; v->u.str.s && i < v->u.str.len; i++) h = (h ^ (uint8_t)v->u.str.s[i]) * 1099511628211ULL;
        break;
    case BP_VAL_ARRAY:
        for (int i = 0; i < v->u.arr.len && *presu > 0; i++) h = kf_huella(v->u.arr.items[i], prof + 1, h, presu);
        break;
    case BP_VAL_DICT:
        for (int i = 0; i < v->u.dict.len && *presu > 0; i++) {
            for (const char *k = v->u.dict.kvs[i].key; k && *k; k++) h = (h ^ (uint8_t)*k) * 1099511628211ULL;
            h = kf_huella(v->u.dict.kvs[i].val, prof + 1, h, presu);
        }
        break;
    case BP_VAL_REF: h = (h ^ (uint64_t)(uint32_t)v->u.ref.num) * 1099511628211ULL; break;
    case BP_VAL_STREAM: h = (h ^ (uint64_t)(uint32_t)v->u.stream.obj_num) * 1099511628211ULL; break;
    default: break;
    }
    return h;
}

static void kf_presupuestos(bp_cuenta *c, int wpx, int hpx) {
    double lienzos = KF_PINTURA_LIENZOS * (double)wpx * (double)hpx;
    __atomic_store_n(&c->pasos, KF_MAX_PASOS, __ATOMIC_RELAXED);
    __atomic_store_n(&c->baratas, KF_MAX_PASOS, __ATOMIC_RELAXED);
    __atomic_store_n(&c->pintura, (int64_t)(lienzos > KF_MAX_PINTURA ? lienzos : KF_MAX_PINTURA), __ATOMIC_RELAXED);
    __atomic_store_n(&c->sueltas, KF_MAX_SUELTAS, __ATOMIC_RELAXED);
}

/* La caché de fuentes del documento; se crea la primera vez (NULL si no hay memoria). */
static struct bp_kf_cache *kf_cache(bp_doc *doc) {
    struct bp_kf_cache *c = __atomic_load_n(&doc->kf, __ATOMIC_ACQUIRE);
    if (c) return c;
    pthread_mutex_lock(&doc->cache_mu);
    c = doc->kf;
    if (!c) {
        c = (struct bp_kf_cache *)calloc(1, sizeof(struct bp_kf_cache));
        if (c) {
            pthread_mutex_init(&c->mu, NULL);
            c->cuenta = &doc->cuenta;
            c->ade = kf_ade_crear(doc);
            kf_presupuestos(c->cuenta, 0, 0);
            __atomic_store_n(&doc->kf, c, __ATOMIC_RELEASE);
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return c;
}

void bp_kf_reintentar(bp_doc *doc) {
    struct bp_kf_cache *c = doc ? kf_cache(doc) : NULL;
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    c->faltas = 0;
    pthread_mutex_unlock(&c->mu);
}

void bp_kf_pagina(bp_doc *doc, int wpx, int hpx) {
    struct bp_kf_cache *c = doc ? kf_cache(doc) : NULL;
    if (!c) return;
    bp_kf_reintentar(doc);
    static uint32_t paginas;
    bp_cuenta *const cuenta = bp_cuenta_de(doc);
    kf_presupuestos(cuenta, wpx, hpx);
    if (cuenta == &doc->cuenta) return;
    do cuenta->pagina = __atomic_add_fetch(&paginas, 1u, __ATOMIC_RELAXED);
    while (cuenta->pagina == 0u);
    free(cuenta->letras);
    cuenta->letras = NULL;
    cuenta->n_letras = cuenta->cap_letras = 0u;
}

bool bp_kf_gastar(bp_doc *doc, double unidades) {
    bp_cuenta *c = bp_cuenta_de(doc);
    int64_t coste = (int64_t)(unidades > 0.0 ? fmin(unidades, 1e18) : 0.0);
    int64_t q = __atomic_load_n(&c->pintura, __ATOMIC_RELAXED);
    do {
        if (q < coste) { /* no cabe: no se pinta, y las que sí quepan siguen pintándose */
            bp_cupo.usos++;
            return false;
        }
    } while (!__atomic_compare_exchange_n(&c->pintura, &q, q - coste, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return true;
}

/* El coste, con la caja de los puntos en el lienzo y las filas que cruzan sus aristas. */
static double kf_coste_caja(double x0, double y0, double x1, double y1, double filas, double margen, int w, int h) {
    x0 = fmax(x0 - margen, 0.0);
    y0 = fmax(y0 - margen, 0.0);
    x1 = fmin(x1 + margen, (double)w);
    y1 = fmin(y1 + margen, (double)h);
    if (!(x1 > x0 && y1 > y0)) return BP_KF_PINTURA_FIJO;
    if (margen > 0.0) filas *= 2.0; /* el trazo tiene dos bordes por arista */
    double cortes = filas / (y1 - y0); /* cortes por fila, de media */
    return (x1 - x0) * (y1 - y0) + BP_KF_COSTE_ARISTA * filas * log2(2.0 + cortes) + BP_KF_PINTURA_FIJO;
}

/* El coste sin recorrer la ruta, si su parte entera, que es lo que se cobra, es seguro la que saldría de recorrerla: las cuentas son
 * otras y redondean distinto. Se acota lo que pueden separarse, y si entre las dos puede haber un entero, false. */
static bool kf_coste_resumen(bp_mat ctm, const bp_path *ruta, const bp_kf_resumen *r, double margen, int w, int h, double *c) {
    if (ctm.b != 0.0 || ctm.c != 0.0 || !(r->x0 <= r->x1) || r->suelto || r->puntos != ruta->pt_len) return false;
    double xa, ya, xb, yb;
    bp_mat_apply(ctm, r->x0, r->y0, &xa, &ya);
    bp_mat_apply(ctm, r->x1, r->y1, &xb, &yb);
    const double x0 = fmin(xa, xb), y0 = fmin(ya, yb), x1 = fmax(xa, xb), y1 = fmax(ya, yb), n = (double)r->puntos;
    if (!(y0 >= 0.0 && y1 <= (double)h)) return false; /* recortada por arriba o por abajo, las filas no son las de la cadena */
    /* lo que baila una coordenada, entre colocar el punto, llevarlo al lienzo y ponerle el margen */
    const double bx = 0x1p-48 * (fabs(ctm.a) * fmax(fabs(r->x0), fabs(r->x1)) + fabs(ctm.e) + margen + (double)w);
    const double by = 0x1p-48 * (fabs(ctm.d) * fmax(fabs(r->y0), fabs(r->y1)) + fabs(ctm.f) + margen + (double)h);
    const double ancho = fmin(x1 + margen, (double)w) - fmax(x0 - margen, 0.0), alto = fmin(y1 + margen, (double)h) - fmax(y0 - margen, 0.0);
    if (!(ancho > 4.0 * bx && alto > 4.0 * by)) return false; /* si toca el lienzo o no, puede depender del redondeo */
    const double filas = fabs(ctm.d) * r->alto, bf = 4.0 * n * (by + 0x1p-50 * filas), veces = margen > 0.0 ? 2.0 : 1.0;
    *c = kf_coste_caja(x0, y0, x1, y1, filas, margen, w, h);
    const double cortes = veces * filas / alto;
    const double baile = 2.0 * (bx * (double)h + by * (double)w) + 0x1p-46 * *c +
                         BP_KF_COSTE_ARISTA * ((log2(2.0 + cortes) + 1.5) * veces * bf + 3.0 * cortes * by);
    const double resto = *c - floor(*c);
    return resto > baile && resto < 1.0 - baile;
}

#define KF_COSTE_BLOQUE 64
double bp_kf_coste(bp_mat ctm, const bp_path *ruta, const bp_kf_resumen *res, double margen, int w, int h) {
    double c;
    if (res && kf_coste_resumen(ctm, ruta, res, margen, w, h, &c)) return c;
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300, filas = 0.0;
    const double alto = (double)h;
    for (int si = 0; si < ruta->sub_len; si++) {
        const int n = BP_SUB_COUNT(&ruta->subs[si]);
        const bp_pt *q = ruta->pts + ruta->subs[si].start;
        double yc[1 + KF_COSTE_BLOQUE], ya = 0.0; /* y de los puntos, llevada a [0, h] (un NaN, a 0) */
        for (int k = 0; k < n; k += KF_COSTE_BLOQUE) { /* por bloques, para que el compilador lo vectorice */
            const int m = n - k < KF_COSTE_BLOQUE ? n - k : KF_COSTE_BLOQUE;
            for (int i = 0; i < m; i++) {
                double px, py;
                bp_mat_apply(ctm, q[k + i].x, q[k + i].y, &px, &py);
                x0 = fmin(x0, px);
                y0 = fmin(y0, py);
                x1 = fmax(x1, px);
                y1 = fmax(y1, py);
                yc[1 + i] = fmin(fmax(py, 0.0), alto);
            }
            if (k == 0) yc[0] = ya = yc[1];
            for (int i = 0; i < m; i++) filas += fabs(yc[1 + i] - yc[i]); /* filas del lienzo que cruza la arista */
            yc[0] = yc[m];
        }
        if (n > 0) filas += fabs(ya - yc[0]); /* la que cierra el subcamino */
    }
    return kf_coste_caja(x0, y0, x1, y1, filas, margen, w, h);
}

int bp_kf_gastar_ruta(bp_doc *doc, bp_mat ctm, const bp_path *ruta, const bp_kf_resumen *res, double margen, int w, int h) {
    if (bp_kf_gastar(doc, bp_kf_coste(ctm, ruta, res, margen, w, h))) return ruta->sub_len;
    bp_cuenta *c = bp_cuenta_de(doc);
    double q = (double)__atomic_load_n(&c->pintura, __ATOMIC_RELAXED);
    bp_path p = *ruta;
    int bien = 0, mal = ruta->sub_len; /* los primeros `bien` caben; los primeros `mal`, no */
    for (int k = 1; k < mal; k *= 2) { /* a saltos desde el principio: si no cabe casi nada, cuesta casi nada */
        p.sub_len = k;
        if (bp_kf_coste(ctm, &p, NULL, margen, w, h) <= q) bien = k;
        else mal = k;
    }
    while (mal - bien > 1) {
        p.sub_len = bien + (mal - bien) / 2;
        if (bp_kf_coste(ctm, &p, NULL, margen, w, h) <= q) bien = p.sub_len;
        else mal = p.sub_len;
    }
    p.sub_len = bien;
    return bien > 0 && bp_kf_gastar(doc, bp_kf_coste(ctm, &p, NULL, margen, w, h)) ? bien : 0;
}

bool bp_kf_sueltas(bp_doc *doc, size_t n) {
    bp_cuenta *c = bp_cuenta_de(doc);
    if (n > 512) return false;
    bp_cupo.usos++; /* una textura guardada no las gastaría en otra página */
    return __atomic_sub_fetch(&c->sueltas, (int64_t)n, __ATOMIC_RELAXED) >= 0;
}

bool bp_kf_queda(bp_doc *doc) {
    bp_cuenta *c = bp_cuenta_de(doc);
    if (__atomic_load_n(&c->pintura, __ATOMIC_RELAXED) >= (int64_t)BP_KF_PINTURA_FIJO) return true;
    bp_cupo.usos++;
    return false;
}

void bp_kf_nombre(char dst[KF_NOMBRE_MAX + 1], const char *nombre) {
    const size_t n = strlen(nombre);
    if (n <= KF_NOMBRE_MAX) {
        memcpy(dst, nombre, n + 1);
        return;
    }
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)nombre[i]) * 1099511628211ULL;
    memcpy(dst, nombre, KF_NOMBRE_MAX - 16);
    snprintf(dst + KF_NOMBRE_MAX - 16, 17, "%016llx", (unsigned long long)h);
}

const bp_kf_fuente *bp_kf_buscar(bp_doc *doc, const bp_val *resources, const char *nombre) {
    if (!doc) return NULL;
    struct bp_kf_cache *c = kf_cache(doc);
    if (!c) return NULL;
    const char *dir = __atomic_load_n(&doc->font_dir, __ATOMIC_ACQUIRE);
    if (!dir) dir = kf_dir_sistema;
    bp_arena arena;
    bp_arena_init(&arena, 16 * 1024);
    bp_kf_fuente *f = NULL;
    errno = 0;
    bool con_recursos = resources && resources->type == BP_VAL_DICT && nombre && nombre[0];
    bp_val *fs = con_recursos ? bp_dict_get_resolved(doc, &arena, resources, "Font") : NULL;
    bp_val *crudo = NULL;
    if (fs && fs->type == BP_VAL_DICT) {
        crudo = bp_dict_get(fs, nombre);
        const bool corto = strlen(nombre) < KF_NOMBRE_MAX;
        for (int i = 0; !crudo && !corto && i < fs->u.dict.len; i++) {
            const char *k = fs->u.dict.kvs[i].key;
            char con_huella[KF_NOMBRE_MAX + 1];
            if (strncmp(k, nombre, KF_NOMBRE_MAX - 16) != 0) continue;
            bp_kf_nombre(con_huella, k);
            if (strcmp(con_huella, nombre) == 0) crudo = fs->u.dict.kvs[i].val;
        }
    } else if (fs && fs->type == BP_VAL_ARRAY && fs->u.arr.len > 0) crudo = fs->u.arr.items[0]; /* ExtGState */
    if (!crudo) {
        pthread_mutex_lock(&c->mu);
        f = kf_defecto(c, doc, &arena, dir);
        pthread_mutex_unlock(&c->mu);
    } else {
        uint64_t clave;
        if (crudo->type == BP_VAL_REF) {
            clave = KF_CLAVE_REF(crudo->u.ref.num);
        } else {
            /* 4.096 nodos bastan para distinguir un diccionario de fuente simple entero (sus /Widths y
             * /Differences son unos cientos) y acotan lo que cuesta cada cambio de fuente */
            int presu = 4096;
            clave = kf_huella(crudo, 0, 1469598103934665603ULL, &presu) & 0x7FFFFFFFFFFFFFFFULL;
        }
        if (clave == 0) clave = 1; /* el 0 marca un hueco libre del índice */
        pthread_mutex_lock(&c->mu);
        int i = kf_indice_buscar(&c->ent_ind, clave);
        const bool falla = i < 0 && kf_fallo(&c->fallan[0], clave, &i);
        if (i >= 0) f = c->ent[i];
        else if (!falla && c->faltas >= KF_MAX_FALTAS) bp_reserva_falto();
        else if (!falla && !bp_dec_agotada(doc)) { /* si lo está, esta página se queda sin ella, y las demás la leerán */
            bp_cuenta aparte = {0}, *const fuera = bp_cuenta_abrir(&aparte);
            kf_presupuestos(&aparte, 0, 0);
            const unsigned reservas = bp_reserva_faltas();
            bp_val *fd = bp_resolve(doc, &arena, crudo);
            bool invalida = false;
            const int faltas = c->faltas;
            f = kf_cargar(c, doc, &arena, fd, dir, &invalida);
            if (!f && invalida) f = kf_defecto(c, doc, &arena, dir);
            bp_cuenta_abrir(fuera);
            bp_dec_cobrar(doc, &aparte);
            if (c->n >= c->cap) {
                int ncap = c->cap ? c->cap * 2 : 16;
                bp_kf_fuente **np = (bp_kf_fuente **)realloc(c->ent, (size_t)ncap * sizeof(*np));
                if (np) {
                    c->ent = np;
                    c->cap = ncap;
                }
            }
            /* sin su programa por falta de memoria, la página se queda sin ella. Si le ha fallado otra cosa, sirve en esta. */
            const bool a_medias = bp_reserva_faltas() != reservas || aparte.sin_pila;
            if (a_medias && c->faltas == faltas && f && c->n < c->cap && c->medias <= KF_MAX_MEDIAS) {
                kf_falta(c);
                c->ent[c->n] = f;
                kf_fallan_poner(c, &c->fallan[0], clave, c->n);
                c->n++;
            } else if (!a_medias && c->faltas == faltas && c->n < c->cap && kf_indice_poner(&c->ent_ind, clave, c->n)) {
                c->ent[c->n] = f; /* también NULL: «no se puede dibujar» se recuerda */
                c->n++;
            } else {
                if (f != c->defecto) kf_fuente_liberar(f);
                f = NULL;
                if (c->faltas != faltas || bp_reserva_faltas() != reservas) kf_fallan_poner(c, &c->fallan[0], clave, -1);
            }
        }
        pthread_mutex_unlock(&c->mu);
    }
    bp_arena_free(&arena);
    return f;
}

bool bp_kf_tiene(bp_doc *doc, int escritura, int estilo, uint32_t u) {
    struct bp_kf_cache *const c = doc ? kf_cache(doc) : NULL;
    if (!c || !kf_letra_visible(u)) return false;
    const char *dir = __atomic_load_n(&doc->font_dir, __ATOMIC_ACQUIRE);
    if (!dir) dir = kf_dir_sistema;
    int gid = 0;
    bool luego = false;
    pthread_mutex_lock(&c->mu);
    c->dir = dir;
    const unsigned sin_letra = c->sin_letra;
    kf_prog *const p = kf_prog_asia(c, dir, escritura, estilo);
    const bool hay = (p && kf_tt_por_unicode(p->fp, u) > 0) || kf_buscar_letra(c, escritura, estilo << 4 | estilo, !p, u, &gid, NULL, &luego) || luego;
    if (hay) c->sin_letra = sin_letra;
    pthread_mutex_unlock(&c->mu);
    return hay;
}

void bp_kf_cache_recortar(struct bp_kf_cache *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    for (int i = 0; i < c->n_progs; i++) {
        kf_prog *p = c->progs[i];
        pthread_mutex_lock(&p->mu);
        if (p->memos == 0) { /* si no, otra página está trazando texto con ellas */
            for (int g = 0; g < p->n_glifos; g++) {
                free(p->g[g]);
                p->g[g] = NULL;
            }
            atomic_fetch_sub_explicit(&c->bytes_glifos, p->bytes, memory_order_relaxed);
            p->bytes = 0;
            kf_planos_vaciar(p);
        }
        pthread_mutex_unlock(&p->mu);
    }
    pthread_mutex_unlock(&c->mu);
    kf_taller_liberar(atomic_exchange_explicit(&c->taller, NULL, memory_order_acquire));
}

void bp_kf_cache_liberar(struct bp_kf_cache *c) {
    if (!c) return;
    kf_ade_liberar(c->ade); /* lo primero: sus hilos leen del documento */
    for (int i = 0; i < c->n; i++) {
        if (c->ent[i] != c->defecto) kf_fuente_liberar(c->ent[i]);
    }
    kf_fuente_liberar(c->defecto);
    free(c->ent);
    kf_indice_liberar(&c->ent_ind);
    kf_indice_liberar(&c->fallan[0]);
    kf_indice_liberar(&c->fallan[1]);
    kf_indice_liberar(&c->prog_ind);
    kf_indice_liberar(&c->letras);
    free(c->sin_cara);
    for (int i = 0; i < 16; i++) free(c->orden[i]);
    for (int i = 0; i < c->n_progs; i++) kf_prog_liberar(c->progs[i]);
    free(c->progs);
    kf_taller_liberar(atomic_load_explicit(&c->taller, memory_order_relaxed));
    for (int i = 0; i < KF_N_COLECCIONES; i++) free(c->de_cid[i].v);
    pthread_mutex_destroy(&c->mu);
    free(c);
}

/* trazado */
/* Reparte entre los vértices de los subtrayectos de r desde el punto `desde` el área que les falta (def, por punto
 * desde `desde`, la de las curvas de un tramo): cada vértice se mueve por la normal de la recta entre sus vecinos lo
 * que da al polígono esa área, 2 · def / |siguiente − anterior|, si no pasa de dos tolerancias. El contorno se toma
 * cerrado, y si acaba en su primer punto, los dos son uno. */
static void kf_devolver_area(bp_path *r, int desde, const double *def, double plano) {
    for (int s = 0; s < r->sub_len; s++) {
        int m = BP_SUB_COUNT(&r->subs[s]), ini = r->subs[s].start;
        if (ini < desde || m < 3) continue;
        bp_pt *q = r->pts + ini;
        const double *e = def + (ini - desde);
        bool unido = q[m - 1].x == q[0].x && q[m - 1].y == q[0].y;
        int v = unido ? m - 1 : m;
        if (v < 3) continue;
        bp_pt ant = q[v - 1], pri = q[0];
        for (int j = 0; j < v; j++) {
            bp_pt act = q[j], sig = j + 1 < v ? q[j + 1] : pri;
            double dj = (j == 0 && unido) ? e[0] + e[m - 1] : e[j];
            double ux = sig.x - ant.x, uy = sig.y - ant.y, l2 = ux * ux + uy * uy;
            if (dj != 0.0 && l2 > 0.0) {
                double k = 2.0 * dj / l2, dx = k * uy, dy = -k * ux;
                if (dx * dx + dy * dy <= 4.0 * plano * plano) {
                    q[j].x += dx;
                    q[j].y += dy;
                }
            }
            ant = act;
        }
        if (unido) q[m - 1] = q[0];
    }
}

/* Que *def (*cap entradas, ceros) tenga al menos n entradas, las nuevas a cero; false si no hay memoria. */
static bool kf_def_crecer(double **def, int *cap, int n) {
    if (n <= *cap) return true;
    int nc = *cap ? *cap : 256;
    while (nc < n) nc *= 2;
    double *nd = (double *)realloc(*def, (size_t)nc * sizeof(double));
    if (!nd) return false;
    memset(nd + *cap, 0, (size_t)(nc - *cap) * sizeof(double));
    *def = nd;
    *cap = nc;
    return true;
}

/* Contorno de g con la matriz m, aplanado con la tolerancia `plano` sin perder el área de las curvas. */
static void kf_emitir(const kf_glifo *g, bp_mat m, double plano, bp_path *ruta) {
    const float *xy = g->xy;
    int k = 0, desde = ruta->pt_len, cap = 0;
    double *def = NULL;
    bool repartir = true;
    double x, y, x1, y1, x2, y2, cx = 0.0, cy = 0.0;
    for (int i = 0; i < g->n_ops && ruta->pt_len < BP_KF_MAX_PUNTOS; i++) {
        int antes = ruta->pt_len - 1;
        double d = 0.0;
        switch (g->ops[i]) {
        case KFP_MOVE:
            bp_mat_apply(m, xy[k], xy[k + 1], &x, &y);
            k += 2;
            bp_path_move(ruta, x, y);
            cx = x;
            cy = y;
            break;
        case KFP_LINE:
            bp_mat_apply(m, xy[k], xy[k + 1], &x, &y);
            k += 2;
            bp_path_line(ruta, x, y);
            cx = x;
            cy = y;
            break;
        case KFP_QUAD:
            bp_mat_apply(m, xy[k], xy[k + 1], &x1, &y1);
            bp_mat_apply(m, xy[k + 2], xy[k + 3], &x, &y);
            k += 4;
            d = bp_path_cubic_area(ruta, cx + (2.0 / 3.0) * (x1 - cx), cy + (2.0 / 3.0) * (y1 - cy),
                                   x + (2.0 / 3.0) * (x1 - x), y + (2.0 / 3.0) * (y1 - y), x, y, plano);
            cx = x;
            cy = y;
            break;
        case KFP_CUBIC:
            bp_mat_apply(m, xy[k], xy[k + 1], &x1, &y1);
            bp_mat_apply(m, xy[k + 2], xy[k + 3], &x2, &y2);
            bp_mat_apply(m, xy[k + 4], xy[k + 5], &x, &y);
            k += 6;
            d = bp_path_cubic_area(ruta, x1, y1, x2, y2, x, y, plano);
            cx = x;
            cy = y;
            break;
        case KFP_CLOSE:
            bp_path_close(ruta);
            break;
        default:
            break;
        }
        if (d == 0.0 || !repartir || antes < desde || ruta->pt_len - 1 != antes + 1) continue;
        repartir = kf_def_crecer(&def, &cap, ruta->pt_len - desde);
        if (!repartir) continue;
        def[antes - desde] += 0.5 * d;
        def[antes + 1 - desde] += 0.5 * d;
    }
    if (def && repartir && kf_def_crecer(&def, &cap, ruta->pt_len - desde)) kf_devolver_area(ruta, desde, def, plano);
    free(def);
}

static uint64_t kf_plano_huella(int gid, const double clave[5]) {
    uint64_t h = 1469598103934665603ULL ^ (uint64_t)(uint32_t)gid;
    for (int i = 0; i < 5; i++) {
        uint64_t b;
        memcpy(&b, &clave[i], sizeof(b));
        h = (h ^ b) * 1099511628211ULL;
        h ^= h >> 29;
    }
    return h;
}

static inline bool kf_plano_es(const kf_plano *e, int gid, const double clave[5]) {
    return e->gid == gid && memcmp(e->clave, clave, sizeof(e->clave)) == 0;
}

/* Hueco de la tabla de planos de p para (gid, clave): el que la tiene o el vacío donde iría. */
static int kf_plano_hueco(const kf_prog *p, int gid, const double clave[5]) {
    int m = p->cap_planos - 1;
    for (int i = (int)(kf_plano_huella(gid, clave) & (uint64_t)m);; i = (i + 1) & m) {
        const kf_plano *e = p->planos[i];
        if (!e || kf_plano_es(e, gid, clave)) return i;
    }
}

/* Guarda e en la tabla de p si cabe en el tope del documento (y entonces es de la tabla); false si no. */
static bool kf_plano_guardar(kf_prog *p, kf_plano *e, size_t bytes) {
    if (atomic_load_explicit(&p->doc->bytes_planos, memory_order_relaxed) + bytes > KF_MAX_CACHE_PLANOS) return false;
    if (2 * (p->n_planos + 1) > p->cap_planos) { /* carga <= 1/2 */
        int nc = p->cap_planos ? 2 * p->cap_planos : 256;
        kf_plano **nt = (kf_plano **)calloc((size_t)nc, sizeof(*nt));
        if (!nt) return false;
        kf_plano **vieja = p->planos;
        int vc = p->cap_planos;
        p->planos = nt;
        p->cap_planos = nc;
        for (int i = 0; i < vc; i++) {
            if (vieja[i]) p->planos[kf_plano_hueco(p, vieja[i]->gid, vieja[i]->clave)] = vieja[i];
        }
        free(vieja);
    }
    if (atomic_fetch_add_explicit(&p->doc->bytes_planos, bytes, memory_order_relaxed) + bytes > KF_MAX_CACHE_PLANOS) {
        atomic_fetch_sub_explicit(&p->doc->bytes_planos, bytes, memory_order_relaxed); /* otro programa se adelantó */
        return false;
    }
    p->planos[kf_plano_hueco(p, e->gid, e->clave)] = e;
    p->n_planos++;
    p->bytes_planos += bytes;
    return true;
}

static const bp_kf_resumen kf_resumen_nada = {1e300, 1e300, -1e300, -1e300, 0.0, 0.0, 0.0, 0.0, 1e300, 0, false, {true, true}};

/* Añade a r el resumen de un glifo puesto en (tx, ty). Sumar no cambia el orden, así que la caja es la de los puntos ya puestos. */
static inline void kf_resumir(bp_kf_resumen *r, const bp_kf_resumen *g, double tx, double ty) {
    r->x0 = fmin(r->x0, g->x0 + tx);
    r->y0 = fmin(r->y0, g->y0 + ty);
    r->x1 = fmax(r->x1, g->x1 + tx);
    r->y1 = fmax(r->y1, g->y1 + ty);
    r->alto += g->alto;
    r->area += g->area;
    r->largo += g->largo;
    r->error += g->error;
    r->firme = fmin(r->firme, g->firme);
    r->puntos += g->puntos;
    r->suelto = r->suelto || g->suelto;
    r->huecos[0] = r->huecos[0] && g->huecos[0];
    r->huecos[1] = r->huecos[1] && g->huecos[1];
}

/* Las cajas y las áreas de los contornos de t, y de ellas su resumen. Un contorno sin apenas área puede tenerla de un signo
 * o de otro según dónde se ponga: con uno así no se dice nada de los huecos. Tampoco si hay muchos contornos de los dos sentidos: buscar
 * de quién es hueco cada uno costaría más que lo que ahorra. */
static bp_kf_resumen kf_resumen_de(const bp_path *t) {
    enum { MIRAR = 32 }; /* menos que los vecinos que mira bp_kf_del_reves */
    bp_kf_resumen r = kf_resumen_nada, c[MIRAR];
    bool dudas = false, hay[2] = {false, false};
    for (int s = 0; s < t->sub_len; s++) {
        const bp_pt *p = t->pts + t->subs[s].start;
        const int m = BP_SUB_COUNT(&t->subs[s]);
        bp_kf_resumen g = kf_resumen_nada;
        g.puntos = m;
        g.suelto = m < 2;
        for (int k = 0; k < m; k++) {
            const bp_pt a = p[k > 0 ? k - 1 : m - 1];
            g.x0 = fmin(g.x0, p[k].x);
            g.y0 = fmin(g.y0, p[k].y);
            g.x1 = fmax(g.x1, p[k].x);
            g.y1 = fmax(g.y1, p[k].y);
            g.alto += fabs(p[k].y - a.y);
            g.area += (a.x - p[0].x) * (p[k].y - p[0].y) - (p[k].x - p[0].x) * (a.y - p[0].y);
        }
        const double lado = g.x1 - g.x0 + g.y1 - g.y0;
        if (m > 2) {
            g.largo = (double)m * lado;
            g.error = 0x1p-48 * g.largo * g.largo;
            if (!(fabs(g.area) > 1e-6 * lado * lado)) dudas = true;
            else g.firme = (fabs(g.area) - g.error) / g.largo;
            hay[g.area > 0.0] = true;
        }
        kf_resumir(&r, &g, 0.0, 0.0);
        if (s < MIRAR) c[s] = g;
    }
    r.huecos[0] = !hay[0] && !dudas;
    r.huecos[1] = !hay[1] && !dudas;
    if (dudas || !hay[0] || !hay[1] || t->sub_len > MIRAR) return r;
    const bool menor = r.area < 0.0; /* el sentido que será hueco, si alguno lo es: el contrario al del conjunto */
    bool hueco = true;
    for (int s = 0; s < t->sub_len && hueco; s++) {
        if (c[s].puntos < 3 || (c[s].area > 0.0) != menor) continue;
        hueco = false;
        for (int j = 0; j < t->sub_len && !hueco; j++) {
            hueco = c[j].area * c[s].area < 0.0 && c[s].x0 >= c[j].x0 && c[s].x1 <= c[j].x1 && c[s].y0 >= c[j].y0 && c[s].y1 <= c[j].y1;
        }
    }
    r.huecos[menor] = hueco;
    return r;
}

/* El contorno del glifo g aplanado con la parte lineal de m y la tolerancia `plano`, con p->mu tomado: de
 * la tabla del programa o construido ahora (*temporal si no cupo en ella o faltó memoria: lo libera quien llama). Aplanar
 * sin la traslación hace que el resultado no dependa de dónde cae el glifo, y que valga para todas sus
 * apariciones con el mismo tamaño y giro. */
static const kf_plano *kf_plano_de(kf_prog *p, int gid, kf_glifo *g, bp_mat m, double plano, bool *temporal) {
    *temporal = false;
    const double clave[5] = {m.a, m.b, m.c, m.d, plano};
    if (g->ultimo && kf_plano_es(g->ultimo, gid, clave)) return g->ultimo;
    if (p->cap_planos > 0) {
        const kf_plano *e = p->planos[kf_plano_hueco(p, gid, clave)];
        if (e) return g->ultimo = e;
    }
    const unsigned reservas = bp_reserva_faltas();
    kf_taller *const taller = kf_taller_tomar(p->doc);
    if (!taller) return NULL;
    bp_path *const t = &taller->plano;
    bp_path_reset(t);
    kf_emitir(g, (bp_mat){m.a, m.b, m.c, m.d, 0.0, 0.0}, plano, t);
    size_t bytes = sizeof(kf_plano) + (size_t)t->pt_len * sizeof(bp_pt) + (size_t)t->sub_len * sizeof(uint32_t);
    kf_plano *e = (kf_plano *)malloc(bytes);
    if (e) {
        e->gid = gid;
        memcpy(e->clave, clave, sizeof(clave));
        e->n_pts = t->pt_len;
        e->n_subs = t->sub_len;
        e->pts = (bp_pt *)(e + 1);
        e->subs = (uint32_t *)(e->pts + t->pt_len);
        if (t->pt_len) memcpy(e->pts, t->pts, (size_t)t->pt_len * sizeof(bp_pt));
        for (int i = 0; i < t->sub_len; i++) e->subs[i] = t->subs[i].count_closed;
        e->res = kf_resumen_de(t);
        if (!g->a_medias && bp_reserva_faltas() == reservas && kf_plano_guardar(p, e, bytes)) g->ultimo = e;
        else *temporal = true;
    }
    kf_taller_dejar(p->doc, taller);
    return e;
}

/* Pone en la cadena el glifo aplanado, trasladado a (tx, ty): lo que harían un bp_path_move por subtrayecto y sus
 * bp_path_line y bp_path_close, de una vez (el subtrayecto recién abierto sigue abierto). */
static void kf_poner(const kf_plano *e, double tx, double ty, bp_path *ruta) {
    if (e->n_subs == 0 || !bp_path_grow_pts(ruta, e->n_pts) || !bp_path_grow_subs(ruta, e->n_subs)) return;
    if (ruta->sub_len > 0 && ruta->subs[ruta->sub_len - 1].count_closed == 1u) { /* un punto suelto: lo quita el siguiente */
        ruta->sub_len--;
        ruta->pt_len--;
    }
    int ini = ruta->pt_len;
    bp_pt *d = ruta->pts + ini;
    for (int k = 0; k < e->n_pts; k++) {
        d[k].x = e->pts[k].x + tx;
        d[k].y = e->pts[k].y + ty;
    }
    bp_subpath *sub = ruta->subs + ruta->sub_len;
    for (int s = 0; s < e->n_subs; s++) {
        sub[s].start = ini;
        sub[s].count_closed = e->subs[s];
        ini += BP_SUB_COUNT(&sub[s]);
    }
    sub += e->n_subs - 1;
    const bp_pt pluma = ruta->pts[BP_SUB_CLOSED(sub) ? sub->start : ini - 1];
    ruta->pt_len = ini;
    ruta->sub_len += e->n_subs;
    ruta->cur_x = pluma.x;
    ruta->cur_y = pluma.y;
    ruta->has_cur = true;
}

/* Glifos (de la tabla del programa) de una cadena a la espera de ponerse en ella: se ponen por tandas, con
 * el sitio reservado de una vez en vez de ir creciendo el trayecto. */
#define KF_TANDA 64
typedef struct kf_tanda {
    struct {
        const kf_plano *e;
        double tx, ty;
    } v[KF_TANDA];
    int n;
} kf_tanda;

static void kf_tanda_poner(kf_tanda *t, bp_path *ruta) {
    int64_t pts = 0, subs = 0;
    for (int i = 0; i < t->n; i++) {
        pts += t->v[i].e->n_pts;
        subs += t->v[i].e->n_subs;
    }
    if (pts < INT32_MAX / 2 && subs < INT32_MAX / 2) {
        bp_path_grow_pts(ruta, (int)pts);
        bp_path_grow_subs(ruta, (int)subs);
    }
    for (int i = 0; i < t->n; i++) kf_poner(t->v[i].e, t->v[i].tx, t->v[i].ty, ruta);
    t->n = 0;
}

static inline bool kf_mat_ok(bp_mat m) {
    return fabs(m.a) < 1e12 && fabs(m.b) < 1e12 && fabs(m.c) < 1e12 && fabs(m.d) < 1e12 && fabs(m.e) < 1e15 &&
           fabs(m.f) < 1e15;
}

bool bp_kf_es_vertical(const bp_kf_fuente *f) { return f && f->vertical; }

bool bp_kf_es_sustituta(const bp_kf_fuente *f) { return f && f->sustituta; }

size_t bp_kf_primer_codigo(const bp_kf_fuente *f, const uint8_t *bytes, size_t len) {
    uint32_t cod, cid;
    bool espacio;
    return f && f->compuesta ? (size_t)kf_sig_cid(f, bytes, len, 0, &cod, &cid, &espacio) : 1u;
}

void bp_kf_memo_soltar(bp_kf_memo *memo) {
    if (memo->prog) {
        pthread_mutex_lock(&memo->prog->mu);
        memo->prog->memos--;
        pthread_mutex_unlock(&memo->prog->mu);
    }
    memset(memo, 0, sizeof(*memo));
}

void bp_kf_trazar(const bp_kf_fuente *f, const uint8_t *bytes, size_t len, const bp_kf_estado *e,
                  bp_path *ruta, double *dx, double *dy, bool *hubo) {
    double tx = 0.0, ty = 0.0;
    if (hubo) *hubo = false;
    if (e && e->res) *e->res = kf_resumen_nada;
    if (!f || !bytes || !e) {
        if (dx) *dx = 0.0;
        if (dy) *dy = 0.0;
        return;
    }
    const kfp_fuente *const fp = f->prog->fp;
    double tam = fabs(e->tam) < 1e9 ? e->tam : 0.0;
    double th = fabs(e->th) < 1e6 ? e->th : 1.0;
    double tc = fabs(e->tc) < 1e9 ? e->tc : 0.0, tw = fabs(e->tw) < 1e9 ? e->tw : 0.0;
    double subida = fabs(e->subida) < 1e9 ? e->subida : 0.0;
    bool pinta = ruta && tam != 0.0 && kf_mat_ok(e->tm) && kf_mat_ok(e->ctm) && e->w > 0 && e->h > 0;
    bp_mat fm = {f->fm[0], f->fm[1], f->fm[2], f->fm[3], f->fm[4], f->fm[5]};
    double plano = bp_aplanado(e->ctm, BP_APLANADO_PX);
    /* la parte lineal de glifo -> usuario y de glifo -> lienzo es la misma para todos los que no se estrechan */
    bp_mat lin = bp_mat_mul(bp_mat_mul(fm, (bp_mat){tam * th, 0.0, 0.0, tam, 0.0, 0.0}), e->tm), lin_px = bp_mat_mul(lin, e->ctm);
    const double mg = e->margen + 2.0;
    if (pinta) {
        bp_mat td = bp_mat_mul(e->tm, e->ctm);
        if (fabs(tam) * hypot(td.c, td.d) < BP_KF_ALTO_MINIMO) pinta = false;
    }
    /* La cadena entera con el cerrojo del programa: sus cachés de glifos y de contornos aplanados. Con memo, solo para lo que no
     * esté en él: los glifos y los contornos de las tablas no se mueven ni se sueltan mientras viva el programa. */
    bp_kf_memo *const memo = f->compuesta ? NULL : e->memo;
    if (memo && memo->prog != f->prog) {
        bp_kf_memo_soltar(memo);
        pthread_mutex_lock(&f->prog->mu);
        f->prog->memos++;
        pthread_mutex_unlock(&f->prog->mu);
        memo->prog = f->prog;
    }
    kf_prog *prog = f->prog; /* el de la letra, casi siempre el de f; otro solo sin memo (kf_otra_cara) */
    if (!memo) pthread_mutex_lock(&prog->mu);
    kf_tanda tanda;
    tanda.n = 0;
    int64_t puntos = ruta ? ruta->pt_len : 0; /* los de la ruta más los de la tanda pendiente */
    size_t pos = 0;
    while (pos < len) {
        int gid;
        double w0;
        bool espacio = false;
        uint32_t cid = 0, u = 0;
        const kf_vert *vert = NULL;
        bool por_numero = false; /* gid sale de kf_tt_por_cid */
        if (!f->compuesta) {
            int c = bytes[pos++];
            gid = f->gid[c];
            w0 = f->ancho[c];
            espacio = (c == 32);
        } else {
            uint32_t cod = 0;
            int n = kf_sig_cid(f, bytes, len, pos, &cod, &cid, &espacio);
            pos += (size_t)n;
            if (f->sustituta && f->unicode_por_cid) {
                gid = kf_rango_buscar(&f->unicode, cid, 4, &u) ? kf_tt_por_unicode(fp, u & ~KF_GIRA) : 0;
                if (u & KF_GIRA) gid = kfp_vertical(fp, gid);
            } else if (f->sustituta) {
                gid = kf_rango_buscar(&f->unicode, cod, n, &u) ? kf_tt_por_unicode(fp, u) : 0;
                uint32_t gira = 0;
                if (f->giro.n > 0 && kf_rango_buscar(&f->giro, cid, 4, &gira) &&
                    ((gira & KF_GIRA) || (gira >= 0xFE10 && gira < 0xFE20) || (gira >= 0xFE30 && gira < 0xFE50))) { /* o ya con el número de la forma */
                    gid = kfp_vertical(fp, gid);
                    u |= KF_GIRA;
                }
                if (gid == 0) por_numero = (gid = kf_tt_por_cid(fp, f->por_glifo, cid)) > 0;
            }
            else if (f->c2g) gid = cid < f->n_c2g ? f->c2g[cid] : 0;
            else if (f->por_charset) gid = kfp_gid_cid(fp, cid);
            else gid = cid <= 65535u ? (int)cid : 0;
            if (gid < 0 && f->notdef.n > 0) { /* la fuente no tiene ese CID */
                cid = kf_cid_notdef(f, cod, n);
                gid = kfp_gid_cid(fp, cid);
            }
            if (gid < 0) gid = 0;
            w0 = f->dw;
            int lo = 0, hi = f->n_anchos;
            while (lo < hi) { /* último tramo con c0 <= cid */
                int mid = (lo + hi) / 2;
                if (f->anchos[mid].c0 <= cid) lo = mid + 1;
                else hi = mid;
            }
            if (lo > 0 && cid <= f->anchos[lo - 1].c1) w0 = f->anchos[lo - 1].w;
            if (por_numero && !kf_tt_cuadra(f, cid, gid, w0)) gid = 0;
            if (f->n_verts > 0) {
                lo = 0;
                hi = f->n_verts;
                while (lo < hi) {
                    int mid = (lo + hi) / 2;
                    if (f->verts[mid].c0 <= cid) lo = mid + 1;
                    else hi = mid;
                }
                if (lo > 0 && cid <= f->verts[lo - 1].c1) vert = &f->verts[lo - 1];
            }
        }
        if (hubo) *hubo = true;
        if (pinta && puntos >= BP_KF_MAX_PUNTOS) pinta = false;
        const bool otra = (gid == 0 || f->sin_asia) && pinta && f->asia && kf_letra_visible(u & ~KF_GIRA);
        if (otra || prog != f->prog) {
            if (tanda.n > 0) kf_tanda_poner(&tanda, ruta); /* sin el cerrojo, sus contornos se pueden soltar */
            pthread_mutex_unlock(&prog->mu);
            kf_prog *const q = otra ? kf_otra_cara(f, u & ~KF_GIRA, &gid, e->falta) : NULL;
            const kf_prog *const antes = prog;
            prog = q ? q : f->prog;
            pthread_mutex_lock(&prog->mu);
            if (e->falta && *e->falta) break;
            if (q && (u & KF_GIRA)) gid = kfp_vertical(q->fp, gid);
            if (prog != antes) {
                double m[6];
                kfp_matriz(prog->fp, m);
                fm = (bp_mat){m[0], m[1], m[2], m[3], m[4], m[5]};
                lin = bp_mat_mul(bp_mat_mul(fm, (bp_mat){tam * th, 0.0, 0.0, tam, 0.0, 0.0}), e->tm);
                lin_px = bp_mat_mul(lin, e->ctm);
            }
        }
        if (pinta || w0 < 0.0) {
            bool temporal = false;
            const bool cabe = gid >= 0 && gid < prog->n_glifos;
            kf_glifo *g = cabe ? __atomic_load_n(&prog->g[gid], __ATOMIC_ACQUIRE) : NULL;
            if (g && g->coste > KF_CARA && e->pagina && (!e->falta || __atomic_load_n(&g->pagina, __ATOMIC_RELAXED) != e->pagina)) g = NULL;
            if (!g && cabe && e->falta) {
                *e->falta = true;
                break;
            }
            if (!g) {
                if (memo) pthread_mutex_lock(&prog->mu);
                g = kf_glifo_de(prog, gid, &temporal);
                if (memo) pthread_mutex_unlock(&prog->mu);
            }
            if (w0 < 0.0) /* sin /Widths: el avance del programa */
                w0 = (g && g->avance >= 0.0f) ? (double)g->avance * fm.a : 0.0;
            if (pinta && g && g->n_ops > 0 && !(f->sustituta && gid == 0)) { /* sin glifo en la sustituta */
                /* glifo -> texto (con tamaño, escala, subida y la pluma) -> usuario */
                double ox = tx, oy = ty + subida;
                if (f->vertical) { /* el origen vertical está en (w0/2, vy) del glifo, o donde diga /W2 */
                    ox -= (vert ? (double)vert->vx : 0.5 * w0) * tam * th;
                    oy -= (vert ? (double)vert->vy : f->dw2_vy) * tam;
                }
                /* una letra más ancha que lo que avanza en el PDF (una Arial Narrow servida con Arial) se estrecha
                 * hasta caber: si no, se monta en la siguiente. Si es la cara que se pide, unos anchos casi iguales son
                 * redondeo u otra versión de ella, y se deja como es */
                const double av = f->estrechar && !f->vertical ? (double)g->avance * fm.a : 0.0;
                const double estrecha = w0 > 0.0 && av > w0 + 0.001 && !(f->la_suya && w0 >= 0.98 * av) ? w0 / av : 1.0;
                bp_mat par = {tam * th * estrecha, 0.0, 0.0, tam, ox, oy};
                bp_mat gm = bp_mat_mul(bp_mat_mul(fm, par), e->tm);
                if (estrecha == 1.0) gm = (bp_mat){lin.a, lin.b, lin.c, lin.d, gm.e, gm.f};
                /* casi todos caen enteros en el lienzo, y se ve con lo más que pueden alejarse de su origen, sin mirar su caja */
                const double ax = fmax(fabs(g->x0), fabs(g->x1)), ay = fmax(fabs(g->y0), fabs(g->y1));
                const double rx = fabs(lin_px.a) * ax + fabs(lin_px.c) * ay, ry = fabs(lin_px.b) * ax + fabs(lin_px.d) * ay;
                double px, py;
                bp_mat_apply(e->ctm, gm.e, gm.f, &px, &py);
                bool cae = fabs(gm.e) < 1e9 && fabs(gm.f) < 1e9 && px - rx > 0.0 && px + rx < (double)e->w && py - ry > 0.0 && py + ry < (double)e->h;
                if (!cae) {
                    bp_mat gd = bp_mat_mul(gm, e->ctm);
                    double bx[4], by[4];
                    bp_mat_apply(gd, g->x0, g->y0, &bx[0], &by[0]);
                    bp_mat_apply(gd, g->x1, g->y0, &bx[1], &by[1]);
                    bp_mat_apply(gd, g->x0, g->y1, &bx[2], &by[2]);
                    bp_mat_apply(gd, g->x1, g->y1, &bx[3], &by[3]);
                    double mnx = fmin(fmin(bx[0], bx[1]), fmin(bx[2], bx[3]));
                    double mxx = fmax(fmax(bx[0], bx[1]), fmax(bx[2], bx[3]));
                    double mny = fmin(fmin(by[0], by[1]), fmin(by[2], by[3]));
                    double mxy = fmax(fmax(by[0], by[1]), fmax(by[2], by[3]));
                    bool fuera = (mxx < -mg || mnx > (double)e->w + mg || mxy < -mg || mny > (double)e->h + mg);
                    bool sano = fabs(mnx) < 1e12 && fabs(mxx) < 1e12 && fabs(mny) < 1e12 && fabs(mxy) < 1e12;
                    cae = !fuera && sano;
                }
                if (cae && kf_mat_ok(gm)) {
                    bool ap_temporal = false;
                    const kf_plano *ap = memo ? (const kf_plano *)memo->plano[gid % BP_KF_MEMO] : NULL;
                    if (!ap || !kf_plano_es(ap, gid, (const double[5]){gm.a, gm.b, gm.c, gm.d, plano})) {
                        if (memo) pthread_mutex_lock(&prog->mu);
                        ap = kf_plano_de(prog, gid, g, gm, plano, &ap_temporal);
                        if (memo) pthread_mutex_unlock(&prog->mu);
                        if (memo && ap && !ap_temporal) memo->plano[gid % BP_KF_MEMO] = ap;
                    }
                    if (ap) puntos += ap->n_pts;
                    if (ap && e->res) kf_resumir(e->res, &ap->res, gm.e, gm.f);
                    if (ap && ap_temporal) { /* no cupo en la tabla: se pone ya, tras los pendientes, y se suelta */
                        kf_tanda_poner(&tanda, ruta);
                        kf_poner(ap, gm.e, gm.f, ruta);
                        free((void *)ap);
                    } else if (ap) {
                        if (tanda.n == KF_TANDA) kf_tanda_poner(&tanda, ruta);
                        tanda.v[tanda.n].e = ap;
                        tanda.v[tanda.n].tx = gm.e;
                        tanda.v[tanda.n].ty = gm.f;
                        tanda.n++;
                    }
                }
            }
            if (temporal) free(g);
        }
        if (f->vertical) {
            ty += (vert ? (double)vert->w1 : f->dw2_w1) * tam + tc + (espacio ? tw : 0.0);
        } else {
            tx += (w0 * tam + tc + (espacio ? tw : 0.0)) * th;
        }
    }
    if (tanda.n > 0) kf_tanda_poner(&tanda, ruta);
    if (!memo) pthread_mutex_unlock(&prog->mu);
    if (!(fabs(tx) < 1e15)) tx = 0.0;
    if (!(fabs(ty) < 1e15)) ty = 0.0;
    if (dx) *dx = tx;
    if (dy) *dy = ty;
}

#include "fuentes/kripta_lectura.inc"
