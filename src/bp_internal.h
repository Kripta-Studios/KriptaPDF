/* SPDX-License-Identifier: AGPL-3.0-only */
#include "kripta_profile.h" /* las macros KRIPTA_*, antes que nada */
#include "sistema/kripta_x86.h" /* variantes y suma fundida de x86-64 */
#ifndef BP_INTERNAL_H
#define BP_INTERNAL_H

#include "kret_pdf_engine.h"
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "color/kripta_cmyk.h" /* DeviceCMYK a RGB */
#include "sistema/kripta_prioridad.h" /* hilos con la prioridad del que llama */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <errno.h>
#include <io.h>
#include <fcntl.h>
static inline int64_t bp_pread_fd(int fd, uint8_t *dst, size_t want, uint64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    size_t done = 0;
    while (done < want) {
        size_t rem = want - done;
        DWORD chunk = rem > 0x40000000u ? 0x40000000u : (DWORD)rem;
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        uint64_t cur = off + (uint64_t)done;
        ov.Offset = (DWORD)(cur & 0xFFFFFFFFULL);
        ov.OffsetHigh = (DWORD)(cur >> 32);
        DWORD got = 0;
        if (!ReadFile(h, dst + done, chunk, &got, &ov)) {
            if (GetLastError() == ERROR_HANDLE_EOF) break;
            return -1;
        }
        if (got == 0) break;
        done += (size_t)got;
    }
    return (int64_t)done;
}
/* Abre un fichero para leerlo, sin impedir que otros programas lo cambien, lo muevan o lo borren. `ruta`, en UTF-8 (o, si no
 * lo es, en la página de códigos del sistema). */
static inline HANDLE bp_abrir_lectura(const char *ruta) {
    enum { TOPE = 32768 };
    wchar_t *w = (wchar_t *)malloc(TOPE * sizeof(wchar_t));
    HANDLE h = INVALID_HANDLE_VALUE;
    if (w && (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ruta, -1, w, TOPE) > 0 ||
              MultiByteToWideChar(CP_ACP, 0, ruta, -1, w, TOPE) > 0)) {
        h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    }
    const DWORD e = GetLastError(); /* free puede cambiarlo */
    free(w);
    SetLastError(e);
    return h;
}
/* Proyecta un fichero entero en memoria, solo para leer (NULL si no existe, está vacío o pasa de `tope`). Si no se puede porque al proceso le
 * faltan memoria o descriptores, lo cuenta como una reserva fallida y deja errno en ENOMEM: con ellos puede estar. */
static inline const uint8_t *bp_proyectar_lectura(const char *ruta, size_t tope, size_t *n_out) {
    *n_out = 0;
    HANDLE fh = bp_abrir_lectura(ruta);
    if (fh == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e == ERROR_TOO_MANY_OPEN_FILES || e == ERROR_NOT_ENOUGH_MEMORY || e == ERROR_OUTOFMEMORY || e == ERROR_NO_SYSTEM_RESOURCES ||
            e == ERROR_COMMITMENT_LIMIT || e == ERROR_NOT_ENOUGH_QUOTA) {
            errno = ENOMEM;
            bp_reserva_falto();
        }
        return NULL;
    }
    LARGE_INTEGER sz;
    bool falto = false;
    const uint8_t *p = NULL;
    if (GetFileSizeEx(fh, &sz) && sz.QuadPart > 0 && (uint64_t)sz.QuadPart <= (uint64_t)tope) {
        HANDLE hmap = CreateFileMappingA(fh, NULL, PAGE_READONLY, 0, 0, NULL);
        if (hmap) {
            p = (const uint8_t *)MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(hmap);
        }
        if (p) *n_out = (size_t)sz.QuadPart;
        else falto = true;
    }
    CloseHandle(fh);
    if (falto) {
        errno = ENOMEM;
        bp_reserva_falto();
    }
    return p;
}
static inline void bp_soltar_proyeccion(const uint8_t *p, size_t n) {
    (void)n;
    if (p) UnmapViewOfFile(p);
}
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static inline int64_t bp_pread_fd(int fd, uint8_t *dst, size_t want, uint64_t off) {
    size_t done = 0;
    while (done < want) {
        ssize_t n = pread(fd, dst + done, want - done, (off_t)(off + (uint64_t)done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        done += (size_t)n;
    }
    return (int64_t)done;
}
/* Proyecta un fichero entero en memoria, solo para leer (NULL si no existe, está vacío o pasa de `tope`). Si no se puede porque al proceso le
 * faltan memoria o descriptores, lo cuenta como una reserva fallida y deja errno en ENOMEM: con ellos puede estar. */
static inline const uint8_t *bp_proyectar_lectura(const char *ruta, size_t tope, size_t *n_out) {
    *n_out = 0;
    int fd = open(ruta, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOMEM || errno == EMFILE || errno == ENFILE || errno == EAGAIN) {
            errno = ENOMEM;
            bp_reserva_falto();
        }
        return NULL;
    }
    struct stat st;
    void *p = MAP_FAILED;
    errno = 0;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && (uint64_t)st.st_size <= (uint64_t)tope) {
        p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    const int fallo = errno;
    close(fd);
    errno = fallo;
    if (p == MAP_FAILED) {
        if (errno == ENOMEM || errno == EAGAIN || errno == ENFILE) {
            errno = ENOMEM;
            bp_reserva_falto();
        }
        return NULL;
    }
    *n_out = (size_t)st.st_size;
    return (const uint8_t *)p;
}
static inline void bp_soltar_proyeccion(const uint8_t *p, size_t n) {
    if (p) munmap((void *)p, n);
}
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Arena / Memory Helpers */

#include "sistema/kripta_reserva.h" /* malloc, calloc y realloc que cuentan lo que falla */
typedef struct bp_arena_block {
    struct bp_arena_block *next;
    size_t used;
    size_t cap;
    _Alignas(8) uint8_t data[]; /* en 32 bits, lo de antes mide 12 bytes */
} bp_arena_block;

typedef struct bp_arena {
    bp_arena_block *head;
    size_t default_cap;
    size_t total; /* bytes de sus bloques */
    struct bp_guiones_pagina *guiones; /* los patrones de guiones largos que hay en ella (bp_guiones_largos) */
    struct bp_leidos *leidos; /* los objetos que ya se han leído en ella (kripta_objetos_grandes.inc) */
    struct bp_arena *lee;     /* otra que dura más y donde se leen los objetos, o NULL si es en ella */
    struct bp_arena *sueltos; /* con lee: donde van las lecturas que no se recuerdan, para que en esta no quede nada que dependa de ellas */
    size_t leido;             /* bytes que se han leído en ella por ser la lee de otra */
    bool falta;               /* alguna petición se quedó sin memoria */
    bool lleno;               /* alguna no cabía en tope: no es falta de memoria, y pasa siempre con lo mismo */
    size_t tope;              /* bytes que pueden sumar sus bloques, o 0 si no hay tope */
} bp_arena;

/* Las veces que a este hilo le ha faltado memoria al leer objetos. Lo leído mientras cambia puede estar a medias (un diccionario sin sus
 * últimas claves, una lista más corta), y la página que lo use, también. */
extern _Thread_local unsigned bp_faltas;
static inline void *bp_o_falta(void *p) {
    if (!p) bp_faltas++;
    return p;
}

static inline void bp_arena_init(bp_arena *a, size_t block_cap) {
    a->head = NULL;
    a->leidos = NULL;
    a->guiones = NULL;
    a->lee = a->sueltos = NULL;
    a->leido = 0;
    a->falta = a->lleno = false;
    a->tope = 0;
    a->total = 0;
    a->default_cap = block_cap ? block_cap : (64 * 1024);
}

static inline void *bp_arena_alloc(bp_arena *a, size_t size) {
    size = (size + 7u) & ~(size_t)7u;
    bp_arena_block *b = a->head;
    if (!b || b->used + size > b->cap) {
        size_t cap = a->default_cap;
        if (size > cap) cap = size;
        if (a->tope && (a->total > a->tope || cap > a->tope - a->total)) {
            a->lleno = true;
            return NULL;
        }
        b = (bp_arena_block *)bp_o_falta(malloc(sizeof(bp_arena_block) + cap));
        if (!b) {
            a->falta = true;
            return NULL;
        }
        b->next = a->head;
        b->used = 0;
        b->cap = cap;
        a->head = b;
        a->total += cap;
    }
    void *p = b->data + b->used;
    b->used += size;
    return p;
}

static inline char *bp_arena_strdup(bp_arena *a, const char *s, size_t n) {
    char *p = (char *)bp_arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static inline void bp_arena_free(bp_arena *a) {
    bp_arena_block *b = a->head;
    while (b) {
        bp_arena_block *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
    a->leidos = NULL;
    a->guiones = NULL;
    a->total = 0;
}

/* Números */

/* Lee en p[0..end-p) un número `[+-]cifras[.cifras][e[+-]cifras]` y deja en *v el double más cercano: `12.34`, `+12.3400` y
 * `012.34` dan el mismo. Devuelve dónde acaba; *cifras (si no es NULL) dice si tenía alguna (sin ellas *v es 0). */
const uint8_t *bp_leer_numero(const uint8_t *p, const uint8_t *end, double *v, bool *cifras);
/* Un número con un menos dentro, como `0.00-408` o `30-5`, está mal escrito, y se lee como MuPDF y PDFium: vale lo de antes del menos y
 * el resto se salta. q es donde lo deja bp_leer_numero; devuelve dónde acaba todo, o q si lo que sigue no es un menos. */
const uint8_t *bp_numero_resto(const uint8_t *q, const uint8_t *end);

/* Los w octetos de s son contenido con números que acaba de escribir snprintf: si el programa que usa el motor tiene otro separador
 * decimal (setlocale), lo cambia por el punto. Ese contenido no lleva comas ni nada de fuera de ASCII que no sea eso. Devuelve cuántos
 * octetos quedan. */
static inline int bp_con_punto(char *s, int w) {
    int k = 0;
    for (int i = 0; i < w; i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c != ',' && c < 0x80) s[k++] = s[i];
        else if (k == 0 || s[k - 1] != '.') s[k++] = '.';
    }
    if (k < w) s[k] = '\0';
    return k;
}

/* 2D Double-Precision Affine Matrix */
/* PDF matrix [a b c d e f]: x' = a*x + c*y + e, y' = b*x + d*y + f */
typedef struct bp_mat {
    double a, b, c, d, e, f;
} bp_mat;

static inline bp_mat bp_mat_identity(void) {
    bp_mat m = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    return m;
}

/* Concatenate: result applies m1 first, then m2 (PDF: CTM_new = M * CTM_old -> bp_mat_mul(M, CTM)) */
static inline bp_mat bp_mat_mul(bp_mat m1, bp_mat m2) {
    bp_mat r;
    r.a = m1.a * m2.a + m1.b * m2.c;
    r.b = m1.a * m2.b + m1.b * m2.d;
    r.c = m1.c * m2.a + m1.d * m2.c;
    r.d = m1.c * m2.b + m1.d * m2.d;
    r.e = m1.e * m2.a + m1.f * m2.c + m2.e;
    r.f = m1.e * m2.b + m1.f * m2.d + m2.f;
    return r;
}

/* ¿Tiene los ejes en los de la página, tal cual o girados un cuarto de vuelta? */
static inline bool bp_mat_de_cuartos(bp_mat m) { return (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0); }

static inline void bp_mat_apply(bp_mat m, double x, double y, double *ox, double *oy) {
    *ox = m.a * x + m.c * y + m.e;
    *oy = m.b * x + m.d * y + m.f;
}

static inline bool bp_mat_invert(bp_mat m, bp_mat *inv) {
    double det = m.a * m.d - m.b * m.c;
    if (!(fabs(det) >= 1e-300)) return false; /* singular, o NaN (inf - inf con coeficientes enormes) */
    double id = 1.0 / det;
    inv->a =  m.d * id;
    inv->b = -m.b * id;
    inv->c = -m.c * id;
    inv->d =  m.a * id;
    inv->e = -(inv->a * m.e + inv->c * m.f);
    inv->f = -(inv->b * m.e + inv->d * m.f);
    /* con una matriz infinita, o casi singular, la inversa no es finita: tampoco hay inversa útil */
    return isfinite(inv->a) && isfinite(inv->b) && isfinite(inv->c) && isfinite(inv->d) && isfinite(inv->e) &&
           isfinite(inv->f);
}

/* s += n p q, con s en dos partes que no se solapan: n p q son enteros por un paso y por la matriz, y lo que se resta al ancla se
 * anula casi entero. volatile: con las opciones del motor el compilador reordena las sumas, y clang cambia fma por un producto y una
 * suma si la máquina no la tiene. */
static inline void bp_pat_sumar(double s[2], double n, double p, double q) {
    double (*volatile exacta)(double, double, double) = fma;
    volatile double a = n * p, b = a * q, t = s[0] + b, v = t - s[0], r = t - v;
    const double ea = exacta(n, p, -a), eb = exacta(a, q, -b);
    volatile double u = s[0] - r, w = b - v;
    s[0] = t;
    s[1] += u + w + eb + ea * q;
}

/* La red de un mosaico es la misma desde cualquiera de sus celdas. Con el ancla a más de 2^40 celdas no quedan bits para contarlas:
 * se lleva a la celda del origen de la superficie, en pasos enteros y sin perder los bits que tuviera. */
static inline bp_mat bp_pat_acercar(bp_mat m, double xs, double ys) {
    bp_mat inv;
    if (!bp_mat_invert(m, &inv)) return m;
    if (!(fmax(fabs(inv.e) / xs, fabs(inv.f) / ys) >= 1099511627776.0)) return m;
    for (int k = 0; k < 4; k++) { /* el número de la celda se redondea: la primera vez se queda cerca */
        const double i = floor(inv.e / xs), j = floor(inv.f / ys);
        if (!(fabs(i) + fabs(j) >= 1.0)) break;
        double e[2] = {m.e, 0.0}, f[2] = {m.f, 0.0};
        bp_pat_sumar(e, i, xs, m.a);
        bp_pat_sumar(e, j, ys, m.c);
        bp_pat_sumar(f, i, xs, m.b);
        bp_pat_sumar(f, j, ys, m.d);
        m.e = e[0] + e[1];
        m.f = f[0] + f[1];
        if (!bp_mat_invert(m, &inv)) break;
    }
    return m;
}

static inline double bp_mat_scale(bp_mat m) {
    double sx = hypot(m.a, m.b);
    double sy = hypot(m.c, m.d);
    return 0.5 * (sx + sy);
}

/* ¿Se nota que la CTM hace de la pluma una elipse (ISO 32000-1, 8.4.3.2)? Sí, si entre la dirección en la que el trazo
 * es más grueso y aquella en la que es más fino hay más de 1/8 de píxel de la página: en una textura sobremuestreada,
 * muestras (bp_surface) por esa cantidad. Los que no llegan a un píxel de la superficie en ninguna dirección siguen
 * siendo líneas finas, con su grosor en la opacidad. */
static inline bool bp_trazo_deformado(bp_mat m, double line_width, float muestras) {
    const double x = m.a * m.a + m.b * m.b, y = m.c * m.c + m.d * m.d, p = 2.0 * (m.a * m.c + m.b * m.d);
    if (!(fabs(x - y) + fabs(p) > 1e-6 * (x + y))) return false;
    const double dif = sqrt((x - y) * (x - y) + p * p); /* de los cuadrados de los dos valores singulares */
    const double mayor = sqrt(0.5 * (x + y + dif)), menor = sqrt(fmax(0.5 * (x + y - dif), 0.0));
    const double visible = 0.125 * (muestras > 1.0f ? (double)muestras : 1.0);
    return line_width * mayor > 1.0 && line_width * mayor < 1e6 && line_width * (mayor - menor) > visible &&
           menor > 1e-6 * mayor;
}

/* El grosor con que se pinta un trazo de line_width en una superficie con esas muestras por píxel (bp_surface). El 0 es la
 * línea más fina del dispositivo, de un píxel de la página (ISO 32000-1, 8.4.3.2), y no de una muestra: en la textura de un
 * formulario o en la celda de un patrón, las que tiene un píxel. Donde una muestra es un píxel, sigue siendo 0. */
static inline double bp_trazo_ancho(double line_width, bp_mat m, float muestras) {
    if (line_width > 0.0 || !(muestras > 0.0f) || muestras == 1.0f) return line_width;
    return (double)muestras / fmax(bp_mat_scale(m), 1e-12);
}

/* Lo que mide como poco un trazo en esa superficie, en muestras, para acotar lo que toca: con grosor 0, un píxel de la página. */
static inline double bp_trazo_minimo(double line_width, float muestras) {
    return line_width > 0.0 || !(muestras > 1.0f) ? 1.0 : (double)muestras;
}

/* Tolerancia de aplanado de las Bézier (operadores c, v e y y contornos de glifos), en píxeles de dispositivo. Con
 * la corrección de vértices de bp_path_cubic, la poligonal se aparta de la curva menos de 0,06 px y sin sesgo de
 * área: bastante menos que la subfila de 1/4 px del barrido. Más fina apenas mejora la cobertura y cada curva
 * da más aristas, que pagan los recortes y rellenos con decenas de miles de curvas. */
#define BP_APLANADO_PX 0.06

/* Tolerancia de las Bézier del contenido en una ruta que ya tiene BP_RUTA_PUNTOS_FINOS puntos: más holgada, para
 * acotar la memoria y las aristas de una ruta enorme sin dejar de dibujar nada. */
#define BP_APLANADO_PX_HOLGADO 0.25
#define BP_RUTA_PUNTOS_FINOS (1 << 22)

/* Norma espectral de la parte lineal de m: su mayor dilatación. */
static inline double bp_mat_norma(bp_mat m) {
    double f = m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d, det = m.a * m.d - m.b * m.c;
    return sqrt(0.5 * (f + sqrt(fmax(f * f - 4.0 * det * det, 0.0))));
}

/* `px` píxeles de dispositivo en unidades de usuario para bp_path_cubic: entre la norma espectral de la parte lineal de
 * la CTM, así que en ninguna dirección el error pasa de `px` en el dispositivo, también con una CTM anisótropa.
 * Acotada a [1e-6, 100]. */
static inline double bp_aplanado(bp_mat m, double px) {
    double s = bp_mat_norma(m);
    double r = s > 1e-6 ? px / s : px;
    return r < 1e-6 ? 1e-6 : (r > 100.0 ? 100.0 : r);
}

/* PDF Object Model */

typedef enum bp_val_type {
    BP_VAL_NULL = 0,
    BP_VAL_BOOL,
    BP_VAL_INT,
    BP_VAL_REAL,
    BP_VAL_NAME,
    BP_VAL_STR,
    BP_VAL_ARRAY,
    BP_VAL_DICT,
    BP_VAL_REF,
    BP_VAL_STREAM
} bp_val_type;

typedef struct bp_val bp_val;
typedef struct bp_dict_kv {
    const char *key;
    bp_val *val;
} bp_dict_kv;

struct bp_val {
    bp_val_type type;
    union {
        int b;
        int64_t i;
        double r;
        struct { const char *s; size_t len; } str;
        struct { bp_val **items; int len; int cap; } arr;
        /* obj_num: el objeto en que está, o 0. orden: los sitios de kvs por orden de clave, si es ancho (o NULL;
         * kripta_dic_ancho.inc) */
        struct { bp_dict_kv *kvs; int len; int cap; int obj_num; int *orden; } dict;
        struct { int num; int gen; } ref;
        struct {
            bp_val *dict;
            size_t data_off;   /* Offset into doc->data */
            size_t data_len;   /* Compressed/raw length in bytes */
            int obj_num;
            bool en_memoria;   /* imagen en línea (kripta_imagen_inline.inc): data_off es la dirección de los datos */
        } stream;
    } u;
};

/* Compact 8-byte XRef entry:
 * bits 62..63: type (0=free, 1=uncompressed offset, 2=in ObjStm)
 * bits 20..61: 42-bit file offset (type 1) or objstm num (type 2)
 * bits  0..19: 20-bit gen (type 1) or index inside objstm (type 2) */
typedef uint64_t bp_xref_entry;
#define BP_XREF_MAKE(type, high, low) \
    ((((uint64_t)(type) & 3ULL) << 62) | (((uint64_t)(high) & 0x3FFFFFFFFFFULL) << 20) | ((uint64_t)(low) & 0xFFFFFULL))
#define BP_XREF_TYPE(e) ((int)((e) >> 62))
#define BP_XREF_HIGH(e) (((e) >> 20) & 0x3FFFFFFFFFFULL)
#define BP_XREF_LOW(e)  ((uint32_t)((e) & 0xFFFFFULL))

/* Un objeto grande ya analizado que se queda en el documento (kripta_objetos_grandes.inc) */
#define BP_OG_SITIOS 64
#define BP_OG_BYTES ((size_t)128 << 20)
typedef struct bp_objeto_grande {
    int obj_num;
    int estado;
    bp_xref_entry donde;
    const struct bp_cifra *cifra;
    bp_val *val;
    bp_arena arena;
} bp_objeto_grande;

/* LRU ObjStm cache entry */
#if defined(KRIPTA_FIJO_OBJSTM) /* FIJO: caché de object streams mayor para el explorador */
#define BP_OBJSTM_CACHE_SLOTS 32
#else
#define BP_OBJSTM_CACHE_SLOTS 8
#endif

/* Lo que puede ocupar, ya analizado, un objeto de un object stream (7.5.7): un flujo de 250 KB se infla a 240 MB de «<<>>», que serían
 * 3 GB de valores. El que no cabe vale null: es un límite nuestro (anexo C), lo da su texto y es el mismo con cualquier número de
 * hilos. Cada byte de texto ocupa 58 como mucho (en un diccionario de nombres vacíos), y con BP_OBJSTM_TEXTO o menos no hay que mirarlo;
 * caben once millones de referencias. */
#define BP_OBJSTM_VALOR ((size_t)512 << 20)
#define BP_OBJSTM_TEXTO ((size_t)8 << 20)
#define BP_OBJSTM_NULOS 256 /* los que se recuerdan, para no volver a inflarlos; por el número de su object stream */

typedef struct bp_objstm_slot {
    int stm_obj_num;
    uint64_t lru_tick;
    uint8_t *buf;
    size_t buf_len;
    int n_objs;
    size_t first_off;
    int *obj_nums;
    size_t *obj_offs;
    bool parte; /* buf es solo el principio del flujo (objstm_hasta) */
} bp_objstm_slot;

/* Sparse page-tree index for deep/degenerate trees (e.g. 1M pages) */
typedef struct bp_page_tree_index {
    bool built;
    int count;
    int *page_objs;            /* page_objs[i] = object number of 0-based page i */
    /* Inherited attribute overrides (sorted by page index for O(log M) binary search) */
    int *mb_pages;
    double (*mb_rects)[4];
    int mb_count;
    int *rot_pages;
    int *rot_vals;
    int rot_count;
    int *res_pages;
    int *res_objs;             /* -1 if inline dict on pages node (use res_node_objs) */
    int *res_node_objs;
    int res_count;
    /* /CropBox heredado: desde la página crop_pages[k], el de crop_rects[crop_ind[k]], o ninguno si crop_ind[k] < 0 */
    int *crop_pages;
    int *crop_ind;
    double (*crop_rects)[4];
    int crop_count;
    bool sin_mem; /* falta algo por memoria: no vale, y se vuelve a intentar con la siguiente página */
} bp_page_tree_index;

/* Lo que lleva gastado una página de lo que puede descodificar y pintar. Cada bp_render_page y cada bp_extract_text llevan la
 * suya (bp_cuenta_abrir): con varias a la vez en un documento, lo que gasta o repone una no cambia las demás. Con __atomic,
 * porque los hilos que adelantan trabajo de la página (kripta_objstm_adelantado.inc) gastan de la misma. */
typedef struct bp_cuenta {
    int64_t dec_pagina;   /* bytes que ha dado bp_decode_stream (bp_dec_pagina) */
    int64_t dec_imagenes; /* los de las imágenes Flate o sin comprimir, que llevan su propia cuenta */
    int64_t dec_objstm;   /* los de los object streams: también los infla el explorador, que va por su lado (decode_objstm) */
    int64_t dec_capas;    /* los que ha dado para decidir qué capas se ven (bp_oc_visible) */
    int64_t pasos_capas;  /* y sus pasos */
    int64_t pintura;      /* lo que queda de pintura de texto (bp_kf_gastar) */
    int64_t sueltas;      /* letras que aún puede llenar una a una un patrón (bp_kf_sueltas) */
    long pasos;           /* lo que queda para construir contornos caros (kf_glifo_de) */
    long baratas;         /* y para los demás, y para probar si uno lo es */
    bool sin_pila;        /* no había memoria para la pila y algún formulario se ha quedado sin entrar (bp_pila_para_otro), o para pintar algo (bp_pintura_perdida) */
    bool dudosa;          /* sin memoria, algo se ha pintado de otra manera (bp_pintura_dudosa) */
    bool con_momentos;    /* algún grupo se compone con media y varianza (kripta_formulario_momentos.inc) */
    bool sin_momentos;    /* no puede ninguno, o es otra vez la página, sin eso (bp_pagina_hacer) */
    uint32_t color_hilos; /* imágenes repartidas en hilos solo por su color (bp_imagen_hilos_color) */
    uint32_t pagina;      /* la que dibuja, con un número distinto cada vez (bp_kf_pagina) */
    uint32_t n_letras, cap_letras; /* las letras que ya ha pagado, en letras: tabla abierta, de quien abre la cuenta */
    uint64_t *letras;
    bool lista;           /* lleva la de las imágenes pagadas: la de una página, y la de lo que se prueba a pintar en ella */
    bool honda;           /* hay pila de sobra: los formularios de dentro de otros se dibujan hasta BP_FORM_NIVELES_HONDA */
    bool hondo;           /* no la hay, y por eso alguno se ha quedado sin dibujar (bp_form_cabe) */
    struct bp_cuenta *de; /* si puede acabar sin cobrarse, la de la página: lo que esa ha pagado también vale */
    struct bp_img_pagadas *imagenes; /* kripta_imagen_guardada.inc; de quien abre la cuenta */
} bp_cuenta;
/* Topes de una página, de esa cuenta: las imágenes, y lo que se evalúa y se descodifica para saber qué capas se ven. */
#define BP_DEC_IMAGENES ((uint64_t)8 << 30)
#define BP_OC_PASOS ((int64_t)1 << 26)
#define BP_OC_BYTES ((int64_t)1 << 28) /* que se descodifican como mucho en cada página para decidirlas */

/* Resolved page handle */
typedef struct bp_page_resolved {
    int page_obj_num;
    bp_val *page_dict;         /* Allocated inside arena */
    bp_val *resources;         /* Inherited or own /Resources dict (resolved) */
    double media_box[4];
    double crop_box[4];
    bool has_crop_box;
    double user_unit;
    int rotate;
} bp_page_resolved;

/* Blend modes (ISO 32000-2 Table 136/137) */
typedef enum bp_blend_mode {
    BP_BM_NORMAL = 0,
    BP_BM_MULTIPLY,
    BP_BM_SCREEN,
    BP_BM_OVERLAY,
    BP_BM_DARKEN,
    BP_BM_LIGHTEN,
    BP_BM_COLOR_DODGE,
    BP_BM_COLOR_BURN,
    BP_BM_HARD_LIGHT,
    BP_BM_SOFT_LIGHT,
    BP_BM_DIFFERENCE,
    BP_BM_EXCLUSION,
    BP_BM_HUE,
    BP_BM_SATURATION,
    BP_BM_COLOR,
    BP_BM_LUMINOSITY
} bp_blend_mode;

/* Premultiplied or straight RGBA float/uint8 surface */
typedef struct bp_surface {
    int w, h;
    float *rgba;               /* Straight RGBA float [0..1], 4 floats per pixel (or premultiplied during group compositing) */
    bool premul;
    uint8_t *rgba8_direct;     /* Optional direct-to-RGBA8888 output (zero float surface for giant images on tiny RAM) */
    float muestras;            /* muestras por píxel de la página en cada eje (0 equivale a 1), o BP_MUESTRAS_HOJA; en la textura que
                                * se coloca en un grupo sobremuestreado, BP_TEX_DENSA o más si es densa */
} bp_surface;
#define BP_TEX_DENSA 4.0f /* la textura de una copia con BP_FORM_HOLGURA_DENSA texels por muestra (bp_tex_reduccion) */
#define BP_MUESTRAS_HOJA (-1.0f) /* una por píxel, como 0, y es una hoja directa (bp_form_hoja_directa) */

/* Mientras se dibuja una máscara suave de la que solo se van a mirar unas filas (bp_render_smask_lum_g): en la superficie de w x h
 * que empieza en rgba solo cuentan las [y0, y1); en las demás da igual lo que quede. NULL: en ninguna sobra nada. */
typedef struct bp_filas_utiles {
    const float *rgba;
    int w, h, y0, y1;
} bp_filas_utiles;
extern _Thread_local bp_filas_utiles bp_utiles;

/* Deja en [*y0, *y1) solo las que cuentan de surf. */
static inline void bp_utiles_de(const bp_surface *surf, int *y0, int *y1) {
    if (!bp_utiles.rgba || bp_utiles.rgba != surf->rgba || bp_utiles.w != surf->w || bp_utiles.h != surf->h) return;
    if (*y0 < bp_utiles.y0) *y0 = bp_utiles.y0;
    if (*y1 > bp_utiles.y1) *y1 = bp_utiles.y1;
}

/* Tramo de la fila y de la caja [x0, y0, x1, y1) en un vector de n píxeles de ancho w: la fila de la caja ampliada a
 * múltiplos de 64 píxeles desde el índice 0, sin lo que ya cubre el tramo de la fila anterior de la caja: [*a, *b),
 * vacío si *a >= *b. Las filas de la caja, en orden, dan tramos disjuntos que la cubren; un bucle por píxel hecho
 * tramo a tramo deja cada píxel en la misma posición respecto a su cuerpo vectorial y a su cola que el bucle sobre
 * [0, n) partido en trozos múltiplos de 64 (los trozos de P6). */
static inline void bp_caja_tramo(size_t n, int w, const int caja[4], int y, size_t *a, size_t *b) {
    size_t f = (size_t)y * (size_t)w;
    size_t lo = (f + (size_t)caja[0]) & ~(size_t)63;
    size_t hi = (f + (size_t)caja[2] + 63u) & ~(size_t)63;
    if (y > caja[1]) {
        size_t prev = (f - (size_t)w + (size_t)caja[2] + 63u) & ~(size_t)63;
        if (prev > lo) lo = prev;
    }
    *a = lo < n ? lo : n;
    *b = hi < n ? hi : n;
}

/* Recorte de una superficie a un paralelogramo (la /BBox de un formulario): sus cuatro lados, con la distancia con signo
 * n·p + d positiva hacia dentro, en píxeles. */
typedef struct bp_recorte {
    double nx[4], ny[4], d[4];
    bool junto; /* lo de dentro llega como mucho hasta él: su cobertura no se multiplica (bp_recorte_filas) */
} bp_recorte;

/* Un píxel de la orilla de un recorte: cuál es, lo que cubre el recorte de él y sitio para lo que haya en él. */
typedef struct bp_recorte_px {
    uint32_t i;
    float c;
    float antes[4];
} bp_recorte_px;
bool bp_recorte_de(const double caja[4], bp_mat m, bp_recorte *r);
bool bp_recorte_de_caja(const double caja[4], bp_mat m, int w, int h, bp_recorte *r);
void bp_recorte_columnas(const bp_recorte *r, int y0, int y1, int *x0, int *x1);
void bp_recorte_filas(bp_surface *s, const bp_recorte *r, int x0, int x1, int y0, int y1);
bool bp_recorte_dentro(const bp_recorte *r, int x0, int x1, int y0, int y1);
bp_recorte_px *bp_recorte_orilla(const bp_recorte *r, int w, int h, size_t *n);

/* Las texturas u8 premultiplicadas de los formularios (bp_surface sin rgba y con premul) llevan detrás, si son pequeñas
 * (bp_tex_con_piramide), su pirámide de reducción: el nivel l + 1 mide ceil(w_l / 2) × ceil(h_l / 2) y cada texel es la
 * media de los 2 × 2 del nivel l que cubre (los de fuera de la textura, transparentes). */
static inline bool bp_tex_con_piramide(int w, int h) { return (size_t)w * (size_t)h <= 128u * 128u; }
size_t bp_tex_bytes(int w, int h);
void bp_tex_piramide(uint8_t *tex, int w, int h);
/* Detrás de una textura de bp_tex_bytes va la caja [x0, y0, x1, y1) fuera de la que es transparente. La pone bp_tex_marcar: la que se sepa,
 * o, con NULL, la que tenga; la lee bp_tex_caja, y es false si es toda. */
void bp_tex_marcar(uint8_t *tex, int w, int h, const int *caja);
bool bp_tex_caja(const uint8_t *tex, int w, int h, int caja[4]);

/* Form XObject render cache entry */
#define BP_FORM_AJENOS INT_MIN
enum { BP_HER_VISTOS = 4096 }; /* formularios de los que se recuerda qué usan: 12 bits de bp_her_usa */

/* De los presupuestos de una página, lo que gasta dibujar un formulario (bp_form_cuenta, en bp_render.c). */
typedef struct bp_form_gasto {
    int64_t grupos, heredados, smask, smask_tope, inl, patrones;
    double guiones, trabajo;
    int repetidos;
    int64_t formas;
} bp_form_gasto;

/* De qué formularios ya dibujados directos en la página dependió una textura, y cuáles apunta ella (kripta_formulario_memo.inc). */
typedef struct bp_form_memo {
    unsigned id;     /* distinto en cada textura; 0: no depende de nada ni apunta nada */
    unsigned huella; /* la de la textura (bp_form_huella): las versiones de la misma, cada una con su id, la comparten */
    int rep, tenia;  /* repeticiones que suma a las de la página, y cuántas había al empezar */
    int8_t tope;     /* se miró si la página llegaba a BP_FORM_REPETICIONES: 1, no llegaba; 2, ya las tenía; 3, llegó a la mitad; 0, no se miró */
    int n, nd, nu;   /* los formularios, y las texturas que dependen de la página: las que pasan a valer con ella y las que ya valían */
    unsigned desde, hasta; /* si vale solo en una página, cuándo se dibujó (bp_memo_orden) */
    int *lista;      /* de los formularios, número · 8 + (1: sin apuntar al empezar; 2: ya apuntado; 4: lo apunta); detrás, los id, y las huellas en el mismo orden */
} bp_form_memo;

/* Lo que ha costado dibujar una textura con el estado heredado, sin lo de dentro (kripta_herencia_cuenta.inc). Los demás campos dicen cuál es,
 * como en bp_form_cache_entry; clave, el resumen de la suya. */
typedef struct bp_her_pago {
    int num, recursos, w, h, contexto;
    float muestras;
    double bbox[4];
    uint64_t clave;
    int64_t coste, px;
    uint64_t lista; /* el resumen de su lista, y cuántas tiene */
    int n;
} bp_her_pago;

/* Las que se usaron al dibujar una textura, y ella al final. No cambia: la comparten la caché y las páginas que se están dibujando. */
typedef struct bp_her_lista {
    int usos, n;
    bp_her_pago p[];
} bp_her_lista;

static inline bp_her_lista *bp_her_lista_coger(bp_her_lista *l) {
    if (l) __atomic_add_fetch(&l->usos, 1, __ATOMIC_RELAXED);
    return l;
}

static inline void bp_her_lista_soltar(bp_her_lista *l) {
    if (l && __atomic_sub_fetch(&l->usos, 1, __ATOMIC_ACQ_REL) == 0) free(l);
}

typedef struct bp_form_cache_entry {
    int obj_num;
    int recursos;              /* el objeto de los /Resources que toma del contenido que lo llama; 0: no depende de ellos;
                                * BP_FORM_AJENOS: no se sabe de cuáles, no se guarda */
    int w, h;
    float muestras;            /* las de la superficie del formulario (parte de la clave: lo que ven sus hijos) */
    int usos;                  /* quién la está leyendo (bp_form_cache_soltar); con alguno no se expulsa */
    int fuera;                 /* se dibujó mirando los recortes de quien la pinta: lo que daba bp_ib_fuera_recta, o 0 */
    int contexto;              /* dónde se dibujó, si allí lo de dentro sale de otra forma (bp_form_contexto) */
    int sin_bordes;            /* 1: se ha comprobado que no tiene bordes que componer aparte (con_bordes, en bp_render_form_xobject_ex);
                                * 2: dentro de otra textura no se componen (BP_FORM_ALTO); 0: los tiene, o no se sabe */
    int alto;                  /* niveles de formularios que tiene, con el suyo */
    unsigned pagina;           /* la única página en la que vale (bp_cupo.pagina); 0: en todas las que cumplan memo */
    struct bp_form_memo memo;
    int64_t rt_gasto;          /* de qué presupuesto de rellenos con trazo depende (bp_rt_gasto) */
    double bbox[4];
    uint8_t *clave;            /* lo que heredó el formulario al dibujarse (kripta_herencia.inc); n_clave 0 si nada */
    int n_clave;
    uint8_t *rgba;             /* Premultiplied RGBA8 [0..255] (4x smaller than float32), con su pirámide;
                                * NULL: se ha expulsado, y queda la ficha para dibujarla igual */
    /* Lo que gastó la página que la dibujó, los formularios que salieron directos dentro, y cuándo fue (bp_form_reloj). Si aquello se
     * descartó, lo debe: lo paga la primera vez que se vuelva a usar en esa página. */
    unsigned de_pagina;
    bool debe;
    bp_form_gasto gasto;
    uint64_t desde, hasta;
    int *directos, n_directos;
    bp_her_lista *lista;       /* o NULL, como en una ficha */
    int8_t agotada;            /* 1: se dibujó con BP_HER_TRABAJO pasado; 0: sin pasar; -1: da igual */
    unsigned huella;           /* de lo que tiene que coincidir (bp_form_huella) */
    int sig, sig_px;           /* las siguientes de sus dos cubos, o -1 (bp_form_indice) */
} bp_form_cache_entry;

/* Dónde está cada textura en form_cache: por su huella y por su rgba. Las de un cubo, en el orden en que están en form_cache. */
enum { BP_FORM_CUBOS = 1024 };
typedef struct bp_form_indice {
    int ini[2 * BP_FORM_CUBOS], fin[2 * BP_FORM_CUBOS]; /* -1: vacío */
} bp_form_indice;
size_t bp_form_bytes(const bp_form_cache_entry *e); /* lo que ocupa llena, con su lista */
struct bp_doc;
void bp_form_indice_rehacer(struct bp_doc *doc); /* con cache_mu, tras mover entradas de form_cache o quitarles su textura */

/* Shading render cache entry (e.g. reused Type 5 mesh in SMask) */
typedef struct bp_shading_cache_entry {
    int obj_num;
    int w, h;
    bp_mat ctm;
    float *rgba;               /* Straight RGBA float [0..1] */
    int usos;                  /* dibujos que la están leyendo */
} bp_shading_cache_entry;

struct bp_kf_cache; /* fuentes del documento (src/fuentes/kripta_fuentes.c) */
struct bp_t3_cache;
void bp_t3_cache_liberar(struct bp_t3_cache *c);
void bp_kf_cache_liberar(struct bp_kf_cache *c);
void bp_kf_cache_recortar(struct bp_kf_cache *c);

#define BP_IMG_SITIOS 32
#define BP_IMG_VISTAS 512

/* La superficie float de una página (bp_lienzo_tomar). */
typedef struct bp_lienzo {
    float *px;
    size_t cap;  /* píxeles que caben */
    bool entero; /* aún no ha pasado por bp_memoria_partir (bp_lienzo_estrenar) */
} bp_lienzo;

struct bp_doc {
    const uint8_t *data;
    size_t data_len;
    bool owns_mmap;
    int fd;

    bp_xref_entry *xref;
    uint32_t *xref32;          /* Compact 4-byte XRef (when file < 2 GiB): bit31=0 offset, bit31=1 (slot<<14)|idx */
    int32_t *xref32_stms;      /* slot (1..n_stms) -> ObjStm obj_num */
    int xref32_n_stms;
    int xref32_stm_cap;
    int xref_cap;              /* Max object number + 1 */

    int root_obj_num;
    int pages_root_obj_num;
    int page_count;
    int outlines_obj_num;

    bp_arena meta_arena;       /* Persistent document-level objects */
    bp_objeto_grande og[BP_OG_SITIOS]; /* kripta_objetos_grandes.inc */
    int og_n;
    size_t og_bytes;
    pthread_mutex_t og_mu;

    struct bp_img_guardada *ig[BP_IMG_SITIOS]; /* kripta_imagen_guardada.inc; todo, bajo ig_mu */
    int ig_vistas[BP_IMG_VISTAS]; /* los objetos de las que ya se han pintado, o se van a pintar dos veces */
    size_t ig_bytes;
    uint64_t ig_veces, ig_aciertos;
    pthread_mutex_t ig_mu;
    pthread_cond_t adl_cv;
    uint64_t adl_cogidas[3], adl_tiradas[3]; /* con __atomic; lo leído por adelantado que se usa, y lo que no: de la página, de dentro y formularios */
    uint64_t adl_vivos; /* bytes apartados para lo que nadie ha cogido aún; con __atomic */
    uint64_t leidas_antes; /* órdenes leídas por adelantado que se han usado (kripta_lectura_adelantada.inc); con __atomic, para las pruebas */
    int adl_hilos; /* los de kripta_imagen_adelantada.inc que aún leen del documento */

    bp_objstm_slot objstm_cache[BP_OBJSTM_CACHE_SLOTS];
    uint64_t objstm_tick;
    bp_xref_entry objstm_nulos[BP_OBJSTM_NULOS]; /* con __atomic: dónde están los que no caben en BP_OBJSTM_VALOR (objstm_leer) */
    pthread_mutex_t cache_mu;

    bp_page_tree_index tree_idx;
    int indice_faltas; /* las veces que el índice se ha tirado por un nodo que no se pudo leer sin memoria */

    /* Per-document caches for rendering */
    bp_form_cache_entry *form_cache;
    int form_cache_len;
    int form_cache_cap;
    size_t bordes_bytes; /* de kripta_formulario_bordes.inc, en todos los hilos */
    size_t form_cache_bytes;
    unsigned form_dibujadas; /* texturas de formularios dibujadas, guardadas o no; solo lo leen las pruebas */
    bp_form_indice *form_indice; /* o NULL: aún no hay ninguna */
    bool form_cortados;      /* algo no se ha dibujado por lo que tiene por fuera (bp_form_cortar) */
    bool cortado;            /* se ha dejado algo sin dibujar por estar muy dentro, por llamarse a sí mismo o porque la máscara no cabía: lo que
                              * se guarda depende de por dónde se llegó antes, y ya no se guardan más copias con máscaras (bp_fb_guardar) */
    int form_huecos;         /* entradas de las que la suya ha pasado al final: a cero, y fuera del índice */
    int form_llenas;         /* las que tienen textura */
    int form_llena;          /* ninguna anterior a ella tiene textura */
    int form_leidas;         /* de ellas, las que alguien lee ahora, que no se expulsan, y lo que ocupan */
    size_t form_leidas_bytes;
    bool form_deben;         /* alguna puede deber (bp_form_cache_entry.debe) */
    bool form_cache_amplia; /* se han tenido que rehacer texturas expulsadas: caben más (bp_form_hacer_sitio) */

    bp_shading_cache_entry *sh_cache;
    int sh_cache_len;
    int sh_cache_cap;

    /* Lo que usa cada formulario ya leído (bp_her_usa), con __atomic y sin cache_mu: número de objeto (23 bits), lo que usa
     * (16), objetos que pinta (9), niveles (4) y lo que cuesta leerlo (12). 0 si no hay. */
    uint64_t her_usa[BP_HER_VISTOS];

    bp_lienzo lienzo;          /* el que dejó la última página (bajo cache_mu); px NULL si no hay */
    void *arboles;             /* kripta_patron_arbol_ventana.inc, bajo cache_mu; los últimos que se han usado, delante */
    struct bp_releidos *releidos;  /* kripta_ventana_releido.inc, bajo cache_mu; NULL si no hay */
    struct bp_jb2_glob *jb2;   /* los /JBIG2Globals ya descodificados (bp_jbig2), bajo cache_mu; NULL si no hay */

    char *font_dir;            /* carpeta de fuentes del sistema pedida en bp_render_opts; NULL = la de siempre */
    int sin_valores;           /* bp_hide_field_values, con __atomic */
    int num_threads;
    size_t mem_budget_bytes;   /* Effective RAM budget (cgroup memory.max or host MemTotal) */

    /* Contenido opcional (kripta_contenido_opcional.inc): números de objeto de los OCG apagados en la configuración por
     * omisión (/OCProperties /D), ordenados. oc_hay: hay capas en el documento; oc_activo: hay
     * contenido marcado que ocultar (si no, que es lo normal, el intérprete no lo sigue). */
    int *oc_off;
    int oc_n_off;
    bool oc_hay, oc_activo;
    const bp_val *oc_intencion; /* /Intent de esa configuración, o NULL */
    uint8_t *oc_memo;          /* por número de objeto, lo que se sabe de él (kripta_contenido_opcional.inc) */
    int oc_memo_n;
    struct bp_kf_cache *kf;    /* caché de fuentes incrustadas (NULL hasta el primer uso) */
    unsigned grupos_pagina;    /* cuenta las páginas dibujadas, sin el 0 */
    struct kripta_icc *icc;    /* perfiles ICC ya leídos (kripta_icc.inc), con __atomic; se añaden bajo icc_mu */
    pthread_mutex_t icc_mu;
    void *grupo_memo;          /* por número de objeto, si su contenido funde: 4 bits de bp_grupo_modo y 4 de bp_patron_funde (kripta_grupos.inc) */
    int grupo_memo_n;
    uint64_t *rescate; /* por número de objeto, 1 + dónde está su última cabecera, o 0 (bp_rep_rescatar) */
    int rescate_n;
    struct bp_rep_marcas *marcas; /* dónde están los endstream y los endobj (bp_rep_indice), con __atomic */
    struct bp_rep_lista *vivos;   /* dónde empiezan los objetos sueltos (bp_rep_vivos), con __atomic */
    uint64_t marcas_gasto;        /* bytes recorridos buscándolos sin el índice, con __atomic */
    bool abierto;   /* open_common ha acabado */
    bool rescatado; /* ya se ha buscado, con memoria para la tabla o sin ella */
    void *grupo_hojas;         /* por número de objeto: en qué clases de recurso (bits 0-3) no funde ni lleva otros debajo */
    int grupo_hojas_n;
    void *ko_memo;             /* por número de objeto de un formulario: si su alfa es su forma (bp_ko_alfa_es_forma) */
    int ko_memo_n;
    struct bp_t3_cache *t3;    /* CharProcs descodificados (kripta_fuente_type3.inc), con cache_mu; NULL hasta el primero */
    void *form_hojas;          /* por número de objeto: si un formulario es una hoja (bp_form_hoja_directa) */
    int form_hojas_n;
    void *fj_fichas[1024];     /* listas de bp_fj_ficha, por número de objeto módulo 1024 (kripta_formulario_franjas.inc) */
    void *grupo_gs;            /* char * por número de objeto de un formulario: los nombres que pone con gs (bp_grupo_gs) */
    int grupo_gs_n;
    int pat_rechazados[4096];  /* patrones que el árbol de bp_mesh_pat.c no representa, por su número módulo 4096 */
    bp_cuenta cuenta;          /* la de quien no está dibujando ni leyendo una página: abrir, el índice, las anotaciones */
    /* Cifrado (kripta_cifrado.inc) */
    size_t cifra_tr;           /* posición + 1 del diccionario del tráiler más nuevo con /Encrypt; 0: no hay */
    struct bp_cifra *cifra;    /* no NULL: documento descifrado; data es entonces una copia propia en claro */
};

static inline int bp_pthread_create_small(pthread_t *th, void *(*fn)(void *), void *arg) {
    if (KRIPTA_WEB) return EAGAIN;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
        (void)pthread_attr_setstacksize(&attr, 512u * 1024u);
        int rc = bp_hilo_crear(th, &attr, fn, arg);
        pthread_attr_destroy(&attr);
        return rc;
    }
    return bp_hilo_crear(th, NULL, fn, arg);
}

/* Cobertura de una caja en un píxel, de 0 a 65535. La suman el lote de rectángulos en serie, el de franjas y el de los
 * recortes, y cuál pinta depende del número de hilos: con sus redondeos fijados aquí, los tres dan la misma. Si no, GCC
 * funde la suma de 0,5 en unas copias y en otras no, y la cobertura cambia en una unidad.
 * bp_caja_fijar: sus lados, ya redondeados, antes de restarles nada (al trazar llevan sumado medio grosor, y con
 * -ffast-math GCC cambia el orden de las restas).
 * bp_caja_celda: la caja, de ancho por alto, cabe en el píxel. bp_caja_fila: lo que ocupa de alto en la fila, para dar a
 * bp_caja_parte lo que ocupa de ancho en cada píxel. */
static inline void bp_caja_fijar(float *x0, float *y0, float *x1, float *y1) {
    *x0 = BP_FIJOF(*x0);
    *y0 = BP_FIJOF(*y0);
    *x1 = BP_FIJOF(*x1);
    *y1 = BP_FIJOF(*y1);
}
static inline uint32_t bp_caja_celda(float ancho, float alto) {
    return (uint32_t)BP_SUMAF(0.5f, BP_FIJOF(ancho * alto), 65535.0f);
}
static inline float bp_caja_fila(float alto) { return BP_FIJOF(alto * 65535.0f); }
static inline uint32_t bp_caja_parte(float ancho, float fila) { return (uint32_t)BP_SUMAF(0.5f, ancho, fila); }

/* Suma a la fila las columnas [qa, qb) de una caja que va de x0 a x1 y toca [ix0, ix1); row[0] es la columna c0. Solo se
 * calcula lo que ocupa de ancho en las dos de los extremos: en las de dentro es 1, y todas suman lo mismo. */
static inline void bp_caja_sumar_fila(uint16_t *row, int c0, float x0, float x1, int ix0, int ix1, int qa, int qb, float wy) {
    const uint32_t llena = bp_caja_parte(1.0f, wy);
    int a = ix0 + ((float)ix0 < x0), b = ix1 - (x1 < (float)ix1);
    if (a < qa) a = qa;
    if (b > qb) b = qb;
    for (int px = a; px < b; px++) {
        const uint32_t sum = (uint32_t)row[px - c0] + llena;
        row[px - c0] = sum > 65535u ? 65535u : (uint16_t)sum;
    }
    const int borde[2] = {ix0, ix1 - 1};
    for (int i = 0; i < 2 && (i == 0 || borde[1] != borde[0]); i++) {
        const int px = borde[i];
        if (px < qa || px >= qb || (px >= a && px < b)) continue;
        const float cx0 = (float)px, cx1 = cx0 + 1.0f;
        const float ox = (x1 < cx1 ? x1 : cx1) - (x0 > cx0 ? x0 : cx0);
        if (ox <= 0.0f) continue;
        const uint32_t sum = (uint32_t)row[px - c0] + bp_caja_parte(ox, wy);
        row[px - c0] = sum > 65535u ? 65535u : (uint16_t)sum;
    }
}

/* ¿Es finito v? Mirando los bits del exponente: con -ffast-math isfinite() se da por cierto siempre. */
static inline bool bp_finito(double v) {
    uint64_t b;
    memcpy(&b, &v, sizeof(b));
    return ((b >> 52) & 0x7FFu) != 0x7FFu;
}

/* Matriz finita y con todos sus términos por debajo de lim en valor absoluto. */
static inline bool bp_mat_razonable(bp_mat m, double lim) {
    double v[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
    for (int i = 0; i < 6; i++)
        if (!bp_finito(v[i]) || v[i] > lim || v[i] < -lim) return false;
    return true;
}

/* PDF Value Helpers */

#define BP_DIC_CORTO 32 /* claves de un diccionario que se comparan una a una (kripta_dic_ancho.inc) */
int bp_dict_juntar(bp_arena *arena, bp_dict_kv *kvs, int n, int **orden);
bp_val *bp_dict_buscar(const bp_val *d, const char *key);

static inline bp_val *bp_dict_get(const bp_val *d, const char *key) {
    if (!d || d->type != BP_VAL_DICT) return NULL;
    if (d->u.dict.orden) return bp_dict_buscar(d, key);
    for (int i = 0; i < d->u.dict.len; i++) { /* la primera letra ya descarta casi todas */
        const char *const k = d->u.dict.kvs[i].key;
        if (k[0] == key[0] && strcmp(k, key) == 0) return d->u.dict.kvs[i].val;
    }
    return NULL;
}

static inline double bp_val_num(const bp_val *v, double def) {
    if (!v) return def;
    if (v->type == BP_VAL_REAL) return v->u.r;
    if (v->type == BP_VAL_INT) return (double)v->u.i;
    return def;
}

/* Anchura o altura máxima de una imagen, en muestras: más allá no hay datos que la llenen y las cuentas de los
 * muestreadores (pasos de miles de billones de muestras) desbordan int64_t. */
#define BP_IMG_MAX_LADO ((int64_t)1 << 24)

static inline int64_t bp_val_int(const bp_val *v, int64_t def) {
    if (!v) return def;
    if (v->type == BP_VAL_INT) return v->u.i;
    if (v->type == BP_VAL_REAL) {
        /* Un real fuera del rango de int64_t (o NaN) no se puede convertir: es UB. Se satura. */
        double r = v->u.r;
        if (r != r) return def;
        if (r >= 9223372036854775807.0) return INT64_MAX;
        if (r <= -9223372036854775808.0) return INT64_MIN;
        return (int64_t)r;
    }
    return def;
}

static inline bool bp_val_is_name(const bp_val *v, const char *name) {
    return v && v->type == BP_VAL_NAME && v->u.str.s[0] == name[0] && strcmp(v->u.str.s, name) == 0;
}

/* Nombre de recurso leído a mano del contenido (s[0..n), sin la barra), con cada #xx deshecho como lo hace el
 * intérprete (ISO 32000-1, 7.3.5): /Im#31 es la clave Im1. Devuelve su longitud, o -1 si no cabe en cap - 1
 * bytes o lleva un byte nulo (la clave no se puede buscar). */
static inline int bp_nombre_pdf(const uint8_t *s, size_t n, char *dst, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c == '#' && i + 2 < n) {
            int d[2];
            for (int j = 0; j < 2; j++) {
                uint8_t h = s[i + 1 + (size_t)j];
                d[j] = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                     : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
            }
            if (d[0] >= 0 && d[1] >= 0) {
                c = (uint8_t)((d[0] << 4) | d[1]);
                i += 2;
            }
        }
        if (c == 0 || k + 1 >= cap) return -1;
        dst[k++] = (char)c;
    }
    dst[k] = '\0';
    return (int)k;
}

/* !(x >= lo) es cierto también para un NaN, que sale como `lo`: nunca llega NaN a una conversión a entero.
 * Para cualquier otro x (incluso con lo > hi o -0.0) el resultado es el de x < lo ? lo : (x > hi ? hi : x). */
static inline float bp_clampf(float x, float lo, float hi) {
    return !(x >= lo) ? lo : (x > hi ? hi : x);
}

static inline double bp_clampd(double x, double lo, double hi) {
    return !(x >= lo) ? lo : (x > hi ? hi : x);
}

/* Un canal en [0, 1] a 0..255 redondeado; un NaN sale 0. fmaxf/fminf son una instrucción cada una y el bucle se
 * vectoriza: con bp_clampf, la conversión a RGBA de una página de 773 x 1000 costaba unos 15 millones de
 * instrucciones más. Para cualquier x el resultado es el de (uint8_t)(bp_clampf(x, 0, 1) * 255 + 0.5). */
static inline uint8_t bp_canal8(float x) {
    return (uint8_t)(fminf(fmaxf(x, 0.0f), 1.0f) * 255.0f + 0.5f);
}

/* Convierte a int una coordenada de dispositivo ya redondeada. Una matriz, una anchura o un inglete
 * desmesurados dan coordenadas fuera del rango de int (convertirlas es indefinido); se acotan a ±2^30, que el
 * recorte al lienzo deja igual. NaN va al límite inferior. */
static inline int bp_ent(double v) {
    if (v >= 1073741824.0) return 1073741824;
    if (v > -1073741824.0) return (int)v;
    return -1073741824;
}

static inline int bp_get_num_threads(const bp_doc *doc, const bp_render_opts *opts) {
    if (KRIPTA_WEB) return 1;
    if (opts && opts->num_threads > 0) return opts->num_threads;
    if (doc && doc->num_threads > 0) return doc->num_threads;
    return 8;
}

/* Module Prototypes */

/* bp_pdf.c */
bp_val *bp_parse_obj_at(bp_doc *doc, bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos);
bp_val *bp_load_obj(bp_doc *doc, bp_arena *arena, int obj_num);
/* ¿Se llega a stm desde el objeto num sin inflar nada? Es ese objeto, y no otro al que lleve, y su /Length tampoco está en un object
 * stream: si no, leerlo lo paga la página cada vez. */
bool bp_flujo_a_mano(bp_doc *doc, int num, const bp_val *stm);
/* El primero de v[i..n) que no es una referencia a una anotación /Link sin /AP; n si lo son todos. Se mira de pasada, sin analizar los
 * objetos, y a la menor duda se para en él. */
int bp_enlaces_a_secas(bp_doc *doc, bp_val *const *v, int i, int n);
bp_val *bp_resolve(bp_doc *doc, bp_arena *arena, bp_val *v);
/* Contenido opcional (kripta_contenido_opcional.inc): ¿es visible el OCG u OCMD v (sin resolver: una referencia o un
 * diccionario)? Siempre true si el documento no apaga ningún OCG. */
bool bp_oc_visible(bp_doc *doc, bp_arena *arena, const bp_val *v);
/* Antes de interpretar un contenido con esos recursos: pone oc_activo si algo de sus /Properties está oculto. */
void bp_oc_revisar(bp_doc *doc, bp_arena *arena, const bp_val *resources);
static inline bool bp_oc_activo(const bp_doc *doc) { return __atomic_load_n(&doc->oc_activo, __ATOMIC_RELAXED); }
bp_val *bp_dict_get_resolved(bp_doc *doc, bp_arena *arena, const bp_val *d, const char *key);
int bp_resolve_page(bp_doc *doc, bp_arena *arena, int page_idx, bp_page_resolved *out);
bool bp_fichero_entero(const bp_doc *doc);
bool bp_read_rect(bp_doc *doc, bp_arena *arena, bp_val *arr, double out[4]);
bool bp_read_matrix(bp_doc *doc, bp_arena *arena, bp_val *arr, bp_mat *out);
/* malloc y calloc para superficies que se escriben enteras: en páginas grandes si se puede. */
void *bp_malloc_grande(size_t n);
/* malloc en páginas grandes si se puede, para lo que estrena un solo hilo: en macOS es malloc y nada más. */
void *bp_malloc_paginas(size_t n);
void *bp_calloc_grande(size_t n, size_t tam);
/* Que varios hilos puedan estrenar esta memoria a la vez sin estorbarse (macOS). No toca el contenido. */
void bp_memoria_partir(void *p, size_t n);
/* Otro hilo pide al sistema las páginas de p, que se va a escribir entera (macOS). No toca el contenido; p tiene que seguir ahí
 * hasta bp_estreno_acabar. */
typedef struct bp_estreno { void *p; size_t n; pthread_t hilo; bool hay; } bp_estreno;
void bp_estreno_empezar(bp_estreno *e, void *p, size_t n);
void bp_estreno_acabar(bp_estreno *e);
/* Memoria que se va a escribir entera, en páginas grandes si se puede (Linux con ARM). No toca el contenido. */
void bp_memoria_entera(void *p, size_t n);
/* Lo mismo, con las filas [y0, y1) de una imagen de ancho w y tam bytes por píxel. */
static inline void bp_filas_partir(void *p, int w, int y0, int y1, size_t tam) {
    if (y0 < y1) bp_memoria_partir((char *)p + (size_t)y0 * (size_t)w * tam, (size_t)(y1 - y0) * (size_t)w * tam);
}
/* n bytes a 0 que quizá no se toquen; se sueltan con el mismo n. Si son muchos, páginas nuevas del sistema: un calloc grande que
 * reutiliza memoria la borra entera, en un hilo, aunque luego no se use. */
void *bp_ceros_pedir(size_t n);
void bp_ceros_soltar(void *p, size_t n);
bool bp_lienzo_tomar(bp_doc *doc, int w, int h, bp_lienzo *l);
void bp_lienzo_dejar(bp_doc *doc, const bp_lienzo *l);
/* Antes de escribir en él: bp_memoria_partir, si falta. Una página que cabe en la lista del lienzo diferido no llega a tocarlo, y
 * partirlo son cientos de llamadas al sistema. */
static inline void bp_lienzo_estrenar(bp_lienzo *l) {
    if (l->entero) bp_memoria_partir(l->px, l->cap * 4u * sizeof(float));
    l->entero = false;
}

/* kripta_cifra.c: MD5, SHA-256/384/512, RC4 y AES-128/256 en CBC, para el manejador de seguridad estándar */
typedef struct bp_cf_md5_ctx {
    uint32_t h[4];
    uint64_t n;
    uint8_t b[64];
} bp_cf_md5_ctx;
void bp_cf_md5_ini(bp_cf_md5_ctx *c);
void bp_cf_md5_mas(bp_cf_md5_ctx *c, const void *datos, size_t n);
void bp_cf_md5_fin(bp_cf_md5_ctx *c, uint8_t out[16]);
void bp_cf_md5(const void *datos, size_t n, uint8_t out[16]);
void bp_cf_sha256(const void *datos, size_t n, uint8_t out[32]);
void bp_cf_sha384(const void *datos, size_t n, uint8_t out[48]);
void bp_cf_sha512(const void *datos, size_t n, uint8_t out[64]);
/* RC4 en su sitio (cifrar y descifrar son lo mismo) */
void bp_cf_rc4(const uint8_t *clave, size_t n_clave, uint8_t *datos, size_t n);
typedef struct bp_cf_aes {
    uint8_t rk[240];           /* claves de ronda */
    uint8_t sb[256], isb[256]; /* caja S y su inversa */
    int rondas;
} bp_cf_aes;
/* Prepara la clave (16 o 32 bytes); false con otra longitud. */
bool bp_cf_aes_clave(bp_cf_aes *a, const uint8_t *clave, size_t n);
void bp_cf_aes_cifra(const bp_cf_aes *a, const uint8_t in[16], uint8_t out[16]);
void bp_cf_aes_descifra(const bp_cf_aes *a, const uint8_t in[16], uint8_t out[16]);
/* CBC en su sitio, sin relleno, sobre los bloques enteros de datos[0..n) */
void bp_cf_aes_cbc_cifra(const bp_cf_aes *a, const uint8_t iv[16], uint8_t *datos, size_t n);
void bp_cf_aes_cbc_descifra(const bp_cf_aes *a, const uint8_t iv[16], uint8_t *datos, size_t n);

/* kripta_jbig2.c: la imagen JBIG2Decode de w x h, a 1 bit por muestra (1 = blanco) y filas alineadas a byte, para free();
 * NULL si no hay nada que dibujar. globales: los segmentos de /JBIG2Globals, o NULL. *trabajo: cuánto puede hacer (del
 * orden de un píxel descodificado cada unidad); sale lo que quedó. */
uint8_t *kripta_jbig2(const uint8_t *datos, size_t n, const uint8_t *globales, size_t n_glob, int w, int h,
                      int64_t *trabajo);
/* Lo mismo, con los /JBIG2Globals ya descodificados de otra imagen del documento (usar), o dejándolos en *guardar. */
struct kripta_jbig2_glob;
uint8_t *kripta_jbig2_g(const uint8_t *datos, size_t n, const uint8_t *globales, size_t n_glob, int w, int h, int64_t *trabajo,
                        const struct kripta_jbig2_glob *usar, struct kripta_jbig2_glob **guardar);
bool kripta_jbig2_glob_vale(const struct kripta_jbig2_glob *g, int64_t trabajo);
size_t kripta_jbig2_glob_bytes(const struct kripta_jbig2_glob *g);
void kripta_jbig2_glob_soltar(struct kripta_jbig2_glob *g);
/* bp_stream.c: suelta los /JBIG2Globals guardados del documento. */
void bp_jb2_vaciar(bp_doc *doc);

/* Lo ya hecho para otra ventana (kripta_ventana_releido.inc). */
enum { BP_RELEIDO_FLUJO = 1, BP_RELEIDO_MALLA, BP_RELEIDO_FINALES, BP_RELEIDO_ARBOL }; /* lo que da un flujo; una malla pintada; dónde acaban sus imágenes en línea; el árbol de un mosaico */
typedef struct bp_releido_id {
    int que, num;
    size_t off, len; /* en una malla o en unos finales, len es lo que da */
    bp_mat m;        /* lo demás, solo en una malla: dónde y cómo se pinta */
    int w, h, caja[4];
    float muestras;
    int recorta;
} bp_releido_id;
typedef struct bp_releido {
    int usan; /* el documento y quien lo está leyendo; con __atomic */
    size_t n;
    bp_releido_id id;
    uint8_t d[];
} bp_releido;
bool bp_releido_id_de(const bp_val *stm, int que, bp_releido_id *k); /* false: de ese flujo no se guarda nada */
bp_releido *bp_releido_buscar(bp_doc *doc, const bp_releido_id *k); /* o NULL; hasta bp_releido_soltar */
void bp_releido_soltar(bp_releido *x);
bp_releido *bp_releido_nuevo(bp_doc *doc, const bp_releido_id *k, size_t n); /* con sitio para n bytes, o NULL */
void bp_releido_poner(bp_doc *doc, bp_releido *x); /* ya lleno; deja de ser de quien llama */
uint8_t *bp_releido_tomar(bp_doc *doc, const bp_val *stm, size_t *n); /* como bp_decode_stream, o NULL si no está */
void bp_releido_guardar(bp_doc *doc, const bp_val *stm, const uint8_t *d, size_t n); /* lo que ha dado bp_decode_stream, entero */
bool bp_releido_mudo(bp_doc *doc, const bp_val *stm, size_t *n); /* ¿se sabe que no lleva Do, BI ni sh? En *n, lo que da */
void bp_releido_es_mudo(bp_doc *doc, const bp_val *stm, size_t n);
bool bp_releido_cara(bp_doc *doc, const bp_releido_id *k, bool apuntar); /* ¿está entre las mallas que han costado? */
void bp_releido_vaciar(bp_doc *doc);
void bp_arboles_vaciar(bp_doc *doc);
/* Las reservas que le han fallado a este hilo y a la página: si cambia, lo hecho entre medias puede estar incompleto y no se guarda. */
static inline unsigned bp_releido_faltas(void) { return bp_faltas + bp_reserva_faltas(); }

/* kripta_jpx.c: una imagen JPXDecode, en muestras de 8 bits. */
typedef struct kripta_jpx_op {
    uint32_t min_w, min_h; /* se puede reducir a la mitad las veces que se pueda sin bajar de esto */
    int comps;             /* las del /ColorSpace del PDF; 0: las que diga el JPX */
    bool indices;          /* /Indexed: las muestras tal cual, sin paleta ni escala */
    bool opacidad;         /* se quiere el canal de opacidad (/SMaskInData) */
    int hilos;
    size_t mem;            /* tope de memoria */
    /* Con parte, solo hace falta la caja [u0, u1] x [v0, v1] de la imagen (de 0 a 1, v hacia abajo) y unas pocas muestras
     * de alrededor. Fuera de ahí puede salir cualquier cosa. */
    bool parte;
    double u0, v0, u1, v1;
} kripta_jpx_op;
typedef struct kripta_jpx_img {
    int w, h, comps;       /* comps: las pedidas, o 1 gris, 3 RGB, 4 CMYK */
    int bits;              /* los que traía la primera componente */
    uint8_t *px, *alfa;    /* w x h x comps muestras y w x h de opacidad (o NULL), para free() */
    bool premultiplicada;
    uint32_t hasta_w, hasta_h; /* con otro min_w x min_h sale lo mismo si no pasa de esto... */
    uint32_t mitad_w, mitad_h; /* ...y no cabe aquí, que es cuando se reduce una vez más */
} kripta_jpx_img;
bool kripta_jpx(const uint8_t *datos, size_t n, const kripta_jpx_op *op, int64_t *trabajo, kripta_jpx_img *img);

/* kripta_pila.c: hace f(arg) y espera; si al hilo le quedan menos de minimo bytes de pila, en otro que tiene de sobra. Dibujar y
 * sacar texto entran en formularios dentro de formularios; lo demás, solo en objetos dentro de objetos. false si no hay ni para empezar:
 * no se ha llamado a f. bp_pila_para_otro: ¿hay n bytes de pila? Lo pregunta cada nivel antes de anidar otro; si no los hay, lo que se
 * está dibujando o leyendo dará error (bp_cuenta.sin_pila). */
#define BP_PILA_DIBUJO ((size_t)6 << 20)
#define BP_PILA_OBJETOS ((size_t)384 << 10)
#define BP_PILA_HOJA ((size_t)80 << 10) /* leer un objeto con hasta BP_PILA_CADA niveles dentro: 1,1 KB cada uno, y 41 el descompresor */
#define BP_PILA_CADA 16
#define BP_PILA_NIVEL ((size_t)640 << 10) /* un nivel, con lo que llama hasta el siguiente: unos 290 KB, y lo que se llama a sí mismo */
bool bp_con_pila(size_t minimo, void *(*f)(void *), void *arg);
bool bp_en_pila(size_t n, void *(*f)(void *), void *arg); /* siempre en otro hilo, con n bytes; false, sin llamar a f, si no se puede crear */
bool bp_pila_para_otro(bp_doc *doc, size_t n);
/* Al leer un objeto dentro de otros: ¿hay pila para BP_PILA_CADA niveles más? Si no la hay, lo leído queda a medias, y lo dicen
 * bp_cuenta.sin_pila y, al abrir, que no tiene cuenta, bp_pila_falto: si ha pasado en este hilo desde la última vez que se preguntó. */
bool bp_pila_para_objetos(void);
bool bp_pila_falto(void);
size_t bp_sitio_libre(void); /* solo en Linux */

/* bp_stream.c */
uint8_t *bp_decode_stream(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t *out_len);
/* Lo mismo para mirar un flujo sin dibujarlo, y por eso sin apuntarlo a la página: NULL si da más de tope bytes o si lleva
 * algo que no sea un FlateDecode sin parámetros. */
uint8_t *bp_decode_breve(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t tope, size_t *out_len);
int bp_flate_decompress(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope);
void bp_dec_pagina(bp_doc *doc);
/* La página ya no puede descodificar más: lo que lea desde ahora puede faltar, y no se recuerda para las demás. Lo que se guarda para
 * todo el documento (fuentes, perfiles ICC) se lee con una cuenta aparte, que da siempre lo mismo, y después se le cobra. */
bool bp_dec_agotada(bp_doc *doc);
/* Cobra a la página los n bytes que daría descodificar otra vez un flujo que ya está guardado. false, sin cobrar nada, si puede
 * que no le quepan: entonces hay que descodificarlo. */
bool bp_dec_repetir(bp_doc *doc, size_t n);
void bp_dec_cobrar(bp_doc *doc, const bp_cuenta *aparte);
/* Como bp_dec_agotada, contando también las imágenes, que tienen su propio tope. */
bool bp_dec_a_medias(bp_doc *doc);
/* ¿Puede estar a medias lo que esta página averigua del documento? Entonces no se recuerda para las demás: ha gastado lo que puede
 * descodificar, o le ha fallado una reserva (kripta_reserva.h). Con lo segundo se sigue leyendo. */
static inline bool bp_dec_dudar(bp_doc *doc) { return bp_dec_agotada(doc) || bp_reserva_a_medias(); }
/* El dec_pagina con que empieza una cuenta aparte que puede dar puede bytes. */
int64_t bp_dec_para(const bp_doc *doc, int64_t puede);
/* ¿Le queda a la cuenta de la página para n bytes más, con holgura? */
bool bp_dec_queda(bp_doc *doc, int64_t n);
/* La cuenta de la página en la que trabaja este hilo, o NULL. La abre quien empieza la página, con una suya a cero, y al acabar
 * deja la que había; un hilo que trabaja para ella pone la de quien lo creó. */
extern _Thread_local bp_cuenta *bp_cuenta_hilo;

/* Para lo que se mira por si acaso, que no ha de gastar en lo que quizá no se use: desde bp_leer_leido, este hilo solo lee lo que no
 * pide inflar un object stream ni buscar por el fichero, y no deja apuntado nada fuera de su arena. bp_leer_todo vuelve a lo de
 * siempre; si da false, faltaba algo y lo leído no vale. No se anidan. */
void bp_leer_leido(void);
bool bp_leer_todo(void);
/* Para leer algo que se guarda para todo el documento, y que por eso no puede depender de lo que la página lleve gastado ni de lo
 * que otras hayan leído: desde bp_leer_propia(true), este hilo no mira ni deja nada en lo que el documento recuerda (la caché de
 * object streams, los objetos grandes, las tablas de los grupos) e infla por su cuenta los object streams que le hagan falta,
 * quedándose con el último. Quien lo usa abre antes una cuenta suya (bp_cuenta_abrir, bp_dec_para): lo que cueste sale de ella.
 * Devuelve lo que había; con false suelta lo inflado. */
bool bp_leer_propia(bool si);
bool bp_leyendo_propia(void);
/* Desde el último bp_leer_propia(true): ¿ha hecho falta un object stream que no se ha podido inflar (no cabía en la cuenta, o está roto)? */
bool bp_propia_falto(void);
static inline bp_cuenta *bp_cuenta_abrir(bp_cuenta *c) {
    bp_cuenta *antes = bp_cuenta_hilo;
    bp_cuenta_hilo = c;
    return antes;
}
/* Quien deja algo sin pintar porque no hay memoria lo dice con bp_pintura_perdida; quien lo pinta de otra manera, que puede salir igual o
 * no, con bp_pintura_dudosa. Con cualquiera de las dos la página se repite con un hilo, que pide menos. Si vuelve a pasar, la primera da
 * error y la segunda queda en bp_render_incomplete. Lo que tiene recambio y sale igual no se dice. */
static inline void bp_pintura_perdida(void) {
    if (bp_cuenta_hilo) __atomic_store_n(&bp_cuenta_hilo->sin_pila, true, __ATOMIC_RELAXED);
}
static inline void bp_pintura_dudosa(void) {
    if (bp_cuenta_hilo) __atomic_store_n(&bp_cuenta_hilo->dudosa, true, __ATOMIC_RELAXED);
}
/* Lo que ha faltado mientras se trabajaba con una cuenta aparte, ya cerrada, también le falta a la página. */
static inline void bp_cuenta_pasar(const bp_cuenta *aparte) {
    if (__atomic_load_n(&aparte->sin_pila, __ATOMIC_RELAXED)) bp_pintura_perdida();
    if (__atomic_load_n(&aparte->dudosa, __ATOMIC_RELAXED)) bp_pintura_dudosa();
}
static inline bp_cuenta *bp_cuenta_de(bp_doc *doc) { return bp_cuenta_hilo ? bp_cuenta_hilo : &doc->cuenta; }
/* ¿Ha faltado algo ya en esta cuenta? Lo que se carga con ella no se guarda para otras páginas. */
static inline bool bp_cuenta_perdida(bp_doc *doc) { return __atomic_load_n(&bp_cuenta_de(doc)->sin_pila, __ATOMIC_RELAXED); }
/* ¿Le ha faltado ya algo a la página de este hilo: una reserva, en él o en otro que trabaje para ella, o algo que se haya quedado sin pintar?
 * Lo que se guarda para otra vez lo pregunta antes. Vale mientras dura la página, en cualquier hilo de los suyos; al acabarla lo dice
 * bp_pagina_pedido.falta. Fuera de una página, false. */
static inline bool bp_pagina_a_medias(void) {
    const bp_cuenta *const c = bp_cuenta_hilo;
    return bp_reserva_a_medias() || (c && (__atomic_load_n(&c->sin_pila, __ATOMIC_RELAXED) || __atomic_load_n(&c->dudosa, __ATOMIC_RELAXED)));
}
/* El principio de un flujo (kripta_flujo_inicio.inc). */
typedef struct bp_inicio bp_inicio;
bp_inicio *bp_inicio_abrir(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t minimo);
bool bp_inicio_hasta(bp_doc *doc, bp_inicio *h, size_t n);
bool bp_inicio_de_una(bp_doc *doc, bp_inicio *h, size_t n);
const uint8_t *bp_inicio_datos(const bp_inicio *h, size_t *len);
uint8_t *bp_inicio_cerrar(bp_doc *doc, bp_inicio *h, size_t *len);

typedef struct bp_flate_stream bp_flate_stream;
/* Los len bytes de zlib que hay en off del documento, de una pasada; false si no están enteros y bien o no caben en tope bytes: entonces
 * hay que leerlos con bp_flate_stream, que da lo que haya. */
bool bp_flate_doc(bp_doc *doc, size_t off, size_t len, uint8_t **dst_out, size_t *dst_len_out, size_t tope);
bp_flate_stream *bp_flate_stream_open(bp_doc *doc, size_t off, size_t len);
int64_t bp_flate_stream_read(bp_flate_stream *fs, uint8_t *dst, size_t dst_cap, bool *eof_out);
/* Desde aquí no dará más de tope bytes: al llegar, se acaba. */
void bp_flate_stream_tope(bp_flate_stream *fs, size_t tope);
void bp_flate_stream_close(bp_flate_stream *fs);
/* Lo que se saca como mucho de len bytes comprimidos que no son una imagen. */
size_t bp_dec_otro(uint64_t len);
/* bp_decode_stream de un contenido (kripta_contenido_largo.inc): los blancos y comentarios que sobran no cuentan para eso. */
uint8_t *bp_decode_contenido(bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t *n);
int64_t bp_doc_read_bytes(bp_doc *doc, uint8_t *dst, size_t want, size_t off);
int bp_render_image_xobject(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                            bp_mat ctm, float alpha, bp_blend_mode bm,
                            bp_surface *surf, int num_threads);
/* La máscara de una imagen XObject puede modificar su forma intrínseca (/Mask) o aportar el alfa (/SMask). BP_IM_SOLO_FORMA, solo al
 * llamar: la que aporte el alfa, como si fuera 1 en todas partes; vuelve como estaba si no hay ninguna. */
typedef enum bp_mascara_imagen { BP_IM_SIN_MASCARA, BP_IM_FORMA, BP_IM_ALFA, BP_IM_SOLO_FORMA } bp_mascara_imagen;
int bp_render_image_xobject_fill(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                                 bp_mat ctm, float alpha, bp_blend_mode bm,
                                 bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                 const int *caja, const uint8_t *dentro);
/* Una imagen recta de menos de un píxel de alto o de ancho puede no tener dentro el centro de ninguno, y por centros no se vería: una
 * raya hecha con una imagen, o con muchas en fila, estaría o no según dónde caiga. Da la matriz con la que llena la fila o la
 * columna en la que está su mitad. La que tiene un centro dentro se queda como está, y la que no pinta del todo, también: es una
 * tira de una imagen mayor, y juntas en la misma fila pesarían varias veces. Por lo mismo, solo para las que se pintan opacas y
 * miden un píxel o más a lo largo. Tampoco la que cae en una fila que ya han pintado las tiras anteriores de su figura. */
typedef struct bp_tiras {
    bool hay;                  /* desde la última imagen opaca nada ha pintado encima, ni ha cambiado el recorte */
    int nivel;                 /* q sin cerrar desde lo último que hizo olvidar: por debajo, un Q puede deshacer un W */
    bp_mat ultima;             /* esa imagen */
    double caja[4];            /* la suya, si es una tira que pinta todo lo que ocupa; si no, a cero */
    double previa[4], tramo[4]; /* la de la anterior a ella, y la de las tiras seguidas que acaban en esa */
} bp_tiras;
static inline void bp_tiras_olvidar(bp_tiras *t) { t->hay = false, t->nivel = 0; }
bp_mat bp_imagen_fina(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, bp_tiras *tiras);
/* Las imágenes que salen varias veces (kripta_imagen_guardada.inc). */
struct bp_adelanto *bp_adelanto_empezar(bp_doc *doc, bp_arena *arena, const uint8_t *s, size_t n, const bp_val *res, int hilos,
                                        bool pagina, struct bp_adelanto **antes);
void bp_adelanto_acabar(struct bp_adelanto *a, struct bp_adelanto *antes);
void bp_adelanto_esperar(bp_doc *doc); /* a que nadie lea del documento */
void bp_img_vaciar(bp_doc *doc);
void bp_img_pagadas_soltar(bp_cuenta *c);
/* ¿Se lee a trozos, sin decodificarla entera (bp_render_giant_streaming)? */
bool bp_imagen_a_trozos(bp_doc *doc, bp_arena *arena, const bp_val *img_stm);
/* kripta_ventana.inc: la matriz con que la página entera pinta lo que en su ventana surf va con ctm, y dónde empieza surf en ella. */
bool bp_vt_pagina(const bp_surface *surf, bp_mat *ctm, int *x, int *y);
void bp_vt_medidas_de(const bp_surface *surf, bool ventana, int e[2]);
bool bp_vt_en_ventana(void); /* ¿pinta este hilo una ventana, o algo para ella? */

/* bp_render_image_xobject_fill en dos partes: la imagen leída y preparada, y sus filas, que se pueden pintar en cualquier orden y desde
 * varios hilos, cada uno con bp_imagen_plan_memoria float de trabajo. NULL con *cabe si no pinta nada; sin él, si no se puede, y si se
 * ve por su diccionario que no cabe en queda bytes, sin leerla. */
typedef struct bp_imagen_plan bp_imagen_plan;
bp_imagen_plan *bp_imagen_diferir(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, float alpha, bp_blend_mode bm,
                                  bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                  const int *caja, size_t queda, bool leida, bool *cabe);
size_t bp_imagen_plan_bytes(const bp_imagen_plan *p);
bool bp_imagen_plan_se_suma(const bp_imagen_plan *p);
/* Si p guarda las muestras de una imagen reducida con la caja exacta y sus celdas ya sumadas ocupan menos, y no más de tope, se queda
 * con las celdas: se pinta lo mismo. Devuelve los bytes que suelta. */
size_t bp_imagen_plan_sumar(bp_imagen_plan *p, double tope, int num_threads);
size_t bp_imagen_plan_memoria(const bp_imagen_plan *p);
void bp_imagen_plan_caja(const bp_imagen_plan *p, int caja[4]);
void bp_imagen_plan_filas(const bp_imagen_plan *p, bp_surface *surf, float *mem, int y0, int y1);
/* Las filas [y0, y1) de la página, enteras, a `bytes` (RGBA de 8 bits, `ancho` píxeles por fila), cuando lo último que las toca es la
 * imagen p y p tapa con alfa 1 todo lo que pinta: lo que bp_imagen_plan_filas dejaría en una superficie y `convertir` (la conversión a 8
 * bits de la página) sacaría de ella, sin pasar por la superficie. fondo: los 4 bytes de lo que hay debajo, para los píxeles de esas filas
 * a los que la imagen no llega; NULL si quien llama sabe que debajo no hay un color liso, y entonces la imagen tiene que llenarlas.
 * (dx, dy): dónde cae en la página el primer píxel de la superficie para la que se preparó p (la de un grupo, o la página: 0, 0).
 * rec: el recorte que se aplica luego a esa superficie (el de un grupo a su /BBox), o NULL: no puede cambiar ningún píxel de la imagen.
 * mem, como en bp_imagen_plan_filas; aparte, 8 float por píxel de ancho, o NULL. false, sin haber escrito nada, si la imagen no es de las
 * que valen (kripta_imagen_filas.inc) o no las llena sin fondo: sigue haciendo falta el camino de siempre. */
bool bp_imagen_plan_directa(const bp_imagen_plan *p, uint8_t *bytes, int ancho, int y0, int y1, const uint8_t *fondo, float *mem, float *aparte,
                            void (*convertir)(const float *rgba, uint8_t *bytes, size_t npx), int dx, int dy, const bp_recorte *rec);
void bp_imagen_plan_liberar(bp_imagen_plan *p);
/* Deja de él lo que cae en caja; false si no queda nada. */
bool bp_imagen_plan_cortar(bp_imagen_plan *p, const int caja[4]);

/* bp_ps.c */
typedef struct bp_ps_func bp_ps_func;
bp_ps_func *bp_func_compile(bp_doc *doc, bp_arena *arena, bp_val *func_val);
void bp_func_free(bp_ps_func *fn);
size_t bp_func_bytes(const bp_ps_func *fn); /* lo que ocupa, más o menos */
int bp_func_entradas(const bp_ps_func *fn); /* pares de /Domain */
void bp_func_dominio(const bp_ps_func *fn, double d[2]); /* el primero: fuera de él, la función vale lo que en el borde */
void bp_func_eval(const bp_ps_func *fn, const double *in, int n_in, double *out, int n_out);
/* Recién leída, y antes de repartirla en hilos: va a dar el color de cada píxel de una imagen, una malla o un sombreado del tipo 1. Una muestreada
 * de más de doce entradas puede interpolar menos que en un relleno, para no costar más que una de doce. fn puede ser NULL. */
void bp_func_por_pixel(bp_ps_func *fn);
/* Separation, DeviceN, Indexed o Lab ya leído, para pasar muchos colores a RGB desde varios hilos; NULL si cs no es de
 * esos. comps es su número de componentes, y nunca pasa de BP_CS_ESPECIAL_MAX. */
enum { BP_CS_ESPECIAL_MAX = 32 };
struct bp_cs_info;
struct bp_cs_info *bp_cs_especial(bp_doc *doc, bp_arena *arena, bp_val *cs, int *comps);
void bp_cs_especial_rgb(const struct bp_cs_info *cs, const double *comps, float rgb[3]);
void bp_cs_especial_liberar(struct bp_cs_info *cs);
/* /Range de un espacio [/Lab dic], {amin, amax, bmin, bmax}: de -100 a 100 si no lo da (ISO 32000-1, tabla 65). */
void bp_lab_rango(bp_doc *doc, bp_arena *arena, const bp_val *cs, double rango[4]);
/* ¿Es cs Separation /None, o DeviceN con todas las tintas /None? Pintar con él no deja marca (ISO 32000-1, 8.6.6.4 y 8.6.6.5). */
bool bp_cs_sin_marca(bp_doc *doc, bp_arena *arena, const bp_val *cs);
/* ¿Cambia /Resources algún espacio de dispositivo con DefaultGray, DefaultRGB o DefaultCMYK? (kripta_cs_defecto.inc) */
bool bp_cs_hay_defecto(bp_doc *doc, bp_arena *arena, const bp_val *resources);
int bp_render_shading_type1(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict,
                            bp_mat ctm, const uint8_t *clip_mask, int clip_w, int clip_h,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads);

/* kripta_cal.c: CalGray, CalRGB e ICCBased con un perfil de matriz, de gris, de tablas o de cuatro tintas */
typedef struct kripta_cal {
    bool hay, gris;
    float gamma[3], m[3][3];
    const float *curva[3]; /* las de un perfil ICC, que viven con el documento; NULL: con gamma */
    const struct kripta_icc_tablas *tablas; /* las de un perfil ICC, igual; NULL: con curvas y matriz */
    const kripta_cmyk_perfil *tintas; /* las de un ICCBased de cuatro tintas, igual, y entonces sin hay; NULL: las del dispositivo */
} kripta_cal;
void kripta_cal_leer(bp_doc *doc, bp_arena *arena, const bp_val *cs, kripta_cal *cal); /* cs ya resuelto */
/* El color del perfil de cs, un ICCBased ya resuelto; NULL si hay que tratarlo como el espacio de dispositivo de sus
 * componentes. Vive con el documento. */
const kripta_cal *kripta_icc_cal(bp_doc *doc, bp_arena *arena, const bp_val *cs);
/* Lo mismo con uno de cuatro tintas. */
const kripta_cmyk_perfil *kripta_icc_tintas(bp_doc *doc, bp_arena *arena, const bp_val *cs);
/* Un color suelto con ese perfil, sin preparar los demás; false si no lo hay. Sin cmyk, solo dice si lo hay. */
bool kripta_icc_tintas_rgb(bp_doc *doc, bp_arena *arena, const bp_val *cs, const float cmyk[4], float rgb[3]);
void kripta_icc_liberar(struct kripta_icc *t);
void kripta_cal_rgb(const kripta_cal *cal, float rgb[3]); /* entran sus componentes (la primera si es CalGray) y sale RGB */
/* Lo mismo con las dos curvas en tablas, para las muestras de una imagen: a menos de una décima de nivel de 8 bits. */
typedef struct kripta_cal_tabla kripta_cal_tabla;
kripta_cal_tabla *kripta_cal_tabla_nueva(const kripta_cal *cal); /* con free; NULL sin memoria */
size_t kripta_cal_tabla_bytes(const kripta_cal_tabla *t);
void kripta_cal_tabla_rgb(const kripta_cal_tabla *t, float rgb[3]);
void kripta_cal_tabla_de8(const kripta_cal_tabla *t, unsigned r, unsigned g, unsigned b, float rgb[3]); /* con perfil de tablas, muestras de 8 bits */
/* Los dos pasos de la anterior si no es de grises: la curva de cada componente y, de las tres, el color. */
float kripta_cal_tabla_lineal(const kripta_cal_tabla *t, int c, float v);
void kripta_cal_tabla_de_lineal(const kripta_cal_tabla *t, const float v[3], float rgb[3]);
enum { BP_CAL_TRAMOS = 4096 };
const float *kripta_cal_tabla_srgb(const kripta_cal_tabla *t); /* la segunda curva, en BP_CAL_TRAMOS + 2 valores */

/* kripta_axial.c */
bool kripta_axial_entradas(const double coords[4], bp_mat ctm, const uint8_t *clip_mask, int w, int y0, int y1,
                           int entradas, bool *usa);

/* bp_mesh_pat.c */
void bp_sumar_veces(double v[3], const double d[3], int n);
/* viva: caja [x0, y0, x1, y1) con todos los píxeles vivos de clip_mask, o NULL. */
/* Como bp_render_shading_type2_3, pero de lo pintado solo cuenta el alfa. */
int bp_shading23_forma(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict, bp_mat ctm, const uint8_t *clip_mask, const int *viva,
                       float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads);
int bp_render_shading_type2_3(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict,
                              bp_mat ctm, const uint8_t *clip_mask, const int *viva,
                              float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads);
int bp_render_shading_type5(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm,
                            bp_mat ctm, const uint8_t *clip_mask,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads);
/* Sombreados de malla tipo 4, 6 y 7 (kripta_mallas_4_6_7.inc); 0 si dibujó, -1 si no. Con caja [x0, y0, x1, y1), solo
 * pinta (y solo lee clip_mask) dentro; NULL, toda la superficie. */
int bp_render_shading_mesh(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm, bp_mat ctm,
                           const uint8_t *clip_mask, const int *caja, float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads);
int bp_render_shading_type5_rgba8(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm,
                                  bp_mat ctm, int w, int h, uint8_t *out_rgba8, int num_threads);
/* Relleno con el patrón de mosaico pat_stm, con el árbol de sus celdas; color es el de un patrón incoloro. 0 si pintó
 * (o no hay nada que pintar), 1 si el árbol no puede representar la celda (kripta_patron_mosaico.inc) y -1 si el patrón
 * no vale. */
/* Un relleno con patrón en una ventana de la página (kripta_ventana.inc): su caja con la página entera, en píxeles de la ventana, y la
 * esquina, el ancho y el alto de la página. NULL si no la hay o no se sabe. */
typedef struct bp_pat_pagina {
    double x0, y0, x1, y1, ex, ey, ancho, alto;
} bp_pat_pagina;
extern _Thread_local const bp_pat_pagina *bp_pat_entera;
bool bp_patron_holgado(void); /* kripta_patron_mosaico.inc */

int bp_render_tiling_pattern_fill(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3],
                                  bp_mat page_ctm, bp_mat fill_ctm,
                                  double rx0, double ry0, double rx1, double ry1,
                                  const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                                  bp_surface *surf, int num_threads);

/* bp_rast.c */
typedef struct bp_pt {
    double x, y;
} bp_pt;

typedef struct bp_subpath {
    int start;
    uint32_t count_closed; /* bits 0..30 = count, bit 31 = closed */
} bp_subpath;

#define BP_SUB_CLOSED_BIT 0x80000000u
#define BP_SUB_COUNT(s)   ((int)((s)->count_closed & 0x7FFFFFFFu))
#define BP_SUB_CLOSED(s)  (((s)->count_closed & BP_SUB_CLOSED_BIT) != 0u)

typedef struct bp_curvas bp_curvas; /* más abajo */
#define BP_SIN_VER 512 /* cajas que se guardan sin verse, 16 KiB */

typedef struct bp_path {
    bp_pt *pts;
    int pt_len, pt_cap;
    size_t pts_mmap_bytes;
    bp_subpath *subs;
    int sub_len, sub_cap;
    double cur_x, cur_y;
    bool has_cur;
    bool falta;        /* se le ha quitado un rectángulo porque cae lejos de la superficie */
    bool por_aplanar;  /* de sus curvas (curvas) solo está el punto de partida: bp_path_asentar */
    bool resumida;     /* alguna curva tiene menos puntos porque no se ve entera (bp_vista) */
    int callados;      /* cuántos menos, entre todas */
    bool curva_fuera;  /* alguna curva pasa por la página entera, y en la ventana que se pinta no se ve entera (bp_curva_en_pagina) */
    bool ondula;       /* alguna curva sube y baja en la superficie: resumida, puede tener menos vueltas (bp_c1_misma_regla) */
    int faltan_cajas;  /* las que no se han añadido porque no se ven, y en la página entera sí se verían, y su huella */
    bool cajas_lado;   /* si faltan, alguna está en las filas de la ventana, a un lado */
    uint64_t cajas_sin_ver;
    int cajas_fuera; /* las que en la página entera irían al lote de cajas y en la ventana no (bp_caja_en_pagina)... */
    bool caja_baja;  /* ... y si alguna es más baja que BP_CAJA_BAJA */
    double (*sin_ver)[4]; /* esas cajas, en píxeles y como irían en la página entera: las BP_SIN_VER primeras (bp_rs_puede_fino) */
    int sin_ver_len, sin_ver_cap;
    bool borde_fino; /* se traza el borde de unos glifos con menos de un píxel (trazo_fino_junto) */
    bool de_texto; /* son glifos, y faltan los que no se ven: no se sabe si en la página entera iría con lo más fino que un píxel */
    double cajas_borde[5]; /* si faltan, en píxeles y dentro de la página entera: lo que las abarca y la suma de sus altos (bp_rs_encajar) */
    double cajas_largo; /* y la de sus perímetros, enteros (bp_rs_cabe) */
    double cajas_alto; /* y la suma de sus dos lados altos, dentro de las filas de la página entera (ku_lineas) */
    double curvas_alto; /* lo que suben y bajan las curvas de más, o de menos, que sus vértices, en las mismas filas (ku_lineas) */
    /* En una ventana, las curvas a las que les faltan vértices. Si path va a recortar (bp_path_en_pagina), los que tendrían en la página
     * entera: cuántos más, y si hay alguna (con_pagina), en píxeles, lo que abarcan y lo que suben y bajan de más, dentro de sus filas
     * (bp_rs_encajar). */
    struct bp_resumida *resumidas; /* con más de BP_RESUMIDAS_MAX no lleva cobertura: no se apuntan más */
    struct bp_vista *resumidas_vista; /* la de todas */
    int resumidas_len, resumidas_cap;
    int pagina_puntos;
    double pagina_borde[5];
    bool con_pagina;
    double curvas_largo[2]; /* lo que recorren a lo ancho y a lo alto los puntos de control de las que ondulan de más que sus vértices */
    bool con_curvas;   /* tiene alguna del contenido que no es recta */
    bool caro;         /* en la página entera lo es, se vea lo que se vea (bp_paint_fill): va por KR (bp_path_caro) */
    bool caja_cierra;  /* solo falta una, y en la página entera la pinta K0, que cierra el lote de recortes: menuda, o en el borde */
    /* Lo que ha escrito el contenido hasta el punto sello_pts y el subtrayecto sello_subs: las curvas que asoman, por sus puntos de
     * control, porque sus vértices dependen de la vista (bp_path_sello). Lo de detrás está en pts y subs. */
    uint64_t sello;
    int sello_pts, sello_subs;
    double fuera[4];  /* en píxeles de la ventana, la caja de los vértices y las cajas que no se ven y en la página entera sí cuentan */
    bool con_fuera;   /* la hay: solo si se pinta con patrón, que se mide desde la caja del trazado entero (bp_vt_patron) */
    bp_curvas *curvas; /* dónde las anota el intérprete (NULL: no se anotan) */
    /* La última caja que el intérprete no ha añadido porque no se ve, mientras sea lo último del trazado: el punto actual que deja,
     * y los puntos y las cajas que había (bp_oculta_antes_op). */
    double oculta_x, oculta_y;
    int oculta_puntos, oculta_cajas;
    bool oculta;
} bp_path;

void bp_path_init(bp_path *p);
void bp_path_reset(bp_path *p);
void bp_path_free(bp_path *p);
/* Tope de puntos de una ruta (8 GiB de puntos): el doble cabe en int (los guiones reservan 2 · pt_len + 64 tramos),
 * y la cuenta de un subtrayecto en sus 31 bits. */
#define BP_RUTA_MAX_PUNTOS (1 << 29)
bool bp_path_grow_pts(bp_path *p, int extra);
bool bp_path_grow_subs(bp_path *p, int extra);
/* Dónde puede verse una ruta: la matriz de sus coordenadas al dispositivo y la caja del dispositivo [x0, x1] x [y0, y1]
 * fuera de la cual nada suyo deja huella (la superficie ampliada por el antialias y lo que el trazo sobresale). */
typedef struct bp_vista {
    bp_mat ctm;
    double x0, y0, x1, y1;
    double borde; /* lo que de su margen es del trazo: con otro grosor, la caja sería otra */
    bool entera;  /* aun así, con todos sus vértices (guiones) */
    bool medir;   /* apunta en bp_path.fuera los vértices de las curvas que se resumen */
    double fila0, fila1; /* las de la página entera, en píxeles de la superficie (bp_path.curvas_alto); iguales si no hace falta */
    double pagina[4]; /* en una ventana, la página entera, en píxeles de la superficie; si no, vacía */
} bp_vista;
/* Una curva de una ruta a la que le faltan vértices porque no se ven: sus puntos de control, sus tramos, y dónde están en pts el punto del
 * que sale y los que le quedan. */
#define BP_RESUMIDAS_MAX 65536
typedef struct bp_resumida {
    double q[8];
    int n, desde, quedan;
} bp_resumida;
/* Cuenta en pagina_puntos y pagina_borde lo que tendrían en la página entera las curvas resumidas de p. Si no hace falta justo, de las que
 * caben en ella no evalúa los vértices: los puntos salen igual, lo que suben y bajan puede errar en lo que devuelve, la caja es solo lo que
 * abarcan seguro, y en caja, lo que como mucho. Lo que sale vale hasta la próxima curva. */
double bp_path_en_pagina(bp_path *p, bool justo, double caja[4]);
/* Puntos de control de una ruta del contenido que es solo `m` y hasta BP_CURVAS_MAX Bézier seguidas: P0 y tres por
 * curva, en unidades de usuario. El intérprete no las aplana hasta que alguien necesita los vértices: un recorte que
 * C1 hace con la curva no los necesita. Con la ruta por aplanar, pts tiene solo P0; cur_x y cur_y, los de la ruta
 * entera. Valen mientras la ruta tenga pt_len puntos y un subtrayecto (bp_path_curvas). */
#define BP_CURVAS_MAX 16
struct bp_curvas {
    int n;           /* curvas */
    int pt_len;      /* puntos de la ruta */
    double tol;      /* bp_path_cubic: tolerancia y vista de todas, y de dónde salen (bp_curva_anotar) */
    bool con_vista;
    bp_vista vista;
    bp_mat ctm;
    double grosor, inglete;
    int guiones;
    bp_pt p[3 * BP_CURVAS_MAX + 1];
};
/* Las curvas de la ruta entera, o NULL si no se anotan o si lleva algo más. */
static inline const bp_curvas *bp_path_curvas(const bp_path *p) {
    const bp_curvas *q = p->curvas;
    return q && q->n > 0 && p->sub_len == 1 && q->pt_len == p->pt_len ? q : NULL;
}
void bp_path_aplanar_curvas(bp_path *p);
/* Antes de leer los vértices de una ruta del intérprete o de añadirle algo: aplana sus curvas si están pendientes. */
static inline void bp_path_asentar(bp_path *p) {
    if (p->por_aplanar) bp_path_aplanar_curvas(p);
}
/* Amplía p->fuera con la caja [x0, x1] x [y0, y1]. */
static inline void bp_path_fuera(bp_path *p, double x0, double y0, double x1, double y1) {
    double *q = p->fuera;
    q[0] = p->con_fuera && q[0] < x0 ? q[0] : x0;
    q[1] = p->con_fuera && q[1] < y0 ? q[1] : y0;
    q[2] = p->con_fuera && q[2] > x1 ? q[2] : x1;
    q[3] = p->con_fuera && q[3] > y1 ? q[3] : y1;
    p->con_fuera = true;
}
/* Aplana la cúbica del punto actual a P3 con tolerancia `flatness`. Con `vista`, los tramos que caen fuera de la caja
 * se resumen en cuerdas que tampoco entran en ella (el relleno, el recorte y el trazo dentro de la caja no cambian). */
void bp_path_cubic(bp_path *p, double x1, double y1, double x2, double y2, double x3, double y3, double flatness,
                   const bp_vista *vista);
/* Como bp_path_cubic, y el polígono conserva el área de la curva también con pocos tramos (contornos de glifos);
 * con uno solo, devuelve el área con signo entre la curva y la cuerda, que queda por repartir (0 con más). */
double bp_path_cubic_area(bp_path *p, double x1, double y1, double x2, double y2, double x3, double y3,
                          double flatness);
/* Tope de tramos por cúbica en bp_path_cubic. */
#define BP_CUBICA_MAX_TRAMOS 1024

static inline uint64_t bp_huella(uint64_t f, const void *p, size_t n) {
    uint64_t v;
    for (size_t i = 0; i + 8 <= n; i += 8) {
        memcpy(&v, (const uint8_t *)p + i, 8);
        f = (f ^ v) * 0x9E3779B97F4A7C15u;
        f ^= f >> 32;
    }
    return f;
}

/* Huella de lo que ha escrito el contenido en p, ya asentada: no depende de la vista con la que se han aplanado sus curvas. Dos con la
 * misma, y la misma matriz, cubren lo mismo de la superficie. */
static inline uint64_t bp_path_sello(const bp_path *p) {
    const int n = p->pt_len - p->sello_pts;
    uint64_t f = bp_huella(p->sello ^ (uint64_t)n, n > 0 ? p->pts + p->sello_pts : NULL, (size_t)n * sizeof(bp_pt)); /* sin puntos puede ser NULL */
    for (int k = p->sello_subs > 0 ? p->sello_subs - 1 : 0; k < p->sub_len; k++) { /* desde el que estaba abierto */
        const uint64_t s[1] = {(uint64_t)(k < p->sello_subs ? 0 : p->subs[k].start - p->sello_pts + 1) << 1 | BP_SUB_CLOSED(&p->subs[k])};
        f = bp_huella(f, s, sizeof(s));
    }
    return f;
}

static inline void bp_path_move(bp_path *p, double x, double y) {
    bp_path_asentar(p);
    if (p->sub_len > 0) {
        bp_subpath *last = &p->subs[p->sub_len - 1];
        if (last->count_closed == 1u) {
            p->pts[p->pt_len - 1].x = x;
            p->pts[p->pt_len - 1].y = y;
            p->cur_x = x;
            p->cur_y = y;
            p->has_cur = true;
            p->oculta = false;
            return;
        }
    }
    if (p->pt_len + 1 > p->pt_cap && !bp_path_grow_pts(p, 1)) return;
    if (p->sub_len + 1 > p->sub_cap && !bp_path_grow_subs(p, 1)) return;
    bp_subpath *sub = &p->subs[p->sub_len++];
    sub->start = p->pt_len;
    sub->count_closed = 1u;
    p->pts[p->pt_len].x = x;
    p->pts[p->pt_len].y = y;
    p->pt_len++;
    p->cur_x = x;
    p->cur_y = y;
    p->has_cur = true;
}

static inline void bp_path_line(bp_path *p, double x, double y) {
    bp_path_asentar(p);
    if (!p->has_cur || p->sub_len == 0) {
        bp_path_move(p, x, y);
        return;
    }
    if (BP_SUB_CLOSED(&p->subs[p->sub_len - 1])) {
        bp_path_move(p, p->cur_x, p->cur_y);
    }
    if (p->pt_len + 1 > p->pt_cap && !bp_path_grow_pts(p, 1)) return;
    p->pts[p->pt_len].x = x;
    p->pts[p->pt_len].y = y;
    p->pt_len++;
    p->subs[p->sub_len - 1].count_closed++;
    p->cur_x = x;
    p->cur_y = y;
}

static inline void bp_path_close(bp_path *p) {
    if (p->sub_len == 0) return;
    bp_subpath *sub = &p->subs[p->sub_len - 1];
    if (BP_SUB_COUNT(sub) > 0 && !BP_SUB_CLOSED(sub)) { /* cerrado ya, el punto actual es el que dejó */
        sub->count_closed |= BP_SUB_CLOSED_BIT;
        p->cur_x = p->pts[sub->start].x;
        p->cur_y = p->pts[sub->start].y;
        p->has_cur = true;
    }
}

static inline void bp_path_rect(bp_path *p, double x, double y, double w, double h) {
    bp_path_asentar(p);
    if (p->pt_len + 4 > p->pt_cap && !bp_path_grow_pts(p, 4)) return;
    if (p->sub_len + 1 > p->sub_cap && !bp_path_grow_subs(p, 1)) return;
    bp_subpath *sub = &p->subs[p->sub_len++];
    sub->start = p->pt_len;
    sub->count_closed = 4u | BP_SUB_CLOSED_BIT;
    bp_pt *dst = p->pts + p->pt_len;
    dst[0].x = x;     dst[0].y = y;
    dst[1].x = x + w; dst[1].y = y;
    dst[2].x = x + w; dst[2].y = y + h;
    dst[3].x = x;     dst[3].y = y + h;
    p->pt_len += 4;
    p->cur_x = x;
    p->cur_y = y;
    p->has_cur = true;
}

/* ISO 32000-1, 8.5.3.2 (operador S): un subcamino degenerado, un punto cerrado o dos o más puntos en las
 * mismas coordenadas, solo se pinta con remate redondo (un círculo de diámetro igual al grosor); con remate
 * plano o cuadrado no se pinta, porque su orientación no está determinada. «Mismas coordenadas» es igualdad
 * exacta de los puntos guardados, en el espacio de usuario: dos puntos distintos, por poco que difieran, dan
 * un segmento con orientación y se trazan como siempre. Un subcamino abierto de un solo punto (un m suelto)
 * no es degenerado y no pinta. */
static inline bool bp_sub_degenerado(const bp_path *p, const bp_subpath *sub) {
    int cnt = BP_SUB_COUNT(sub);
    if (cnt < 2 && !(cnt == 1 && BP_SUB_CLOSED(sub))) return false;
    const bp_pt *q = p->pts + sub->start;
    for (int i = 1; i < cnt; i++) {
        if (q[i].x != q[0].x || q[i].y != q[0].y) return false;
    }
    return true;
}

/* Con remate redondo la orientación no cuenta: un subcamino cuyos puntos distan del primero menos de
 * BP_PUNTO_TOL_PX píxeles pinta el mismo círculo, desplazado a lo sumo eso (el orden del redondeo a float de los
 * centros, kripta_trazo_puntos.inc). Con uniones (más de un segmento, o cerrado) hace falta además que sean redondas:
 * el pico de un inglete o el corte de un bisel dependen de la orientación. */
#define BP_PUNTO_TOL_PX (1.0 / 16384.0)
static inline bool bp_punto_casi_igual(bp_mat m, double dx, double dy) {
    return fabs(m.a * dx + m.c * dy) <= BP_PUNTO_TOL_PX && fabs(m.b * dx + m.d * dy) <= BP_PUNTO_TOL_PX;
}
static inline bool bp_sub_casi_punto(const bp_path *p, const bp_subpath *sub, bp_mat ctm, int line_join) {
    int cnt = BP_SUB_COUNT(sub);
    if (cnt < 2 || (line_join != 1 && (cnt > 2 || BP_SUB_CLOSED(sub)))) return false;
    const bp_pt *q = p->pts + sub->start;
    for (int i = 1; i < cnt; i++) {
        if (!bp_punto_casi_igual(ctm, q[i].x - q[0].x, q[i].y - q[0].y)) return false;
    }
    return true;
}

/* Un punto (subcamino degenerado con remate redondo) en el dispositivo (kripta_trazo_puntos.inc): el círculo de
 * diámetro igual al grosor llevado por la parte lineal de la CTM es la elipse
 * qa dx² + 2 qb dx dy + qc dy² <= 1 alrededor del centro, que cabe en |dx| <= ex, |dy| <= ey. */
typedef struct bp_punto_forma {
    double qa, qb, qc, ex, ey;
} bp_punto_forma;
/* Forma de los puntos de grosor line_width con la CTM ctm; false si no cubren nada (CTM singular, grosor nulo,
 * valores no finitos). */
bool bp_punto_forma_de(bp_mat ctm, double line_width, bp_punto_forma *f);
/* Subcaminos degenerados con remate redondo, diámetro de al menos un píxel y opacidad 1. */
void bp_rast_discos(bp_surface *surf, const uint8_t *clip, const bp_mat *ctm, const double *centros,
                    size_t n, double radio, const float rgb[3]);
/* ¿Centro (cx, cy) a menos de 2 px de las columnas [0, w) y las filas [y0, y1)? (falso con NaN o infinitos):
 * fuera un punto no cubre nada, y dentro las cuentas de sus muestras (kripta_trazo_puntos.inc) caben en int64. */
static inline bool bp_punto_cerca(double cx, double cy, int w, int y0, int y1) {
    return cx > -2.0 && cx < (double)w + 2.0 && cy > (double)y0 - 2.0 && cy < (double)y1 + 2.0;
}

/* Las muestras [k0, k1] de la fila de muestras s (8 por píxel en cada eje): lo que cubren unos puntos es una lista de
 * tramos (kripta_trazo_puntos.inc), función pura de su forma, sus centros y el tamaño de la superficie.
 * Los de las piezas (kripta_trazo_piezas.inc) llevan ~k0 < 0 en k0, y entre ellos van también sus aportes: con
 * s = ~fila < 0, lo que suman en el píxel de columna k0 & 65535 su área, k1 (2^24: un píxel), y las muestras que tocan,
 * k0 >> 16, contadas tantas veces como piezas las tocan. */
typedef struct bp_punto_tramo {
    int32_t s, k0, k1;
} bp_punto_tramo;
/* Las piezas de un píxel: las muestras que cubren y su cuenta (kripta_trazo_piezas.inc). */
typedef struct bp_pieza_px {
    uint64_t m, q;
} bp_pieza_px;
static inline int bp_tramo_fila(const bp_punto_tramo *v) { /* fila de píxeles */
    return v->s < 0 ? ~v->s : v->s / 8;
}
/* Cómo se ven unos puntos: con el tamaño de la superficie y sus coordenadas, todo lo que decide sus tramos. */
typedef struct bp_puntos_vista {
    bp_mat ctm;
    bp_punto_forma forma; /* de los puntos; de ceros si no son de racha */
    double grosor, remate;
} bp_puntos_vista;
#define BP_PUNTOS_LADO_MAX (INT32_MAX / 8) /* lado, en píxeles, de una superficie cuyas muestras caben en un tramo */
/* En v, los tramos de los n puntos de forma f y centros c (pares x, y) en una superficie de w x h. Devuelve cuántos; 0 si
 * serían más que puntos. */
size_t bp_puntos_tramos(const bp_punto_forma *f, const float *c, size_t n, int w, int h, bp_punto_tramo *v);

/* Pieza subpíxel (kripta_trazo_piezas.inc): un segmento (trazo de un subcamino abierto de dos vértices) o un polígono
 * convexo relleno. Primer vértice y lo que distan de él los demás, en el espacio de usuario. */
enum { BP_PIEZA_VERT = 8, BP_PIEZA_LADOS = 24, BP_PIEZA_SUP_MAX = 65535 };
#define BP_PIEZA_LADO 1.2 /* lo que mide como mucho un relleno en cada eje, en píxeles; un segmento, uno */
typedef struct bp_pieza {
    int n;
    bool trazo;
    double x, y, dx[BP_PIEZA_VERT], dy[BP_PIEZA_VERT]; /* dx[0] = dy[0] = 0 */
} bp_pieza;
/* Todo lo que decide la forma de una pieza en el dispositivo, comparable byte a byte: lo que distan sus vértices del
 * primero, en 2^-20 px, y, si es un trazo, la parte lineal de la CTM, el grosor y el remate. */
typedef struct bp_pieza_clave {
    double m[4], grosor;
    int32_t remate, n; /* remate: -1, un relleno */
    int32_t qx[BP_PIEZA_VERT], qy[BP_PIEZA_VERT];
} bp_pieza_clave;
/* La forma: un polígono convexo alrededor del centro de su caja, de medio ancho ex y medio alto ey (no más de 1). */
typedef struct bp_pieza_forma {
    double ex, ey;
    double cx, cy; /* del primer vértice al centro */
    int n;
    double x[BP_PIEZA_LADOS], y[BP_PIEZA_LADOS]; /* en el sentido de área positiva */
    uint32_t area; /* 2^24: un píxel */
} bp_pieza_forma;
/* false si la pieza no es subpíxel */
bool bp_pieza_clave_de(const bp_pieza *pz, bp_mat ctm, double line_width, int line_cap, bp_pieza_clave *k);
/* false si no es convexa o no cubre área (y entonces no es una pieza) */
bool bp_pieza_forma_de(const bp_pieza_clave *k, bp_pieza_forma *f);
/* En v, de BP_PIEZAS_TRAMOS, los tramos de las primeras piezas de las n de forma f y centros c, en una superficie de
 * w x h; en hechas, cuántas son. */
#define BP_PIEZAS_TRAMOS 1536
size_t bp_piezas_reducir(const bp_pieza_forma *f, const float *c, size_t n, int w, int h, bp_punto_tramo *v,
                         size_t *hechas);

/* Plano de máscaras de 8 x 8 muestras por píxel de una racha de puntos opacos de la misma pintura, en las filas
 * [y0, y1) (kripta_trazo_puntos.inc): poner hace el OR de las máscaras de los n puntos de centros c (pares x, y), sumar
 * el de n tramos ya calculados, y componer pinta la unión una vez y deja el plano vacío. Las teselas se piden al
 * tocarlas; sin memoria, lo que iba a una tesela se compone en su sitio. */
#define BP_PUNTOS_TESELA 32
typedef struct bp_puntos_plano {
    int w, y0, y1;
    int tw, th, ty0;     /* rejilla de teselas de las filas [y0, y1) */
    uint64_t **tes;      /* tw * th; NULL: tesela sin tocar */
    int *usadas, n_usadas;
    uint64_t **libres;   /* teselas vacías para reutilizar */
    int n_libres;
    bp_pieza_px **piezas; /* tw * th: las piezas de cada píxel de la tesela; NULL, no las hay */
    bp_pieza_px **p_libres;
    int n_p_libres;
    bp_surface *surf;    /* pintura de la racha abierta */
    const uint8_t *clip;
    float r, g, b;
} bp_puntos_plano;
void bp_puntos_plano_iniciar(bp_puntos_plano *p, int w, int y0, int y1);
void bp_puntos_plano_abrir(bp_puntos_plano *p, bp_surface *surf, const uint8_t *clip_mask, float r, float g,
                           float b);
void bp_puntos_plano_poner(bp_puntos_plano *p, const bp_punto_forma *f, const float *c, size_t n);
void bp_puntos_plano_sumar(bp_puntos_plano *p, const bp_punto_tramo *v, size_t n);
void bp_puntos_plano_componer(bp_puntos_plano *p);
void bp_puntos_plano_liberar(bp_puntos_plano *p);

/* Blending & Surface helpers */
bp_blend_mode bp_parse_blend_mode(const bp_val *v);
void bp_blend_rgb(bp_blend_mode bm, float br, float bg, float bb,
                  float sr, float sg, float sb, float *or_, float *og, float *ob);
void bp_composite_pixel(bp_surface *surf, int idx, float sr, float sg, float sb, float sa, bp_blend_mode bm);
void bp_componer_fila(float *d, int n, const float *rgba, float alpha);
/* fn con cada una de las n tareas de base (como mucho 64), a la vez. */
void bp_lanzar(void *(*fn)(void *), void *base, size_t tam, int n);
void bp_composite_surface(bp_surface *dst, const bp_surface *src, const float *smask_lum,
                          float group_alpha, bp_blend_mode bm, int num_threads);
void bp_composite_surface_offset(bp_surface *dst, const bp_surface *src, int dx0, int dy0,
                                 const float *smask_lum, float group_alpha,
                                 bp_blend_mode bm, int num_threads);
/* Lo mismo con un recorte, clip (NULL: ninguno), del tamaño de dst, además de smask_lum. */
void bp_composite_surface_recorte(bp_surface *dst, const bp_surface *src, int dx0, int dy0, const float *smask_lum,
                                  const uint8_t *clip, float group_alpha, bp_blend_mode bm, int num_threads);
/* solo, si no es NULL, la caja de dst en la que src puede no ser transparente (bp_textura_caja). */
void bp_composite_surface_affine(bp_surface *dst, const bp_surface *src, bp_mat src_to_dst, const float *smask_lum,
                                 float alpha, bp_blend_mode bm, const int solo[4], int num_threads);
/* En d, los píxeles de una superficie de w x h a los que llega la caja de una textura que se compone con src_to_dst. */
void bp_textura_caja(bp_mat src_to_dst, const int caja[4], int w, int h, int d[4]);
/* bp_composite_surface (src del tamaño de dst) solo en los píxeles de caja [x0, y0, x1, y1): los demás de dst no
 * cambian y de src y smask_lum solo se leen los de la caja. */
void bp_composite_surface_caja(bp_surface *dst, const bp_surface *src, const int caja[4], const float *smask_lum,
                               float group_alpha, bp_blend_mode bm, int num_threads);

/* Una imagen con recorte: se pinta en una capa transparente, con alfa 1 y en modo Normal, y la capa va a la superficie con el
 * recorte, el alfa y el modo del estado gráfico. Cada píxel de la imagen se pinta una vez, así que basta con un trozo de la capa. */
#define BP_CAPA_TROZO 512
typedef struct bp_capa {
    const uint8_t *clip; /* w x h de la superficie */
    float alpha;
    bp_blend_mode bm;
} bp_capa;
/* Los n píxeles (hasta BP_CAPA_TROZO) de fila, un trozo de la capa, sobre los de surf desde el i. */
void bp_capa_componer(bp_surface *surf, int i, int n, const float *fila, const bp_capa *capa);
/* Lo que deja pasar el recorte en n píxeles: 0, nada; 2, todo; 1, otra cosa. */
static inline int bp_capa_corta(const uint8_t *clip, int n) {
    uint8_t todos = 255, alguno = 0;
    for (int x = 0; x < n; x++) {
        todos &= clip[x];
        alguno |= clip[x];
    }
    return alguno == 0 ? 0 : todos == 255 ? 2 : 1;
}
/* ¿Sobra la capa donde el recorte no quita nada? Puesto en ella, vacía, un píxel se queda con su color y su alfa, y son los que van a la
 * superficie. */
static inline bool bp_capa_sobra(const bp_capa *capa, const bp_surface *surf) {
    return capa->alpha == 1.0f && capa->bm == BP_BM_NORMAL && surf->rgba && !surf->premul;
}
/* bp_render_image_xobject_fill así, sobre una superficie en float. */
int bp_render_image_xobject_capa(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, const bp_capa *capa,
                                 bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                 const int *caja, const uint8_t *dentro);

/* Rasterizers */
void bp_rast_fill_path(const bp_path *path, bp_mat ctm, bool even_odd,
                       float r, float g, float b, float a, bp_blend_mode bm,
                       const uint8_t *clip_mask, bp_surface *surf, int num_threads);
/* bp_rast_fill_path con más líneas por fila en un relleno muy denso (kripta_relleno_union.inc): las que diga bp_rast_lineas, que mira el
 * trazado en toda la página, de la fila y0 a la y1, y las descuenta de bp_cupo.densos. 0: las de siempre. */
int bp_rast_lineas(const bp_path *path, bp_mat ctm, bool even_odd, double y0, double y1, int num_threads);
/* ¿Pinta KR el relleno de path? Entonces no se puede repartir por filas con K0. */
bool bp_rast_caro(const bp_path *path, bp_mat ctm, int w, int h);
void bp_rast_fill_path_fino(const bp_path *path, bp_mat ctm, bool even_odd,
                            float r, float g, float b, float a, bp_blend_mode bm,
                            const uint8_t *clip_mask, bp_surface *surf, int lineas, int num_threads);
void bp_rast_clip_path(const bp_path *path, bp_mat ctm, bool even_odd,
                       uint8_t *clip_mask, int w, int h, int num_threads);
/* bp_rast_clip_path en las filas [f0, f1); las demás, que ya están a 0, no se tocan. */
void bp_rast_clip_filas(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *clip_mask, int w, int h, int f0,
                        int f1, int num_threads);
/* En cob (w × h, a cero), la cobertura de cada píxel por el interior de path, de 0 a 255: la misma que al rellenarlo.
 * Llega a 128 justo en los píxeles que deja vivos bp_rast_clip_path. */
void bp_rast_cobertura(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *cob, int w, int h, int num_threads);
/* Lo mismo en el trozo t (x0, y0, x1, y1) de una superficie de h filas, a la que lleva ctm: cob es solo él, y recibe los mismos bits que
 * en ella entera. Las filas a las que no llega la ruta se quedan como están. */
void bp_rast_cobertura_trozo(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *cob, const int t[4], int h, int num_threads);
/* Caja [x0, y0, x1, y1) fuera de la cual bp_rast_clip_path con esta ruta deja la máscara a 0 (vacía si la mata toda);
 * false si no se sabe sin barrerla. */
bool bp_rast_recorte_caja(const bp_path *path, bp_mat ctm, int w, int h, int caja[4]);
/* El recorte de bp_rast_clip_path (los mismos bytes) cuando todas sus aristas son verticales (rectángulos de los
 * ejes del dispositivo), sobre una máscara cuyos píxeles vivos están todos en caja [x0, y0, x1, y1): solo trabaja
 * en la caja, por tramos de filas iguales. -1: no aplica; 0: la máscara no cambia; 1: cambia (con aplicar, ya
 * escrita). Con 0, o con 1 y aplicar, la caja pasa a ser la de lo que puede quedar vivo. */
int bp_rast_clip_caja(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mask, int w, int h, int caja[4],
                      bool aplicar);
/* Qué hay en una máscara de recorte guardada (kripta_mascaras_recorte.inc y bp_c1_sobre_fija). */
typedef struct bp_c1_fija {
    enum { BP_FIJA_ROTA, BP_FIJA_PENDIENTE, BP_FIJA_HECHA } estado; /* ROTA: no se sabe qué hay en la máscara */
    int caja[4]; /* HECHA: la de lo vivo */
} bp_c1_fija;
/* Lo que hace bp_rast_clip_caja con caja al recortar, sin máscara. Donde no aplica, la deja igual. */
void bp_rast_clip_queda(const bp_path *path, bp_mat ctm, bool even_odd, int w, int h, int caja[4]);
#if defined(KRIPTA_C1)
#include "dibujo/kripta_recortes_lote.h" /* lote de recortes y rellenos */
#endif
/* Patrón de guiones de más de BP_GUIONES_CORTO longitudes. Va con dash_len > BP_GUIONES_CORTO (y sin dash_arr). El tramo i,
 * guion si es par, ocupa [suma[i], suma[i + 1]); con un número impar de longitudes hay dos vueltas seguidas. tinta[i]: lo
 * que suman los guiones anteriores al tramo i. Con ellas, trazar no cuesta más cuanto más largo sea el patrón. */
enum { BP_GUIONES_CORTO = 16 };
typedef struct bp_guiones_largo {
    int n; /* tramos, par */
    double *suma, *tinta;
} bp_guiones_largo;

/* Los presupuestos de trabajo de la página que dibuja este hilo, que es quien interpreta todo su contenido: así, con varias
 * páginas del documento a la vez, lo que gasta una no cambia las demás. */
typedef struct bp_cupo_pagina {
    int64_t grupos;       /* píxeles de los grupos no aislados y knockout (kripta_grupos.inc) */
    int64_t heredados;    /* lo mismo de los formularios que heredan sus /Resources, con el mismo tope aparte */
    int64_t formas;       /* lo mismo de las formas de lo que pinta un knockout (bp_ko_silueta_empezar), con el mismo tope aparte */
    int64_t tope;         /* de cada uno de los dos */
    int64_t smask, smask_tope; /* píxeles de las máscaras suaves anidadas en otras */
    int64_t her_px;       /* tope de píxeles de los formularios que heredan (bp_her_medida) */
    int64_t inl;          /* píxeles pintados por imágenes en línea (kripta_imagen_inline.inc) */
    int64_t patrones;     /* píxeles pintados por las celdas de kripta_patron_mosaico.inc */
    double densos;        /* lo que les queda a los rellenos muy densos para llevar más líneas por fila (ku_lineas) */
    double guiones;       /* filas de guiones finos pintadas por área (bp_rast.c) */
    int64_t trabajo;      /* lo ejecutado hasta ahora: bytes de contenido y de mallas, y píxeles de sombreados. No tiene tope: dice lo
                           * que cuesta repetir algo, y por eso no cuenta lo que se queda guardado para la siguiente vez */
    bool midiendo;        /* se está pintando la celda que dice lo que cuestan las demás (bp_patron_fundido) */
    unsigned pagina;      /* bp_doc.grupos_pagina de esta */
    unsigned usos;        /* cuenta las veces que un dibujo depende de estos presupuestos */
} bp_cupo_pagina;
extern _Thread_local bp_cupo_pagina bp_cupo;
void bp_rast_stroke_path(const bp_path *path, bp_mat ctm,
                         double line_width, int line_cap, int line_join, double miter_limit,
                         const double *dash_arr, int dash_len, double dash_phase, const bp_guiones_largo *largo,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, bp_surface *surf, int num_threads);

#ifdef KRIPTA_A70
/* A70: row-band painting of the pbin replay (kripta_pagina_franjas.inc).
 * Band entry points of the K0 rasterizers. Each one paints, of the operation the
 * coordinator would have painted, only the rows [band_y0, band_y1), with the same
 * per-pixel arithmetic and order. Callers guarantee the preconditions documented in
 * bp_rast.c (no thin-fill route, one edge band, band-invariant stroke route). */
void bp_a70_fill_band(const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm,
                      const uint8_t *clip_mask, bp_surface *surf, int band_y0, int band_y1);
bool bp_a70_stroke_band(const bp_path *path, bp_mat ctm,
                        double line_width, int line_cap, int line_join, double miter_limit,
                        const double *dash_arr, int dash_len, double dash_phase,
                        float r, float g, float b, float a, bp_blend_mode bm,
                        const uint8_t *clip_mask, bp_surface *surf, int band_y0, int band_y1,
                        bool check_only, double *half_w_out);
/* Un trazo enorme que se queda con su ruta y se pinta por bandas en otros hilos (bp_rast.c). */
typedef struct bp_trazo_cedido bp_trazo_cedido;
bp_trazo_cedido *bp_trazo_ceder(bp_path *path, bp_mat ctm, double line_width, int line_cap, int line_join, double miter_limit,
                                float r, float g, float b, float a, const uint8_t *clip_mask, bp_surface *surf, int bandas,
                                int hilos);
void bp_trazo_cedido_pintar(const bp_trazo_cedido *t, int banda);
void bp_trazo_cedido_soltar(bp_trazo_cedido *t);
/* LD1: piezas por franjas de la lista de dibujo de BG1 (kripta_lienzo.inc).
 * bp_ld_relleno_preparar decide, sin pintar, lo que haría bp_rast_fill_path con estos argumentos: si
 * iría por la ruta estándar con una banda de aristas, copia el path y devuelve el relleno (y en *x0, *x1
 * las columnas a las que puede llegar); si no pintaría nada, NULL con *nada = true; si iría por otra
 * ruta (polígono de un píxel: bp_rast_un_pixel; 1000 subpaths o más, path caro (KR), bandas de aristas) o falta memoria, NULL. */
typedef struct bp_ld_relleno bp_ld_relleno;
int bp_rast_un_pixel(const bp_path *path, bp_mat ctm, int w, int h, int *px, int *py, float *cov);
bp_ld_relleno *bp_ld_relleno_preparar(const bp_path *path, bp_mat ctm, bool even_odd,
                                      float r, float g, float b, float a, bp_blend_mode bm,
                                      int w, int h, int num_threads, int *x0, int *x1, bool *nada, const bp_pt *extremos);
bool bp_ld_relleno_blanco(const bp_ld_relleno *f);
/* Las aristas (una vez, en cualquier hilo) y las filas [*y0, *y1) a las que llega el relleno. */
void bp_ld_relleno_aristas(bp_ld_relleno *f, int *y0, int *y1);
/* El relleno, solo en las filas [Y0, Y1) de surf (la superficie o una vista con sus coordenadas). */
void bp_ld_relleno_filas(const bp_ld_relleno *f, bp_surface *surf, const uint8_t *clip_mask, int Y0, int Y1);
bool bp_ld_relleno_directo(const bp_ld_relleno *f);
void bp_ld_relleno_filas8(const bp_ld_relleno *f, bp_surface *surf, const uint8_t *clip_mask, uint8_t *salida, size_t paso, const float fondo[4],
                          int x0, int x1, int Y0, int Y1);
/* Un recorte por franjas: sus aristas, una vez, y lo que bp_rast_clip_filas deja en las filas [Y0, Y1) de mask (la máscara de
 * w columnas, o una vista con sus coordenadas). bp_ld_borde_crear da NULL sin memoria. */
typedef struct bp_ld_borde bp_ld_borde;
bp_ld_borde *bp_ld_borde_crear(const bp_path *path, bp_mat ctm, bool even_odd, int w, int h);
void bp_ld_borde_filas(const bp_ld_borde *b, uint8_t *mask, int Y0, int Y1);
void bp_ld_borde_liberar(bp_ld_borde *b);
void bp_ld_relleno_liberar(bp_ld_relleno *f);
void bp_ld_componer_filas(bp_surface *dst, const bp_surface *src, int dx0, int dy0, const float *lum, const uint8_t *clip,
                          float alpha, bp_blend_mode bm,
                          int r0, int r1, int c0, int c1);
#endif /* A70 */
/* bp_rast_stroke_path en dos partes (kripta_trazo_diferido.inc): el trazo preparado, y sus filas, que se pueden pintar en cualquier
 * orden y desde varios hilos. NULL con *cabe si no pinta nada; sin él, si no se puede. bp_trazo_plan_filas da false sin memoria. */
typedef struct bp_trazo_plan bp_trazo_plan;
bp_trazo_plan *bp_trazo_diferir(const bp_path *path, bp_mat ctm, double line_width, int line_cap, int line_join, double miter_limit,
                                const double *dash_arr, int dash_len, double dash_phase, const bp_guiones_largo *largo, float r, float g,
                                float b, float a, bp_blend_mode bm, bp_surface *surf, int num_threads, bool *cabe);
void bp_trazo_plan_caja(const bp_trazo_plan *p, int caja[4]);
/* Si el plan es solo un contorno que no se sabe pintar por filas, ese contorno, en el dispositivo, con su color, su opacidad y su
 * fusión: quien lo pidió lo rellena entero (bp_rast_fill_path, regla del número de vueltas) y bp_trazo_plan_filas no se usa. Si no, NULL. */
const bp_path *bp_trazo_plan_relleno(const bp_trazo_plan *p, float rgba[4], bp_blend_mode *bm);
size_t bp_trazo_plan_bytes(const bp_trazo_plan *p);
bool bp_trazo_plan_filas(const bp_trazo_plan *p, bp_surface *surf, const uint8_t *clip_mask, int y0, int y1);
void bp_trazo_plan_liberar(bp_trazo_plan *p);
/* bp_render.c */
int bp_exec_content_stream(bp_doc *doc, bp_arena *arena,
                           const uint8_t *stream_data, size_t stream_len,
                           const bp_val *resources, bp_mat base_ctm,
                           bp_surface *surf, int num_threads, int depth);

#if defined(KRIPTA_V4P) || defined(KRIPTA_V4G)
#include "sistema/kripta_hilos.h" /* grupo de hilos y lote de trazos */
#else
/* Sin el grupo de hilos, el reparto es un bucle en serie. */
static inline void bp_p_repartir(void (*fn)(void *arg, int i), void *arg, int n, int hilos) {
    (void)hilos;
    for (int i = 0; i < n; i++) fn(arg, i);
}
#endif
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
#include "dibujo/kripta_lienzo.h" /* lienzo diferido */
#endif
#if defined(KRIPTA_FIJO_FRANJAS) /* FRANJAS: filas de las composiciones de K0; ver src/dibujo/bp_rast.c */
void *bp_fijo_sh23_preparar(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict, bp_mat ctm, float alpha, bp_blend_mode bm);
void bp_fijo_sh23_filas(const void *p, bp_surface *surf, int x0, int y0, int y1);
void bp_fijo_sh23_liberar(void *p);
void bp_fijo_comp_affine_filas(bp_surface *dst, const bp_surface *src, bp_mat src_to_dst,
                               const float *smask_lum, float alpha, bp_blend_mode bm, int r0, int r1);
void bp_componer_media(bp_surface *dst, const float *src, int sw, int s, int dx0, int y, int x0, int x1,
                       const float *smask_lum, float alpha, bp_blend_mode bm);
void bp_fijo_comp_surf_filas(bp_surface *dst, const bp_surface *src, const float *smask_lum,
                             float group_alpha, bp_blend_mode bm, int r0, int r1);
#endif
#if defined(KRIPTA_FIJO_OBJSTM) /* FIJO: explorador de object streams; ver src/documento/kripta_objstm_adelantado.inc */
void *bp_fijo_explorar_ini(bp_doc *doc, const bp_val *resources, int num_threads);
void bp_fijo_explorar_fin(void *ex);
#endif
/* Bytes que puede guardar la lista de dibujo de una página (kripta_lienzo.inc). */
extern size_t bp_ld_copias_max;

/* El PDF que aún se está bajando (kripta_trozos.inc): se piden los bytes antes de leerlos. En los demás sistemas no hay nada que pedir. */
#if defined(BP_TROZOS)
enum { BP_TROZOS_COLA = 64 }; /* lo que se mira detrás del final de un objeto */
typedef void (*bp_traer_fn)(size_t off, size_t n); /* con n = 0, el fichero entero */
void bp_trozos_poner(const uint8_t *datos, size_t n, bp_traer_fn traer);
void bp_trozos_pedir(const uint8_t *p, size_t n);
void bp_trozos_hasta(const uint8_t *p, const char *fin);
void bp_trozos_todo(const uint8_t *p);
void bp_trozos_tabla(const bp_doc *doc);
size_t bp_trozos_objeto(const bp_doc *doc, size_t off);
void bp_trozos_cabe(bp_doc *doc, size_t pos, size_t tope);
int bp_trozos_salto(bp_doc *doc, bp_arena *arena, const bp_val *nodo, const bp_val *hijos, int pagina);
bool bp_trozos_quedan(const uint8_t *p); /* ¿es p de un PDF al que aún le pueden faltar? */
#else
#define bp_trozos_quedan(p) false
#define bp_trozos_pedir(p, n) ((void)0)
#define bp_trozos_hasta(p, fin) ((void)0)
#define bp_trozos_todo(p) ((void)0)
#define bp_trozos_tabla(doc) ((void)0)
#define bp_trozos_objeto(doc, off) SIZE_MAX
#define bp_trozos_cabe(doc, pos, tope) ((void)(tope))
#define bp_trozos_salto(doc, arena, nodo, hijos, pagina) 0
#endif

#endif /* BP_INTERNAL_H */
