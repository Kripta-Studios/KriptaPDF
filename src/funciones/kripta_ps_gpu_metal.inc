/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP_GPU (Kripta Studios, 2026-12-21). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Solo la incluye
 * src/funciones/kripta_ps_lotes_enteros.inc, en el reparto en trozos del sombreado tipo 1 (kp_sh1_repartir).
 *
 * Las cadenas perezosas de E1 (E1K_CHAINL: rondas (x, y) -> (y, (a2 y^2 + a1 y + b1 x + k) mod D) con el mismo D) se
 * reparten entre la CPU y la GPU (Metal), con el mismo entero como resultado. Idea de origen: Teseo (© 2026
 * aintoniodev, MIT) reparte las rondas modulares de las funciones tipo 4 entre la CPU y la GPU con Metal. Este código
 * es propio: de Teseo solo se ha tomado la idea (ver NOTICE).
 *
 * Reparto. Cada trozo de kp_sh1_repartir se marca al tomarlo (tomado[k]: 1 la CPU, 2 la GPU). La CPU los pide en
 * orden con el contador de bp_p_repartir. Un hilo aparte, el alimentador, reserva lotes de trozos seguidos desde el
 * final, junta sus puntos, hace en la CPU lo que no es cadena y manda las cadenas a la GPU; cuando vuelven, escribe
 * los trozos del lote que nadie ha tomado. Si la CPU llega a un lote reservado, lo hace ella y el alimentador lo
 * deja: la página nunca espera a la GPU, y si la GPU no existe, falla o tarda, la CPU lo hace todo, como sin GPU.
 * Arranque. Metal se carga con dlopen (no se enlaza nada) en otro hilo, la primera vez que un sombreado tiene trabajo
 * de sobra (puntos x rondas >= KP_GPU_MIN_TRABAJO), mientras la CPU ya calcula, o antes, al compilar un programa con
 * muchos mod (KP_GPU_MODS); queda listo para todo el proceso.
 * Memoria. El alimentador solo toca el contexto del sombreado con T->mu tomada, y nunca llama a Metal con ella:
 * kp_gpu_termina la toma tras el reparto y después nadie toca el contexto. La espera es corta: lo que el alimentador
 * hace en la CPU por lote está acotado (KP_GPU_OTRAS), y un lote con puntos que irían por el intérprete (entrada NaN o
 * -0, evaluación escalar del programa entero) no se hace con GPU. Cada alimentador suelta sus objetos de Metal al
 * acabar; un búfer de órdenes abandonado retiene sus búferes hasta que la GPU termina con él.
 * Los tramos de KP_ANILLO que son una cadena van igual (kp_gpu_anillo).
 * Exactitud: ver KP_GPU_MSL. Además, en cada lote se rehace en la CPU la cadena del primer punto y se compara. */

#include <dlfcn.h>
#include <stdatomic.h>
#include <time.h>

/* Carril-rondas de un sombreado para arrancar Metal. En el M6 (12 hilos), con la caché de Metal llena (arranque de
 * unos 12 ms): 5e9 (unos 30 ms de CPU) sale igual con GPU que sin ella y 1e10 (60 ms), un 20 % más rápido. */
#define KP_GPU_MIN_TRABAJO 8e9
#define KP_GPU_ENVIO 3.2e10         /* carril-rondas por envío como máximo (decenas de ms en la GPU) */
#define KP_GPU_PTS_MIN 16384        /* puntos por envío como mínimo: con menos, la GPU no se llena */
#define KP_GPU_PTS_0 65536          /* puntos del primer lote */
#define KP_GPU_PTS_MAX 131072       /* puntos por lote como máximo (con dos alimentadores, la GPU tiene el doble) */
#define KP_GPU_MEMORIA (16u << 20)  /* bytes por alimentador como máximo (lote de puntos y de E1) */
#define KP_GPU_CADENAS 8            /* cadenas por reparto como máximo */
#define KP_GPU_OTRAS 4e6            /* puntos x instrucciones de E1 que no son cadena, por lote: unos ms de CPU */
#define KP_GPU_CEDE 0.1             /* s como mucho con dos hilos menos mientras Metal arranca */
#define KP_GPU_ALIMENTADORES 2      /* hilos que preparan lotes: uno prepara mientras otro espera a la GPU */

/* Núcleos. Cada hilo hace dos puntos, i e i + g (g = (n + 1) / 2), y todas las rondas: io = r[0..n) l[n..2n).
 *  - kp_cadena_f (float): entradas y coeficientes (k, a2, a1, b1) en el representante centrado (|v| <= D/2). Con
 *    |x|, |y| <= H, la ronda t = fma(fma(a2, y, a1), y, fma(b1, x, k)) es exacta si |a2| H^2 + (|a1| + |b1|) H + |k|
 *    <= 2^24 (enteros exactos en float). q = rint(t * iD), con iD a menos de 2^-23 relativo de 1/D, está a menos de
 *    1/2 + 3/D de t/D, así que z = fma(-q, D, t) (exacta: es un entero pequeño) cumple |z| <= D/2 + 3 = H y
 *    z = t (mod D). kp_gpu_cad_de comprueba la cota en cada paso.
 *  - kp_cadena_i (enteros): entradas y coeficientes en [0, D); q = mulhi(t, floor((2^32 - 1) / D)) es floor(t/D) o
 *    uno menos si t < 2^32, así que r = t - q D queda en [0, 2D); se exige a2 (2D-1)^2 + (a1 + b1) (2D-1) + k < 2^32.
 *  - kp_cuad_f, kp_cuad_i: los mismos con todos los pasos y^2 + x + k (a2 = b1 = 1, a1 = 0), que solo leen k: la
 *    misma cuenta con dos operaciones menos por ronda (t = fma(y, y, x + k), exacta con la misma cota).
 * La salida es congruente con la exacta (mod D); la CPU la lleva a [0, D) (kp16_canon).
 *  - kz_anillo_s, kz_anillo_g (ushort): los tramos de KP_ANILLO que son una cadena (kz_cadena): t = y^2 + k o c*y + k, y
 *    (x, y) -> (y, x + t o x ^ t); el segundo, con t = (a2*y + a1)*y + k y las máscaras (v & pm) ^ px. La aritmética de ushort
 *    es la de Z/2^16Z, así que dan los mismos 16 bits que la CPU. */
static const char KP_GPU_MSL[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct kp_par { uint n, np, D, m; float Df, iD; };\n"
    "#define KP_NUCLEO(NOMBRE, T, TK, PASO, RESTO) \\\n"
    "kernel void NOMBRE(device int *io [[buffer(0)]], constant TK *k [[buffer(1)]], \\\n"
    "                   constant kp_par &p [[buffer(2)]], uint i [[thread_position_in_grid]]) { \\\n"
    "    uint g = (p.n + 1) / 2; \\\n"
    "    if (i >= g) return; \\\n"
    "    uint j = (i + g < p.n) ? i + g : i; \\\n"
    "    T x0 = (T)io[p.n + i], y0 = (T)io[i], x1 = (T)io[p.n + j], y1 = (T)io[j]; \\\n"
    "    for (uint s = 0; s < p.np; s++) { \\\n"
    "        TK c = k[s]; \\\n"
    "        T t0 = PASO(c, y0, x0), t1 = PASO(c, y1, x1); \\\n"
    "        x0 = y0; x1 = y1; \\\n"
    "        y0 = RESTO(t0); y1 = RESTO(t1); \\\n"
    "    } \\\n"
    "    io[i] = (int)y0; io[p.n + i] = (int)x0; \\\n"
    "    if (j != i) { io[j] = (int)y1; io[p.n + j] = (int)x1; } \\\n"
    "}\n"
    "#define KP_POLI_F(C, Y, X) fma(fma(C.y, Y, C.z), Y, fma(C.w, X, C.x))\n"
    "#define KP_CUAD_F(C, Y, X) fma(Y, Y, X + C)\n"
    "#define KP_RESTO_F(T) fma(-rint(T * p.iD), p.Df, T)\n"
    "#define KP_POLI_I(C, Y, X) ((C.y * Y + C.z) * Y + C.w * X + C.x)\n"
    "#define KP_CUAD_I(C, Y, X) (Y * Y + X + C)\n"
    "#define KP_RESTO_I(T) (T - mulhi(T, p.m) * p.D)\n"
    "#define KP_CANON2(C, V, U, W, Z) V = fma(U, U, fma(C.y, V, C.x)); W = fma(Z, Z, fma(C.y, W, C.x)); \\\n"
    "    V = KP_RESTO_F(V); W = KP_RESTO_F(W)\n"
    "kernel void kp_canon_f(device int *io [[buffer(0)]], constant float2 *k [[buffer(1)]], \n"
    "                       constant kp_par &p [[buffer(2)]], uint i [[thread_position_in_grid]]) { \n"
    "    uint g = (p.n + 1) / 2; \n"
    "    if (i >= g) return; \n"
    "    uint j = (i + g < p.n) ? i + g : i; \n"
    "    float x0 = io[p.n + i], y0 = io[i], x1 = io[p.n + j], y1 = io[j]; \n"
    "    for (uint t = 0, s = p.m;; t++) { \n"
    "        uint f = as_type<uint2>(k[t]).x; \n"
    "        for (; s + 4 <= f; s += 4) { \n"
    "            float2 a = k[s], b = k[s + 1], c = k[s + 2], d = k[s + 3]; \n"
    "            KP_CANON2(a, x0, y0, x1, y1); KP_CANON2(b, y0, x0, y1, x1); \n"
    "            KP_CANON2(c, x0, y0, x1, y1); KP_CANON2(d, y0, x0, y1, x1); \n"
    "        } \n"
    "        for (; s < f; s++) { \n"
    "            float2 c = k[s]; float a = y0, b = y1; \n"
    "            KP_CANON2(c, x0, y0, x1, y1); \n"
    "            y0 = x0; y1 = x1; x0 = a; x1 = b; \n"
    "        } \n"
    "        if (t + 1 == p.m) break; \n"
    "        float a = x0 + k[t].y, b = x1 + k[t].y; \n"
    "        x0 = y0; x1 = y1; \n"
    "        y0 = KP_RESTO_F(a); y1 = KP_RESTO_F(b); \n"
    "    } \n"
    "    io[i] = (int)y0; io[p.n + i] = (int)x0; \n"
    "    if (j != i) { io[j] = (int)y1; io[p.n + j] = (int)x1; } \n"
    "}\n"
    "#define KZ_NUCLEO(NOMBRE, TK, PASO) \\\n"
    "kernel void NOMBRE(device int *io [[buffer(0)]], constant TK *k [[buffer(1)]], \\\n"
    "                   constant kp_par &p [[buffer(2)]], uint i [[thread_position_in_grid]]) { \\\n"
    "    uint g = (p.n + 1) / 2, s = 0; \\\n"
    "    if (i >= g) return; \\\n"
    "    uint j = (i + g < p.n) ? i + g : i; \\\n"
    "    ushort2 x = ushort2(io[p.n + i], io[p.n + j]), y = ushort2(io[i], io[j]), t; \\\n"
    "    for (; s + 4 <= p.np; s += 4) { \\\n"
    "        TK a = k[s], b = k[s + 1], c = k[s + 2], d = k[s + 3]; \\\n"
    "        PASO(a, x, y); PASO(b, y, x); PASO(c, x, y); PASO(d, y, x); \\\n"
    "    } \\\n"
    "    for (; s < p.np; s++) { TK a = k[s]; PASO(a, x, y); t = x; x = y; y = t; } \\\n"
    "    io[i] = y.x; io[p.n + i] = x.x; \\\n"
    "    if (j != i) { io[j] = y.y; io[p.n + j] = x.y; } \\\n"
    "}\n"
    "struct kz_ronda { ushort k, a1, a2, x, pm, px; }; \n"
    "#define KZ_SIMPLE(C, X, Y) t = select(ushort2(C.y), Y, C.z != 0) * Y + C.x; X = select(X + t, X ^ t, C.w != 0)\n"
    "#define KZ_GENERAL(C, X, Y) t = (C.a2 * Y + C.a1) * Y + C.k; X = (select(X + t, X ^ t, C.x != 0) & C.pm) ^ C.px\n"
    "KZ_NUCLEO(kz_anillo_s, ushort4, KZ_SIMPLE)\n"
    "KZ_NUCLEO(kz_anillo_g, kz_ronda, KZ_GENERAL)\n"
    "KP_NUCLEO(kp_cadena_f, float, float4, KP_POLI_F, KP_RESTO_F)\n"
    "KP_NUCLEO(kp_cadena_i, uint, uint4, KP_POLI_I, KP_RESTO_I)\n"
    "KP_NUCLEO(kp_cuad_f, float, float, KP_CUAD_F, KP_RESTO_F)\n"
    "KP_NUCLEO(kp_cuad_i, uint, uint, KP_CUAD_I, KP_RESTO_I)\n";

typedef struct kp_gpu_par { uint32_t n, np, D, m; float Df, iD; } kp_gpu_par;   /* kp_par del núcleo */

/* ---------------------------------------------------------------- Metal sin Objective-C */

typedef void *kp_id;
typedef struct kp_mtl_tam { unsigned long w, h, d; } kp_mtl_tam;     /* MTLSize */
enum { KP_MTL_COMPLETADO = 4, KP_MTL_ERROR = 5 };                    /* MTLCommandBufferStatus */

static struct {
    kp_id (*clase)(const char *);
    void *(*sel)(const char *);
    void *msg;                  /* objc_msgSend: cada llamada lo convierte al prototipo del método */
    void *(*pool_push)(void);
    void (*pool_pop)(void *);
    /* núcleos: 0 float, 1 enteros; 2 y 3 los mismos con pasos y^2 + x + k; 4 canónica; 5 y 6, KP_ANILLO simple y general */
    kp_id dev, cola, pso[7];
    unsigned long grupo[7];     /* hilos por grupo */
} kp_mtl;
enum { KP_MTL_NUCLEOS = sizeof(kp_mtl.pso) / sizeof(kp_mtl.pso[0]) };

enum { KP_GPU_NADA = 0, KP_GPU_ARRANCA, KP_GPU_LISTA, KP_GPU_NO };
static atomic_int kp_gpu_estado;
static atomic_int kp_gpu_ocupada;   /* un reparto con GPU a la vez */

static kp_id kp_m(kp_id o, const char *s) { return ((kp_id (*)(kp_id, void *))kp_mtl.msg)(o, kp_mtl.sel(s)); }
static unsigned long kp_mu(kp_id o, const char *s) { return ((unsigned long (*)(kp_id, void *))kp_mtl.msg)(o, kp_mtl.sel(s)); }
static void kp_mv(kp_id o, const char *s) { ((void (*)(kp_id, void *))kp_mtl.msg)(o, kp_mtl.sel(s)); }
static kp_id kp_m1(kp_id o, const char *s, kp_id a) { return ((kp_id (*)(kp_id, void *, kp_id))kp_mtl.msg)(o, kp_mtl.sel(s), a); }
static void kp_suelta(kp_id o) { if (o) kp_mv(o, "release"); }
static kp_id kp_ns(const char *c) {
    return ((kp_id (*)(kp_id, void *, const char *))kp_mtl.msg)(kp_mtl.clase("NSString"), kp_mtl.sel("stringWithUTF8String:"), c);
}
static kp_id kp_bufer(const void *datos, size_t len) {     /* +1; almacenamiento compartido (opciones 0) */
    if (datos) return ((kp_id (*)(kp_id, void *, const void *, unsigned long, unsigned long))kp_mtl.msg)(
        kp_mtl.dev, kp_mtl.sel("newBufferWithBytes:length:options:"), datos, (unsigned long)len, 0ul);
    return ((kp_id (*)(kp_id, void *, unsigned long, unsigned long))kp_mtl.msg)(
        kp_mtl.dev, kp_mtl.sel("newBufferWithLength:options:"), (unsigned long)len, 0ul);
}
static void *kp_contenido(kp_id b) { return ((void *(*)(kp_id, void *))kp_mtl.msg)(b, kp_mtl.sel("contents")); }

static double kp_ahora(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}
static void kp_duerme_us(long us) {
    struct timespec t = {0, us * 1000L};
    nanosleep(&t, NULL);
}

/* Dispositivo, núcleos compilados y cola. false: no hay GPU utilizable (lo que se creó se suelta). */
static bool kp_gpu_carga(void) {
    void *lo = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW | RTLD_LOCAL);
    void *lm = lo ? dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOW | RTLD_LOCAL) : NULL;
    if (!lm) return false;
    kp_mtl.clase = (kp_id (*)(const char *))dlsym(lo, "objc_getClass");
    kp_mtl.sel = (void *(*)(const char *))dlsym(lo, "sel_registerName");
    kp_mtl.msg = dlsym(lo, "objc_msgSend");
    kp_mtl.pool_push = (void *(*)(void))dlsym(lo, "objc_autoreleasePoolPush");
    kp_mtl.pool_pop = (void (*)(void *))dlsym(lo, "objc_autoreleasePoolPop");
    kp_id (*todos)(void) = (kp_id (*)(void))dlsym(lm, "MTLCopyAllDevices");
    if (!kp_mtl.clase || !kp_mtl.sel || !kp_mtl.msg || !kp_mtl.pool_push || !kp_mtl.pool_pop || !todos) return false;
    void *pool = kp_mtl.pool_push();
    kp_id lista = todos();          /* +1 */
    if (lista && kp_mu(lista, "count") > 0) {
        kp_id d = ((kp_id (*)(kp_id, void *, unsigned long))kp_mtl.msg)(lista, kp_mtl.sel("objectAtIndex:"), 0ul);
        if (d) kp_mtl.dev = kp_m(d, "retain");
    }
    kp_suelta(lista);
    kp_id opc = NULL, lib = NULL, err = NULL;
    kp_id cls_opc = kp_mtl.clase("MTLCompileOptions"), fuente = kp_mtl.dev ? kp_ns(KP_GPU_MSL) : NULL;
    if (fuente && cls_opc && (opc = kp_m(kp_m(cls_opc, "alloc"), "init"))) {
        ((void (*)(kp_id, void *, bool))kp_mtl.msg)(opc, kp_mtl.sel("setFastMathEnabled:"), false);
        lib = ((kp_id (*)(kp_id, void *, kp_id, kp_id, kp_id *))kp_mtl.msg)(
            kp_mtl.dev, kp_mtl.sel("newLibraryWithSource:options:error:"), fuente, opc, &err);
    }
    static const char *const nombre[KP_MTL_NUCLEOS] = {"kp_cadena_f", "kp_cadena_i", "kp_cuad_f", "kp_cuad_i", "kp_canon_f",
                                                       "kz_anillo_s", "kz_anillo_g"};
    for (int i = 0; lib && i < KP_MTL_NUCLEOS; i++) {
        kp_id nom = kp_ns(nombre[i]);
        kp_id fn = nom ? kp_m1(lib, "newFunctionWithName:", nom) : NULL;
        if (fn) kp_mtl.pso[i] = ((kp_id (*)(kp_id, void *, kp_id, kp_id *))kp_mtl.msg)(
                kp_mtl.dev, kp_mtl.sel("newComputePipelineStateWithFunction:error:"), fn, &err);
        kp_suelta(fn);
        if (kp_mtl.pso[i]) {
            unsigned long a = kp_mu(kp_mtl.pso[i], "threadExecutionWidth");
            unsigned long t = kp_mu(kp_mtl.pso[i], "maxTotalThreadsPerThreadgroup");
            unsigned long gr = (a > 0 && a <= 256) ? (256 / a) * a : 0;
            kp_mtl.grupo[i] = (gr > t) ? (t / (a ? a : 1)) * a : gr;
        }
    }
    kp_suelta(lib);
    kp_suelta(opc);
    bool nucleos = true;
    for (int i = 0; i < KP_MTL_NUCLEOS; i++) nucleos = nucleos && kp_mtl.pso[i] && kp_mtl.grupo[i];
    if (nucleos) kp_mtl.cola = kp_m(kp_mtl.dev, "newCommandQueue");
    bool ok = kp_mtl.cola != NULL;
    if (!ok) {
        for (int i = 0; i < KP_MTL_NUCLEOS; i++) { kp_suelta(kp_mtl.pso[i]); kp_mtl.pso[i] = NULL; }
        kp_suelta(kp_mtl.dev);
        kp_mtl.dev = NULL;
    }
    kp_mtl.pool_pop(pool);
    return ok;
}

static void *kp_gpu_arranca(void *arg) {
    (void)arg;
    kp16_qos_alta();
    atomic_store(&kp_gpu_estado, kp_gpu_carga() ? KP_GPU_LISTA : KP_GPU_NO);
    return NULL;
}

/* ---------------------------------------------------------------- reparto */

typedef struct kp_gpu_trabajo {
    kp_sh1_job *J;              /* el reparto de la CPU */
    const sh_type1_ctx *ctx;
    int m;                      /* trozos */
    atomic_uchar *tomado;       /* por trozo: 0 libre, 1 CPU, 2 GPU */
    atomic_int frente;          /* último trozo que ha pedido la CPU */
    atomic_int terminado;       /* el reparto ha acabado: el alimentador ya no toca el contexto */
    atomic_int refs;
    atomic_int activos;         /* hilos de la CPU con un trozo */
    int plazas;                 /* hilos de la CPU mientras Metal arranca */
    pthread_mutex_t mu;         /* la tiene un alimentador mientras usa el contexto; protege lo de abajo */
    double rondas;              /* pasos de cadena por punto (todas las funciones) */
    int pts_max;                /* puntos por lote como máximo */
    double t_ini, gpu_t0;       /* inicio del reparto y del primer lote de la GPU */
    int fondo;                  /* los trozos [fondo, m) ya son de la GPU */
    int en_vuelo, gpu_hechos;   /* trozos en lotes de la GPU sin acabar y acabados */
} kp_gpu_trabajo;

typedef struct kp_gpu_cad {
    const void *ps;             /* la cadena o el tramo de KP_ANILLO (el programa vive mientras dura el reparto) */
    int np, modo;               /* modo: 0 float, 1 enteros */
    bool cuad;                  /* todos los pasos y^2 + x + k: núcleo kp_cuad_*, que solo lee k */
    const kp_canon_mapa *mapa;  /* cadena canónica: núcleo kp_canon_f, que lee (k, d) */
    uint32_t D;
    float iD;                   /* 1/D en float (modo 0) */
    int32_t *kc;                /* (k, a2, a1, b1) de cada paso, en [0, D): copia propia para la comprobación */
    uint16_t *kz;               /* KP_ANILLO: kz_n enteros por ronda, para kb (kz_n: 0 si es una cadena) */
    int kz_n;
    uint32_t tramos;            /* mapa: tramos entre intercambios, los de delante en kb */
    kp_id kb;                   /* claves en la GPU */
} kp_gpu_cad;

struct kp_gpu_lote {
    kp_gpu_trabajo *T;
    kp_id io;                   /* r y l de los puntos del lote */
    int32_t *io_p;              /* su memoria (compartida con la GPU) */
    size_t io_cap;              /* puntos */
    kp_gpu_cad cad[KP_GPU_CADENAS];
    int ncad;
    int ultimo;                 /* último trozo del lote: si lo toma la CPU, el lote se deja */
    double cr_s;                /* carril-rondas por segundo de la GPU (0: sin medir) */
};

static void kp_gpu_suelta(kp_gpu_trabajo *T) {
    if (atomic_fetch_sub(&T->refs, 1) != 1) return;
    pthread_mutex_destroy(&T->mu);
    free(T->tomado);
    free(T);
    atomic_store(&kp_gpu_ocupada, 0);
}

/* La cadena ps de G (la crea la primera vez: lee el programa, así que va con T->mu). Su búfer en la GPU lo crea
 * kp_gpu_envia, sin T->mu. Núcleo float si iD está a menos de 2^-23 relativo de 1/D y la cota de KP_GPU_MSL se
 * cumple en todos los pasos; si no, el de enteros si su cota se cumple; si no, nada. */
static kp_gpu_cad *kp_gpu_cad_de(struct kp_gpu_lote *G, const e1_paso *ps, int np, const kp_canon_mapa *mapa) {
    for (int i = 0; i < G->ncad; i++) if (G->cad[i].ps == ps && G->cad[i].np == np) return &G->cad[i];
    if (G->ncad == KP_GPU_CADENAS || np < 1) return NULL;
    const uint32_t D = ps[0].D;
    if (D < 2 || D > 65536) return NULL;
    const float iD = (float)(1.0 / (double)D);
    const double H = (double)(D / 2 + 3), h2 = 2.0 * D - 1.0;
    double cf = 0.0, ci = 0.0;
    bool cuad = true;
    for (int s = 0; s < np; s++) {
        if (ps[s].D != D) return NULL;
        cuad = cuad && ps[s].a2 == 1 && ps[s].a1 == 0 && ps[s].b1 == 1;
        const uint32_t v[4] = {ps[s].k2, ps[s].a2, ps[s].a1, ps[s].b1};
        double z[4];
        for (int e = 0; e < 4; e++) z[e] = fabs((double)v[e] > D / 2 ? (double)v[e] - D : (double)v[e]);
        cf = fmax(cf, z[1] * H * H + (z[2] + z[3]) * H + z[0]);
        ci = fmax(ci, (double)v[1] * h2 * h2 + ((double)v[2] + v[3]) * h2 + v[0]);
    }
    int modo = (fabs((double)iD * (double)D - 1.0) <= 0x1p-23 && cf <= 0x1p24) ? 0 : (ci < 0x1p32) ? 1 : -1;
    if (modo < 0 || (mapa && modo != 0)) return NULL;
    kp_gpu_cad *c = &G->cad[G->ncad];
    memset(c, 0, sizeof(*c));
    c->kc = (int32_t *)malloc((size_t)np * 4 * sizeof(int32_t));
    if (!c->kc) return NULL;
    c->ps = ps; c->np = np; c->D = D; c->iD = iD; c->modo = modo; c->cuad = cuad && !mapa; c->mapa = mapa;
    for (int s = 0; s < np; s++) {
        c->kc[4 * s] = (int32_t)ps[s].k2; c->kc[4 * s + 1] = (int32_t)ps[s].a2;
        c->kc[4 * s + 2] = (int32_t)ps[s].a1; c->kc[4 * s + 3] = (int32_t)ps[s].b1;
    }
    G->ncad++;
    return c;
}

/* La cadena del punto (r, l) en la CPU, con los coeficientes en [0, D): el resultado exacto en [0, D). */
static void kp_gpu_cadena_cpu(const kp_gpu_cad *c, int32_t r0, int32_t l0, int32_t *r, int32_t *l) {
    const int64_t D = c->D;
    int64_t y = kp16_canon(r0, (int32_t)D), x = kp16_canon(l0, (int32_t)D);
    for (int s = 0; s < c->np; s++) {
        const int32_t *k = c->kc + 4 * s;
        int64_t t = (k[1] * y * y + k[2] * y + k[3] * x + k[0]) % D;
        x = y;
        y = t;
    }
    *r = (int32_t)y;
    *l = (int32_t)x;
}

/* Manda la cadena c sobre los n puntos de G->io y espera, sin T->mu (aquí solo se toca lo del alimentador). true:
 * acabada bien. Se deja si la CPU toma el último trozo del lote, si el reparto termina o si pasa el plazo. */
static bool kp_gpu_envia(struct kp_gpu_lote *G, kp_gpu_cad *c, int n) {
    kp_gpu_trabajo *T = G->T;
    const int nuc = c->kz_n ? (c->kz_n == 4 ? 5 : 6) : c->mapa ? 4 : c->modo + (c->cuad ? 2 : 0), ncoef = c->cuad ? 1 : 4;
    if (!c->kb && c->kz_n && !(c->kb = kp_bufer(c->kz, (size_t)c->np * (size_t)c->kz_n * sizeof(uint16_t)))) return false;
    if (!c->kb && c->mapa) {
        /* kp_canon_f: por tramo entre intercambios, (dónde acaba, k del intercambio); detrás, (k, d) de cada ronda. */
        const int32_t D = (int32_t)c->D;
        int tramos = 1, t = 0;
        for (int s = 0; s < c->np; s++) tramos += c->kc[4 * s + 1] == 0;
        float *v = (float *)malloc((size_t)(c->np + 1) * 2 * sizeof(float));
        if (!v) return false;
        uint32_t w = (uint32_t)tramos;
        for (int s = 0; s <= c->np; s++) {
            const bool fin = s == c->np;
            const int32_t k = fin ? 0 : c->kc[4 * s], d = fin ? 0 : c->kc[4 * s + 3];
            const float kf = (float)(k > D / 2 ? k - D : k), df = (float)(d > D / 2 ? d - D : d);
            if (fin || c->kc[4 * s + 1] == 0) { memcpy(&v[2 * t], &w, sizeof(w)); v[2 * t + 1] = kf; t++; }
            else { v[2 * w] = kf; v[2 * w + 1] = df; w++; }
        }
        c->tramos = (uint32_t)tramos;
        c->kb = kp_bufer(v, (size_t)w * 2 * sizeof(float));
        free(v);
        if (!c->kb) return false;
    }
    if (!c->kb) {
        /* modo 0: coeficientes centrados, en float; modo 1: en [0, D). Con cuad, solo k. */
        int32_t *v = (int32_t *)malloc((size_t)c->np * ncoef * sizeof(int32_t));
        if (!v) return false;
        const int32_t D = (int32_t)c->D;
        for (int s = 0; s < c->np; s++) {
            for (int e = 0; e < ncoef; e++) {
                const int32_t k = c->kc[4 * s + e];
                if (c->modo == 0) {
                    const float f = (float)(k > D / 2 ? k - D : k);
                    memcpy(&v[s * ncoef + e], &f, sizeof(f));
                } else {
                    v[s * ncoef + e] = k;
                }
            }
        }
        c->kb = kp_bufer(v, (size_t)c->np * ncoef * sizeof(int32_t));
        free(v);
        if (!c->kb) return false;
    }
    kp_gpu_par par = {(uint32_t)n, (uint32_t)c->np, c->D, c->mapa ? c->tramos : c->kz_n ? 0 : 0xFFFFFFFFu / c->D, (float)c->D, c->iD};
    unsigned long hilos = ((unsigned long)n + 1) / 2, grupo = kp_mtl.grupo[nuc];
    kp_mtl_tam tg = {grupo, 1, 1}, ng = {(hilos + grupo - 1) / grupo, 1, 1};
    void *pool = kp_mtl.pool_push();
    kp_id cb = kp_m(kp_mtl.cola, "commandBuffer");
    kp_id enc = cb ? kp_m(cb, "computeCommandEncoder") : NULL;
    if (enc) {
        kp_m(cb, "retain");
        ((void (*)(kp_id, void *, kp_id))kp_mtl.msg)(enc, kp_mtl.sel("setComputePipelineState:"), kp_mtl.pso[nuc]);
        void (*pon)(kp_id, void *, kp_id, unsigned long, unsigned long) =
            (void (*)(kp_id, void *, kp_id, unsigned long, unsigned long))kp_mtl.msg;
        pon(enc, kp_mtl.sel("setBuffer:offset:atIndex:"), G->io, 0ul, 0ul);
        pon(enc, kp_mtl.sel("setBuffer:offset:atIndex:"), c->kb, 0ul, 1ul);
        ((void (*)(kp_id, void *, const void *, unsigned long, unsigned long))kp_mtl.msg)(
            enc, kp_mtl.sel("setBytes:length:atIndex:"), &par, (unsigned long)sizeof(par), 2ul);
        ((void (*)(kp_id, void *, kp_mtl_tam, kp_mtl_tam))kp_mtl.msg)(
            enc, kp_mtl.sel("dispatchThreadgroups:threadsPerThreadgroup:"), ng, tg);
        kp_mv(enc, "endEncoding");
        kp_mv(cb, "commit");
    }
    kp_mtl.pool_pop(pool);
    if (!enc) return false;
    const double t0 = kp_ahora();
    const double plazo = G->cr_s > 0.0 ? fmax(0.25, 8.0 * (double)n * c->np / G->cr_s) : 2.0;
    unsigned long st;
    bool deja = false;
    for (;;) {
        st = kp_mu(cb, "status");
        if (st >= KP_MTL_COMPLETADO) break;
        if (atomic_load(&T->terminado) || atomic_load(&T->tomado[G->ultimo])) { deja = true; break; }
        if (kp_ahora() - t0 > plazo) { atomic_store(&kp_gpu_estado, KP_GPU_NO); deja = true; break; }
        kp_duerme_us(100);
    }
    if (!deja && st == KP_MTL_COMPLETADO) kp_mv(cb, "waitUntilCompleted");     /* vuelve ya: orden de memoria */
    kp_suelta(cb);
    if (st == KP_MTL_ERROR) atomic_store(&kp_gpu_estado, KP_GPU_NO);
    if (deja || st != KP_MTL_COMPLETADO) return false;
    G->cr_s = (double)n * c->np / fmax(kp_ahora() - t0, 1e-6);
    return true;
}

/* Ver la declaración en kripta_ps_lotes_enteros.inc. Se llama con T->mu tomada y vuelve con ella tomada; la suelta
 * mientras habla con la GPU. */
static bool kp_gpu_cadena(struct kp_gpu_lote *G, const e1_paso *ps, int np, const kp_canon_mapa *mapa, const int32_t *r0,
                          const int32_t *l0, int32_t *dr, int32_t *dl, int n) {
    kp_gpu_trabajo *T = G->T;
    kp_gpu_cad *c = kp_gpu_cad_de(G, ps, np, mapa);
    if (!c || n < 1 || (size_t)n > G->io_cap) return false;
    const int32_t D = (int32_t)c->D;
    int32_t *io = G->io_p;
    for (int i = 0; i < n; i++) {
        int32_t r, l;
        if (mapa) kp_canon_entra(mapa, D, l0[i], r0[i], &l, &r);
        else { r = kp16_canon(r0[i], D); l = kp16_canon(l0[i], D); }
        if (c->modo == 0) { if (r > D / 2) r -= D; if (l > D / 2) l -= D; }
        io[i] = r;
        io[n + i] = l;
    }
    int32_t r_cpu, l_cpu, r1 = io[0], l1 = io[n];
    pthread_mutex_unlock(&T->mu);
    bool ok = kp_gpu_envia(G, c, n);
    if (ok) kp_gpu_cadena_cpu(c, r1, l1, &r_cpu, &l_cpu);    /* comprobación: el primer punto */
    pthread_mutex_lock(&T->mu);
    if (!ok || atomic_load(&T->terminado)) return false;
    const bool bien = kp16_canon(io[0], D) == r_cpu && kp16_canon(io[n], D) == l_cpu;
    for (int i = 0; i < n; i++) {
        if (mapa) { kp_canon_sale(mapa, D, io[n + i], io[i], &dl[i], &dr[i]); continue; }
        dr[i] = kp16_canon(io[i], D);
        dl[i] = kp16_canon(io[n + i], D);
    }
    if (!bien) { atomic_store(&kp_gpu_estado, KP_GPU_NO); return false; }
    return true;
}

/* Lo mismo con un tramo de KP_ANILLO que es una cadena. El primer punto lo hace también la CPU, y se compara. */
static bool kp_gpu_anillo(struct kp_gpu_lote *G, const kz_tramo *t, int32_t *I, int L, int n) {
    kp_gpu_trabajo *T = G->T;
    kp_gpu_cad *c = NULL;
    for (int i = 0; i < G->ncad && !c; i++) if (G->cad[i].ps == t) c = &G->cad[i];
    if (n < 1 || (size_t)n > G->io_cap || !t->cadena) return false;
    if (!c) {
        const int kn = t->cadena == KZ_CADENA_SIMPLE ? 4 : 6;
        uint16_t *v = G->ncad < KP_GPU_CADENAS ? (uint16_t *)malloc((size_t)t->n * (size_t)kn * sizeof(uint16_t)) : NULL;
        if (!v) return false;
        for (int s = 0; s < t->n; s++) {
            const kz_ronda q = kz_ronda_de(&t->code[s]);
            const uint16_t w[6] = {q.k, q.a1, q.a2, q.x, q.pm, q.px};
            memcpy(v + (size_t)s * (size_t)kn, w, (size_t)kn * sizeof(uint16_t));
        }
        c = &G->cad[G->ncad++];
        memset(c, 0, sizeof(*c));
        c->ps = t; c->np = t->n; c->kz = v; c->kz_n = kn;
    }
    const int32_t *y = I + (size_t)t->e[t->ey].v * L, *x = I + (size_t)t->e[t->ex].v * L;
    int32_t *io = G->io_p, antes[KZ_PUERTOS];
    memcpy(io, y, (size_t)n * sizeof(int32_t));
    memcpy(io + n, x, (size_t)n * sizeof(int32_t));
    kz_run(t, I, L, 1);
    for (int s = 0; s < t->ns; s++) antes[s] = I[(size_t)t->s[s].v * L];
    pthread_mutex_unlock(&T->mu);
    const bool ok = kp_gpu_envia(G, c, n);
    pthread_mutex_lock(&T->mu);
    if (!ok || atomic_load(&T->terminado)) return false;
    bool bien = true;
    for (int s = 0; s < t->ns; s++) {
        int32_t *v = I + (size_t)t->s[s].v * L;
        const int32_t *r = t->s[s].ultima ? io : io + n;
        const uint16_t m = t->s[s].masc;
        if (t->s[s].signo) for (int i = 0; i < n; i++) v[i] = (int16_t)(uint16_t)r[i];
        else for (int i = 0; i < n; i++) v[i] = r[i] & m;
        bien = bien && v[0] == antes[s];
    }
    if (!bien) atomic_store(&kp_gpu_estado, KP_GPU_NO);
    return bien;
}

/* Un alimentador: lotes de trozos desde el final mientras a la GPU le toque una parte suficiente de lo que queda.
 * Hay KP_GPU_ALIMENTADORES: mientras uno espera a la GPU, otro prepara su lote. */
static void kp_gpu_lotes(kp_gpu_trabajo *T) {
    const sh_type1_ctx *ctx = T->ctx;
    struct kp_gpu_lote G;
    memset(&G, 0, sizeof(G));
    G.T = T;
    int tmax = T->pts_max / KP_TROZO_PX, tmin = KP_GPU_PTS_MIN / KP_TROZO_PX, t0 = KP_GPU_PTS_0 / KP_TROZO_PX;
    size_t cap = kp_trozos_cap(ctx, (size_t)tmax);
    int lanes = (int)((cap + E1_CB - 1) & ~(size_t)(E1_CB - 1));
    kp_sh1_ranura R;
    memset(&R, 0, sizeof(R));
    int *off = (int *)malloc(((size_t)tmax + 1) * sizeof(int));
    G.io = kp_bufer(NULL, (size_t)lanes * 2 * sizeof(int32_t));
    G.io_p = G.io ? (int32_t *)kp_contenido(G.io) : NULL;
    G.io_cap = (size_t)lanes;
    pthread_mutex_lock(&T->mu);
    bool vivo = off && G.io_p && !atomic_load(&T->terminado) && kp_ranura_reserva(&R, ctx, cap, lanes);
    for (int c = 0; vivo && c < ctx->n_funcs; c++) R.ws[c].gpu = &G;
    while (vivo && !atomic_load(&T->terminado) && atomic_load(&kp_gpu_estado) == KP_GPU_LISTA) {
        int f = atomic_load_explicit(&T->frente, memory_order_relaxed) + 1;
        int libres = T->fondo - f, t;
        double ahora = kp_ahora();
        if (T->gpu_hechos > 0 && f > 0) {
            /* que la GPU (con lo que ya tiene) y la CPU acaben a la vez: (libres - t) / c = (en_vuelo + t) / g */
            double g = T->gpu_hechos / (ahora - T->gpu_t0), c = (double)f / (ahora - T->t_ini);
            t = (int)((g * libres - c * T->en_vuelo) / (g + c));
        } else {
            t = (t0 < libres / 2) ? t0 : libres / 2;
        }
        if (t > tmax) t = tmax;
        if (t < tmin) break;
        int a = T->fondo - t, b = T->fondo;
        T->fondo = a;
        T->en_vuelo += t;
        if (T->gpu_t0 == 0.0) T->gpu_t0 = ahora;
        G.ultimo = b - 1;
        int n = 0;
        off[0] = 0;
        for (int k = a; k < b; k++) { kp_sh1_trozo16_junta(ctx, &R, k, &n); off[k - a + 1] = n; }
        bool ok = kp_sh1_calcula(ctx, &R, n);
        T->en_vuelo -= t;
        if (!ok) break;
        T->gpu_hechos += t;
        for (int k = a; k < b; k++) {
            unsigned char libre = 0;
            if (atomic_compare_exchange_strong(&T->tomado[k], &libre, 2)) kp_sh1_escribe(ctx, &R, off[k - a], off[k - a + 1]);
        }
    }
    pthread_mutex_unlock(&T->mu);
    kp_ranura_libera(&R);
    free(off);
    kp_suelta(G.io);
    for (int i = 0; i < G.ncad; i++) { kp_suelta(G.cad[i].kb); free(G.cad[i].kc); free(G.cad[i].kz); }
}

static void *kp_gpu_alimenta(void *arg) {
    kp_gpu_trabajo *T = (kp_gpu_trabajo *)arg;
    kp16_qos_alta();
    while (atomic_load(&kp_gpu_estado) == KP_GPU_ARRANCA && !atomic_load(&T->terminado)) kp_duerme_us(500);
    if (atomic_load(&kp_gpu_estado) == KP_GPU_LISTA) {
        void *pool = kp_mtl.pool_push();
        kp_gpu_lotes(T);
        kp_mtl.pool_pop(pool);
    }
    kp_gpu_suelta(T);
    return NULL;
}

/* Trozo k de la CPU con GPU en marcha: solo si nadie lo ha tomado. */
static void kp_sh1_trozo16_gpu(void *arg, int k) {
    kp_gpu_trabajo *T = (kp_gpu_trabajo *)arg;
    atomic_store_explicit(&T->frente, k, memory_order_relaxed);
    unsigned char libre = 0;
    if (!atomic_compare_exchange_strong(&T->tomado[k], &libre, 1)) return;
    /* Mientras Metal arranca, dos hilos menos: con todos los núcleos ocupados, el arranque (dlopen, dispositivo,
     * compilar) pasa de unos 12 ms a 60-130 ms. Como mucho KP_GPU_CEDE s y mientras la CPU no lleve un cuarto de
     * los trozos, para que una página corta no lo note. */
    int n = atomic_fetch_add(&T->activos, 1);
    while (n >= T->plazas && atomic_load(&kp_gpu_estado) == KP_GPU_ARRANCA && kp_ahora() - T->t_ini < KP_GPU_CEDE &&
           k < T->m / 4) {
        atomic_fetch_sub(&T->activos, 1);
        kp_duerme_us(200);
        n = atomic_fetch_add(&T->activos, 1);
    }
    kp_sh1_trozo16(T->J, k);
    atomic_fetch_sub(&T->activos, 1);
}

static bool kp_gpu_hilo(void *(*fn)(void *), void *arg) {
    pthread_t h;
    if (bp_hilo_crear(&h, NULL, fn, arg) != 0) return false;
    pthread_detach(h);
    return true;
}

/* Arranca Metal si nadie lo ha hecho. */
static void kp_gpu_prepara(void) {
    int nada = KP_GPU_NADA;
    if (atomic_compare_exchange_strong(&kp_gpu_estado, &nada, KP_GPU_ARRANCA) && !kp_gpu_hilo(kp_gpu_arranca, NULL))
        atomic_store(&kp_gpu_estado, KP_GPU_NO);
}

/* El reparto de los m trozos de J, con GPU si el trabajo lo justifica y hay (o puede haber) GPU; NULL: sin GPU. */
static kp_gpu_trabajo *kp_gpu_empieza(kp_sh1_job *J, int m, int nt) {
    const sh_type1_ctx *ctx = J->ctx;
    if (atomic_load(&kp_gpu_estado) == KP_GPU_NO) return NULL;
    double rondas = 0.0, otras = 0.0;
    double bytes = sizeof(f1_pt) + 7 * sizeof(double) + 2 * sizeof(int32_t);   /* por punto: ranura y búfer io */
    int cadenas = 0;
    for (int c = 0; c < ctx->n_funcs; c++) {
        const e1_prog *P = ctx->funcs[c]->u.t4.prog->e1;
        for (int i = 0; i < P->n_code; i++) {
            const kz_tramo *t = P->code[i].op == E1K_ANILLO ? P->anillo + P->code[i].k : NULL;
            if (P->code[i].op == E1K_CHAINL || (t && t->cadena)) { rondas += t ? t->n : P->code[i].k2; cadenas++; }
            else otras += t ? t->n : 1.0;
        }
        bytes += (double)P->n_ri * 4 + (double)P->n_rf * 8 + 1;
    }
    /* solo si las cadenas son casi todo el trabajo: el alimentador hace el resto de su lote en la CPU */
    if (rondas < 64.0 * otras || rondas * ctx->surf->w * ctx->surf->h < KP_GPU_MIN_TRABAJO) return NULL;
    double pts_max = fmin(fmin(KP_GPU_PTS_MAX, KP_GPU_ENVIO / rondas), KP_GPU_MEMORIA / bytes);
    pts_max = fmin(pts_max, KP_GPU_OTRAS / fmax(otras, 1.0));
    if (pts_max < KP_GPU_PTS_MIN || cadenas > KP_GPU_CADENAS || m < 4 * (KP_GPU_PTS_MIN / KP_TROZO_PX)) return NULL;
    if (atomic_exchange(&kp_gpu_ocupada, 1)) return NULL;
    kp_gpu_trabajo *T = (kp_gpu_trabajo *)calloc(1, sizeof(kp_gpu_trabajo));
    atomic_uchar *tomado = (atomic_uchar *)calloc((size_t)m, sizeof(atomic_uchar));
    if (!T || !tomado || pthread_mutex_init(&T->mu, NULL) != 0) {
        free(T); free(tomado);
        atomic_store(&kp_gpu_ocupada, 0);
        return NULL;
    }
    T->J = J; T->ctx = ctx; T->m = m; T->tomado = tomado; T->rondas = rondas; T->pts_max = (int)pts_max;
    T->t_ini = kp_ahora(); T->fondo = m; T->plazas = (nt > 4) ? nt - 2 : nt;
    atomic_init(&T->frente, -1);
    atomic_init(&T->terminado, 0);
    atomic_init(&T->refs, 1);
    kp_gpu_prepara();
    for (int i = 0; i < KP_GPU_ALIMENTADORES; i++) {
        atomic_fetch_add(&T->refs, 1);
        if (!kp_gpu_hilo(kp_gpu_alimenta, T)) atomic_fetch_sub(&T->refs, 1);
    }
    if (atomic_load(&T->refs) == 1) { kp_gpu_suelta(T); return NULL; }
    return T;
}

/* Tras el reparto (todos los trozos tomados): espera a que el alimentador deje el contexto. */
static void kp_gpu_termina(kp_gpu_trabajo *T) {
    atomic_store(&T->terminado, 1);
    pthread_mutex_lock(&T->mu);
    pthread_mutex_unlock(&T->mu);
    kp_gpu_suelta(T);
}
