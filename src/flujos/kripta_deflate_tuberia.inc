/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60 (Kripta Studios, 2026-12-18): tubería Deflate continua. Decodifica un flujo zlib grande con varios hilos y
 * lo entrega por partes, sin esperar a tenerlo entero.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_G60 (src/kripta_profile.h).
 * La usan la imagen gigante (kripta_imagen_gigante.inc), el XRef (kripta_xref_tuberia.inc) y el contenido de la página
 * (kripta_contenido_tuberia.inc).
 *
 * Procedencia. Adaptado de Quijote 2 v2.0.0 (github.com/DVerdeV/quijote@76eb41b, src/inflar.c e
 * inflar_nucleo.h; licencia MIT, Copyright (c) 2026 Damián Verde (DVerdeV); texto de la licencia en
 * LICENSES/Quijote-MIT.txt). Partes de este fichero siguen de cerca el código original (el estado
 * de cada zona, el buscador de bloques por máscara, la toma y recarga de bits) y se usan bajo los
 * términos de esa licencia. Del diseño de Quijote 2 se toman:
 *   - zonas de entrada de tamaño fijo decodificadas a ciegas en paralelo, con marcadores de
 *     16 bits para las referencias a la ventana desconocida y paso a 8 bits en cuanto los
 *     últimos 32 KiB propios no tienen marcadores;
 *   - un cosedor en serie que acepta una zona si empieza exactamente donde terminó lo anterior
 *     y si no decodifica él mismo el hueco con la ventana real (sin barreras de oleada);
 *     (con cfg->fichas, en su lugar, los símbolos separados: kripta_deflate_fichas.inc);
 *   - resolución de marcadores por piezas pequeñas (caben en L1) entregadas a quien reduce;
 *   - tabla combinada de 11 bits y buscador de bloques por máscara de 64 posiciones + Kraft.
 * Son de Kripta Studios la integración en el motor, la política de memoria (búferes que crecen,
 * recarga deslizante de la entrada, tope blando por parte) y la interfaz.
 *
 * Flujos hostiles o dañados (el Adler-32 del final no se comprueba):
 *   - El cosedor solo acepta una zona especulada con la ventana real completa (t->hist == G60_VENT);
 *     si no, cose él mismo y una distancia anterior al comienzo del flujo falla como en zlib
 *     («invalid distance too far back»).
 *   - Una parte que acaba más allá de los 8 * len bits del flujo (ha leído el relleno de ceros) es
 *     un error y no se entrega, como el flujo truncado de zlib (Z_BUF_ERROR).
 *
 * Interfaz (todo static; el incluidor define G60_PREAD(fd, dst, n, off) -> int64_t):
 *   int g60_flujo(const g60_cfg *cfg, uint64_t *total_out)
 *     0  flujo completo (o parada limpia en cfg->parar), -1 datos no válidos o callback != 0,
 *     1  no aplicable (cabecera zlib, tamaño): el llamador usa su ruta original; en ese caso
 *        no se ha llamado a ningún callback.
 *   mapa8 se llama en paralelo, sin orden, desde cualquier hilo (hilo = 0..hilos-1) con trozos del
 *   flujo decodificado: (pos, datos, n). Los marcadores llegan ya resueltos y los datos solo valen
 *   durante la llamada.
 *   Con hueco, los marcadores se resuelven directamente donde diga el llamador: hueco(pos, &n) da
 *   sitio para los n bytes desde pos (puede bajar n; NULL para abandonar) y puesto(pos, n) avisa de
 *   que ya están escritos.
 *   Con parte en lugar de mapa8, cada parte llega entera en una llamada: su número (desde 0, sin huecos), su posición y
 *   sus bytes en dos tramos seguidos, a y b, que el llamador puede cambiar. Las partes se reparten en orden: cuando
 *   empieza una llamada, las de todas las partes anteriores han empezado o han acabado, así que puede esperarlas.
 *   Opcionales, una vez como mucho y con el cerrojo de la tubería (no pueden esperar): sin_zonas, cuando ya no queda entrada por
 *   repartir; total, los bytes del flujo, en cuanto se saben y antes de entregar los últimos. */
#ifndef BP_G60_FLUJO_INC
#define BP_G60_FLUJO_INC

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sistema/kripta_x86.h"

#if defined(__aarch64__) && !defined(__AVX2__)
#define G60_NEON 1
#include <arm_neon.h>
#else
#define G60_NEON 0
#endif
/* x86-64: SSE2 siempre; lo demás (SSSE3) solo tras bp_x86_v2(). */
#if defined(__x86_64__)
#define G60_X86 1
#include <immintrin.h>
static const uint64_t g60_ceros[4]; /* fuente de los literales en el bucle Huffman */
#else
#define G60_X86 0
#endif

/* La capa solo existe en Mac arm64 y Linux: siempre hay GCC o clang. */
#define G60_PROB(x) __builtin_expect(!!(x), 1)
#define G60_RARO(x) __builtin_expect(!!(x), 0)

#if KRIPTA_G60_ZONA_KIB < 64 || KRIPTA_G60_ZONA_KIB > 4096
#error "KRIPTA_G60_ZONA_KIB fuera de [64, 4096]"
#endif

enum {
    G60_VENT = 32768,
    G60_LB = 11,
    G60_DB = 10,
    G60_LMASK = (1 << G60_LB) - 1,
    G60_DMASK = (1 << G60_DB) - 1,
    G60_LMAX = (1 << G60_LB) + 288 * 16,
    G60_DMAX = (1 << G60_DB) + 30 * 32,
    G60_ANCHO = 16,         /* símbolos por copia ancha */
    G60_HOLGURA = 512,      /* símbolos de más tras el límite de salida */
    G60_RELLENO = 64,       /* bytes a cero tras la entrada cargada */
    G60_MARGEN = 128 * 1024,/* entrada cargada de más tras el fin de zona */
    G60_PIEZA = 8192,       /* símbolos por pieza al resolver (L1) */
    G60_RANURAS = 64,
    G60_RESERVA = 2,
    G60_MAX_HILOS = 32
};
/* Tope de símbolos por parte. Una parte especulada que lo pasa se abandona (la cubre el
 * cosedor); el cosedor entrega lo suyo en partes de este tamaño, a mitad de bloque si hace falta
 * (flujos con bloques enormes o sin bloques dinámicos que encontrar, p. ej. zlib-ng nivel 1). */
#define G60_SAL_TOPE ((size_t)8 * 1024u * 1024u)

enum { G60_R_ERR = -1, G60_R_FIN = 1, G60_R_LLENO, G60_R_BLOQUE, G60_R_ENT };
enum { G60_F_CAB = 0, G60_F_HUF, G60_F_ALM };

/* Entrada de las tablas de dos niveles (32 bits):
 *   bits 0-4  bits que consume en total (código + extra; 0 en subtablas)
 *   bits 5-8  longitud del código (en una entrada de subtabla: bits de su índice)
 *   bit 9 literal, 10 fin de bloque, 11 subtabla, 12 inválida
 *   bits 16-31 literal, base de longitud o de distancia, o inicio de la subtabla.
 * Entrada de la tabla combinada par (64 bits), mismo índice de 11 bits que la de literales:
 *   bits 0-7 bits que consume en total; bit 8 copia, bit 9 literales;
 *   bits 16-24 longitud de la copia o número de literales (1 o 2);
 *   bits 25-29 bit donde empiezan los extra de la distancia (= bits 0-7 en literales);
 *   bits 32-46 base de la distancia (0 en literales); bits 48-63 los dos literales.
 *   0 = no resuelto: camino general. */
#define G60_E_LIT 0x200u
#define G60_E_FIN 0x400u
#define G60_E_SUB 0x800u
#define G60_E_MAL 0x1000u
#define G60_P_COPIA 0x100u
#define G60_P_LIT 0x200u
#define G60_MASCARA(n) ((((uint64_t)1) << (n)) - 1u)

static const uint16_t g60_lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                       35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t g60_lextra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                       3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t g60_dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                       8193, 12289, 16385, 24577};
static const uint8_t g60_dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                       7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t g60_orden_cl[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

typedef struct g60_inf {
    const uint8_t *buf, *fin; /* entrada cargada [buf, fin) + G60_RELLENO ceros */
    const uint8_t *lim_in;    /* no se empieza un símbolo con in > lim_in */
    const uint8_t *in;
    int64_t pos0;             /* byte del flujo comprimido en buf[0] */
    uint64_t bb;
    int bc;
    int fase, final, saltar, parcial, agotada;
    uint32_t resto;
    uint32_t lit[G60_LMAX];
    uint32_t dis[G60_DMAX];
    uint64_t par[1 << G60_LB];
} g60_inf;

static inline uint64_t g60_carga64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8); /* little-endian (arm64, x86-64) */
    return v;
}

#define G60_RECARGA() \
    do { \
        bb |= g60_carga64(in) << bc; \
        in += (63 - bc) >> 3; \
        bc |= 56; \
    } while (0)

/* Recarga para cabeceras: pasado el relleno da ceros y marca agotada. */
static inline void g60_recargar(g60_inf *z) {
    if (G60_RARO(z->in > z->fin + (G60_RELLENO - 16))) {
        z->bc |= 56;
        z->agotada = 1;
        return;
    }
    z->bb |= g60_carga64(z->in) << z->bc;
    z->in += (63 - z->bc) >> 3;
    z->bc |= 56;
}

static inline unsigned g60_tomar(g60_inf *z, int n) {
    unsigned v = (unsigned)(z->bb & G60_MASCARA(n));
    z->bb >>= n;
    z->bc -= n;
    return v;
}

static inline unsigned g60_invertir(unsigned c, int l) {
    unsigned r = 0;
    for (int i = 0; i < l; i++) r |= ((c >> i) & 1u) << (l - 1 - i);
    return r;
}

/* clase 0 literales/longitudes, 1 distancias, 2 precódigo. */
static inline uint32_t g60_entrada(int clase, int s, int l) {
    if (clase == 0) {
        if (s < 256) return ((uint32_t)s << 16) | G60_E_LIT | ((uint32_t)l << 5) | (uint32_t)l;
        if (s == 256) return G60_E_FIN | ((uint32_t)l << 5) | (uint32_t)l;
        if (s < 286)
            return ((uint32_t)g60_lbase[s - 257] << 16) | ((uint32_t)l << 5) |
                   (uint32_t)(l + g60_lextra[s - 257]);
        return G60_E_MAL;
    }
    if (clase == 1) {
        if (s < 30)
            return ((uint32_t)g60_dbase[s] << 16) | ((uint32_t)l << 5) | (uint32_t)(l + g60_dextra[s]);
        return G60_E_MAL;
    }
    return ((uint32_t)s << 16) | ((uint32_t)l << 5) | (uint32_t)l;
}

/* Tabla canónica del precódigo (códigos leídos desde el bit menos significativo; tab: cap entradas, lens: n
 * longitudes). Devuelve 0 si el código está sobreasignado, si es incompleto o si las subtablas no caben. */
static int g60_tabla(uint32_t *tab, const uint8_t *lens) {
    enum { raiz = 7, cap = 128, n = 19 };
    int cuenta[16] = {0};
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return 0;
        cuenta[lens[i]]++;
    }
    cuenta[0] = 0;
    int sobra = 1, maxl = 0, usados = 0;
    for (int l = 1; l <= 15; l++) {
        sobra = sobra * 2 - cuenta[l];
        if (sobra < 0) return 0;
        if (cuenta[l]) maxl = l;
        usados += cuenta[l];
    }
    if (usados && sobra > 0) return 0;
    const int prim = 1 << raiz;
    for (int i = 0; i < prim; i++) tab[i] = G60_E_MAL;
    if (!usados) return 1;
    unsigned sig[16];
    unsigned codigo = 0;
    for (int l = 1; l <= 15; l++) {
        codigo = (codigo + (unsigned)cuenta[l - 1]) << 1;
        sig[l] = codigo;
    }
    uint16_t rev[320];
    for (int s = 0; s < n; s++) {
        int l = lens[s];
        rev[s] = l ? (uint16_t)g60_invertir(sig[l]++, l) : 0;
    }
    for (int s = 0; s < n; s++) {
        int l = lens[s];
        if (!l || l > raiz) continue;
        uint32_t e = g60_entrada(2, s, l);
        for (int i = rev[s]; i < prim; i += 1 << l) tab[i] = e;
    }
    if (maxl <= raiz) return 1;
    uint8_t sub[1 << G60_LB];
    memset(sub, 0, (size_t)prim);
    for (int s = 0; s < n; s++)
        if (lens[s] > raiz) {
            int p = rev[s] & (prim - 1);
            if (lens[s] - raiz > sub[p]) sub[p] = (uint8_t)(lens[s] - raiz);
        }
    int libre = prim;
    for (int p = 0; p < prim; p++) {
        if (!sub[p]) continue;
        int tam = 1 << sub[p];
        if (libre + tam > cap) return 0;
        tab[p] = G60_E_SUB | ((uint32_t)libre << 16) | ((uint32_t)sub[p] << 5);
        for (int k = 0; k < tam; k++) tab[libre + k] = G60_E_MAL;
        libre += tam;
    }
    for (int s = 0; s < n; s++) {
        int l = lens[s];
        if (l <= raiz) continue;
        int p = rev[s] & (prim - 1);
        uint32_t ini = tab[p] >> 16;
        int sb = (int)((tab[p] >> 5) & 15u);
        uint32_t e = g60_entrada(2, s, l);
        for (int i = rev[s] >> raiz; i < (1 << sb); i += 1 << (l - raiz)) tab[ini + (uint32_t)i] = e;
    }
    return 1;
}

/* Tablas de literales y de distancias. Una imagen gigante trae decenas de miles de cabeceras dinámicas y construir
 * sus tablas pesa en el total:
 *   - los códigos cortos van por longitudes crecientes y la tabla se duplica (memcpy) en lugar de
 *     rellenar cada código a saltos; los bits se invierten con RBIT;
 *   - la tabla par se recorre por primer símbolo (bucles regulares, sin consulta ni saltos por entrada). */
#if defined(__clang__)
#define G63_INVERTIR(c, l) (__builtin_bitreverse32((unsigned)(c)) >> (32 - (l)))
#else
#define G63_INVERTIR(c, l) g60_invertir((c), (l))
#endif

/* Como g60_tabla, para cualquier clase, y deja en rev[] el código invertido de cada símbolo. */
__attribute__((always_inline))
static inline int g63_tabla(uint32_t *tab, int raiz, int cap, const uint8_t *lens, int n, int clase, uint16_t *rev) {
    int cuenta[16] = {0};
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return 0;
        cuenta[lens[i]]++;
    }
    cuenta[0] = 0;
    int sobra = 1, maxl = 0, usados = 0;
    for (int l = 1; l <= 15; l++) {
        sobra = sobra * 2 - cuenta[l];
        if (sobra < 0) return 0;
        if (cuenta[l]) maxl = l;
        usados += cuenta[l];
    }
    if (usados && sobra > 0 && (clase == 2 || maxl > 1)) return 0;
    const int prim = 1 << raiz;
    if (!usados) {
        for (int i = 0; i < prim; i++) tab[i] = G60_E_MAL;
        return 1;
    }
    /* símbolos ordenados por longitud (y por símbolo dentro de cada longitud) */
    int ini_l[17];
    uint16_t orden[320];
    ini_l[1] = 0;
    for (int l = 1; l <= 15; l++) ini_l[l + 1] = ini_l[l] + cuenta[l];
    {
        int pos[16];
        for (int l = 1; l <= 15; l++) pos[l] = ini_l[l];
        for (int s = 0; s < n; s++)
            if (lens[s]) orden[pos[lens[s]]++] = (uint16_t)s;
    }
    /* códigos cortos: tabla de 2^l entradas que se duplica al pasar a l + 1 */
    unsigned codigo = 0;
    int tam = 2;
    tab[0] = tab[1] = G60_E_MAL;
    const int lcorta = maxl < raiz ? maxl : raiz;
    for (int l = 1; l <= lcorta; l++) {
        if (l > 1) {
            memcpy(tab + tam, tab, (size_t)tam * sizeof(uint32_t));
            tam <<= 1;
            codigo <<= 1;
        }
        for (int k = ini_l[l]; k < ini_l[l + 1]; k++, codigo++) {
            const int s = orden[k];
            const unsigned r = G63_INVERTIR(codigo, l);
            rev[s] = (uint16_t)r;
            tab[r] = g60_entrada(clase, s, l);
        }
    }
    while (tam < prim) {
        memcpy(tab + tam, tab, (size_t)tam * sizeof(uint32_t));
        tam <<= 1;
    }
    if (maxl <= raiz) return 1;
    /* códigos largos: como g60_tabla (subtablas reservadas por prefijo creciente) */
    for (int l = raiz + 1; l <= 15; l++) {
        codigo <<= 1;
        for (int k = ini_l[l]; k < ini_l[l + 1]; k++, codigo++) rev[orden[k]] = (uint16_t)G63_INVERTIR(codigo, l);
    }
    uint8_t sub[1 << G60_LB];
    memset(sub, 0, (size_t)prim);
    for (int k = ini_l[raiz + 1]; k < ini_l[16]; k++) {
        const int s = orden[k];
        const int p = rev[s] & (prim - 1);
        if (lens[s] - raiz > sub[p]) sub[p] = (uint8_t)(lens[s] - raiz);
    }
    int libre = prim;
    for (int p = 0; p < prim; p++) {
        if (!sub[p]) continue;
        int t = 1 << sub[p];
        if (libre + t > cap) return 0;
        tab[p] = G60_E_SUB | ((uint32_t)libre << 16) | ((uint32_t)sub[p] << 5);
        for (int k = 0; k < t; k++) tab[libre + k] = G60_E_MAL;
        libre += t;
    }
    for (int k = ini_l[raiz + 1]; k < ini_l[16]; k++) {
        const int s = orden[k], l = lens[s];
        const int p = rev[s] & (prim - 1);
        uint32_t ini = tab[p] >> 16;
        int sb = (int)((tab[p] >> 5) & 15u);
        uint32_t e = g60_entrada(clase, s, l);
        for (int i = rev[s] >> raiz; i < (1 << sb); i += 1 << (l - raiz)) tab[ini + (uint32_t)i] = e;
    }
    return 1;
}

/* La tabla par, recorrida por primer símbolo: el código corto s1 (c1 bits,
 * invertido r1) ocupa los índices i = r1 + (j << c1), y lo que le sigue es lit[j] o dis[j >> extra]. */
static void g63_construir_par(g60_inf *z, const uint8_t *lens, int nlit, const uint16_t *rev) {
    const uint32_t *lit = z->lit, *dis = z->dis;
    uint64_t *par = z->par;
    /* entradas sin código corto (subtablas, inválidas): 0 */
    for (unsigned i = 0; i < (1u << G60_LB); i++)
        if (lit[i] & (G60_E_SUB | G60_E_MAL)) par[i] = 0;
    for (int s = 0; s < nlit; s++) {
        const unsigned c1 = lens[s];
        if (!c1 || c1 > G60_LB) continue;
        const unsigned r1 = rev[s], nj = 1u << (G60_LB - c1);
        const uint32_t e = lit[r1];
        if (e & (G60_E_MAL | G60_E_FIN)) {
            for (unsigned j = 0; j < nj; j++) par[r1 + (j << c1)] = 0;
            continue;
        }
        if (e & G60_E_LIT) {
            const uint64_t v1 = (e >> 16) & 0xFFu;
            const uint64_t uno = G60_P_LIT | c1 | (1ull << 16) | ((uint64_t)c1 << 25) | (v1 << 48);
            for (unsigned j = 0; j < nj; j++) {
                const uint32_t e2 = lit[j];
                const unsigned n2 = c1 + ((e2 >> 5) & 15u);
                const uint64_t dos = G60_P_LIT | n2 | (2ull << 16) | ((uint64_t)n2 << 25) | (v1 << 48) |
                                     ((uint64_t)((e2 >> 16) & 0xFFu) << 56);
                const int cabe2 = (e2 & G60_E_LIT) && !(e2 & (G60_E_SUB | G60_E_MAL)) && n2 <= G60_LB;
                par[r1 + (j << c1)] = cabe2 ? dos : uno;
            }
            continue;
        }
        const unsigned t1 = e & 31u;
        if (t1 > G60_LB) {
            for (unsigned j = 0; j < nj; j++) par[r1 + (j << c1)] = 0;
            continue;
        }
        const unsigned ex = t1 - c1;
        const uint32_t base = e >> 16;
        for (unsigned j = 0; j < nj; j++) {
            const unsigned largo = base + (j & (unsigned)G60_MASCARA(ex));
            const uint32_t d = dis[(j >> ex) & G60_DMASK];
            const unsigned dc = (d >> 5) & 15u, dt = d & 31u;
            const uint64_t copia = G60_P_COPIA | (t1 + dt) | ((uint64_t)largo << 16) | ((uint64_t)(t1 + dc) << 25) |
                                   ((uint64_t)(d >> 16) << 32);
            const int cabe_d = !(d & (G60_E_SUB | G60_E_MAL)) && t1 + dc <= G60_LB;
            par[r1 + (j << c1)] = cabe_d ? copia : 0u;
        }
    }
}

/* Lee la cabecera del bloque siguiente y deja listas las tablas. 0 si no es válida. */
static int g60_cabecera(g60_inf *z) {
    g60_recargar(z);
    z->final = (int)g60_tomar(z, 1);
    unsigned tipo = g60_tomar(z, 2);
    if (tipo == 0) {
        g60_tomar(z, z->bc & 7);
        z->in -= z->bc >> 3;
        z->bb = 0;
        z->bc = 0;
        if (z->fin - z->in < 4) return 0;
        unsigned largo = (unsigned)z->in[0] | ((unsigned)z->in[1] << 8);
        unsigned neg = (unsigned)z->in[2] | ((unsigned)z->in[3] << 8);
        if ((largo ^ neg) != 0xFFFFu) return 0;
        z->in += 4;
        z->resto = largo;
        z->fase = largo ? G60_F_ALM : G60_F_CAB;
        return 1;
    }
    uint8_t lens[288 + 32];
    if (tipo == 1) {
        for (int i = 0; i < 288; i++) lens[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
        for (int i = 0; i < 32; i++) lens[288 + i] = 5;
        uint16_t rv[288 + 32];
        if (!g63_tabla(z->lit, G60_LB, G60_LMAX, lens, 288, 0, rv) ||
            !g63_tabla(z->dis, G60_DB, G60_DMAX, lens + 288, 32, 1, rv + 288))
            return 0;
        g63_construir_par(z, lens, 288, rv);
        z->fase = G60_F_HUF;
        return 1;
    }
    if (tipo != 2) return 0;
    int nlit = (int)g60_tomar(z, 5) + 257;
    int ndis = (int)g60_tomar(z, 5) + 1;
    int npre = (int)g60_tomar(z, 4) + 4;
    if (nlit > 286 || ndis > 30) return 0;
    uint8_t cl[19] = {0};
    for (int i = 0; i < npre; i++) {
        if (z->bc < 3) g60_recargar(z);
        cl[g60_orden_cl[i]] = (uint8_t)g60_tomar(z, 3);
    }
    uint32_t pre[128];
    if (!g60_tabla(pre, cl)) return 0;
    int total = nlit + ndis, i = 0;
    while (i < total) {
        if (z->bc < 16) g60_recargar(z);
        uint32_t e = pre[z->bb & 127u];
        if (e & G60_E_MAL) return 0;
        g60_tomar(z, (int)(e & 31u));
        unsigned s = e >> 16;
        if (s < 16) {
            lens[i++] = (uint8_t)s;
            continue;
        }
        int rep;
        uint8_t v = 0;
        if (s == 16) {
            if (!i) return 0;
            v = lens[i - 1];
            rep = 3 + (int)g60_tomar(z, 2);
        } else if (s == 17) {
            rep = 3 + (int)g60_tomar(z, 3);
        } else {
            rep = 11 + (int)g60_tomar(z, 7);
        }
        if (i + rep > total) return 0;
        while (rep--) lens[i++] = v;
    }
    if (!lens[256]) return 0;
    uint16_t rv[288 + 32];
    if (!g63_tabla(z->lit, G60_LB, G60_LMAX, lens, nlit, 0, rv) ||
        !g63_tabla(z->dis, G60_DB, G60_DMAX, lens + nlit, ndis, 1, rv + nlit))
        return 0;
    if (z->agotada || z->in > z->fin + 8) return 0;
    g63_construir_par(z, lens, nlit, rv);
    z->fase = G60_F_HUF;
    return 1;
}

#if defined(KRIPTA_G63_NUCLEO) && (G60_NEON || G60_X86)
/* Copia solapada a menos de 16 bytes: patrón de 16 bytes por permutación y
 * escrituras a saltos múltiplos de la distancia (en bytes; con símbolos de 16 bits la distancia en
 * bytes es par, así que cada salto cae en frontera de símbolo). */
static const uint8_t g63_salto[16] = {0, 16, 16, 15, 16, 15, 12, 14, 16, 9, 10, 11, 12, 13, 14, 15};
/* g63_perm[d][i] = i % d */
static const uint8_t g63_perm[16][16] = {
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1},
    {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0},
    {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0},
    {0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1},
    {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 1, 2, 3, 4, 5, 6},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4, 5},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 1, 2, 3, 4},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 1, 2},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 1},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0}};
/* 16 bytes por paso desde db bytes atrás: con db >= 16 cada grupo lee solo lo ya escrito. */
static inline void g60_copia_16(uint8_t *q, const uint8_t *fin, size_t db) {
    do {
        uint8_t tmp[16];
        memcpy(tmp, q - db, 16);
        memcpy(q, tmp, 16);
        q += 16;
    } while (q < fin);
}
#if G60_X86
/* El mismo patrón con pshufb (SSSE3; quien llama lo comprueba con bp_x86_v2()). */
__attribute__((target("ssse3"))) static void g63_patron_ssse3(uint8_t *q, const uint8_t *fin, unsigned db) {
    const __m128i pat = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(q - db)),
                                         _mm_loadu_si128((const __m128i *)(const void *)g63_perm[db]));
    const unsigned paso = g63_salto[db];
    do {
        _mm_storeu_si128((__m128i *)(void *)q, pat);
        q += paso;
    } while (q < fin);
}
#endif
#endif

#define G60_SIM uint8_t
#define G60_N(x) x##8
#include "flujos/kripta_deflate_tuberia_nucleo.inc"
#undef G60_SIM
#undef G60_N
#define G60_SIM uint16_t
#define G60_N(x) x##16
#include "flujos/kripta_deflate_tuberia_nucleo.inc"
#undef G60_SIM
#undef G60_N
#include "flujos/kripta_deflate_fichas.inc"
/* Con BMI2, los desplazamientos variables cuestan una instrucción y no tres, como en kripta_inflado.c. */
BP_X86_VERSION(int, g60_nucleo8, (g60_inf *z, uint8_t **pout, uint8_t *lim, const uint8_t *base, uint64_t meta), (z, pout, lim, base, meta))
BP_X86_VERSION(int, g60_nucleo16, (g60_inf *z, uint16_t **pout, uint16_t *lim, const uint16_t *base, uint64_t meta), (z, pout, lim, base, meta))
BP_X86_VERSION(int, g60_leer_fichas, (g60_inf *z, g60_fichas *f, size_t lim), (z, f, lim))

/* Sitúa el lector en un bit del flujo dentro de la entrada cargada (conserva fase y tablas). */
static void g60_situar(g60_inf *z, const uint8_t *buf, size_t n, int64_t pos0, uint64_t bit, int parcial) {
    z->buf = buf;
    z->fin = buf + n;
    z->pos0 = pos0;
    z->parcial = parcial;
    z->lim_in = parcial ? buf + (n > 2048 ? n - 2048 : 0) : buf + n + 8;
    z->in = buf + ((int64_t)(bit >> 3) - pos0);
    z->bb = 0;
    z->bc = 0;
    z->agotada = 0;
    if (z->fase == G60_F_ALM) return; /* dentro de un bloque almacenado la posición es de byte */
    g60_recargar(z);
    g60_tomar(z, (int)(bit & 7u));
}

static inline uint64_t g60_posicion(const g60_inf *z) {
    return (uint64_t)(z->pos0 + (int64_t)(z->in - z->buf)) * 8u - (uint64_t)z->bc;
}

/* ------------------------------------------------------------------ buscador de bloques */

/* Peso de Kraft (1/128) de cuatro longitudes de precódigo de 3 bits en 12 bits. */
static uint16_t g60_kraft4[4096];
static pthread_once_t g60_kraft_una = PTHREAD_ONCE_INIT;
static void g60_kraft_preparar(void) {
    static const uint8_t peso[8] = {0, 64, 32, 16, 8, 4, 2, 1};
    for (unsigned v = 0; v < 4096u; v++)
        g60_kraft4[v] = (uint16_t)(peso[v & 7u] + peso[(v >> 3) & 7u] + peso[(v >> 6) & 7u] + peso[(v >> 9) & 7u]);
}

/* Cabecera dinámica completa y plausible en el bit k de q (q con >= 1100 bytes legibles):
 * precódigo completo, literales completo con fin de bloque, distancias completas o con un
 * solo código (o ninguno). Abandona en cuanto se sobreasigna. */
static int g60_plausible(const uint8_t *q, int k) {
    uint64_t bb = g60_carga64(q) >> k;
    int bc = 64 - k;
    const uint8_t *in = q + 8;
#define G60_PL_RELLENA() \
    do { \
        if (bc < 32) { \
            bb |= (g60_carga64(in) << bc); \
            in += (63 - bc) >> 3; \
            bc |= 56; \
        } \
    } while (0)
    bb >>= 3;
    bc -= 3;
    int nlit = (int)(bb & 31u) + 257, ndis = (int)((bb >> 5) & 31u) + 1, npre = (int)((bb >> 10) & 15u) + 4;
    bb >>= 14;
    bc -= 14;
    if (nlit > 286 || ndis > 30) return 0;
    uint8_t cl[19] = {0};
    for (int i = 0; i < npre; i++) {
        G60_PL_RELLENA();
        cl[g60_orden_cl[i]] = (uint8_t)(bb & 7u);
        bb >>= 3;
        bc -= 3;
    }
    uint32_t pre[128];
    if (!g60_tabla(pre, cl)) return 0;
    uint32_t kraft[2] = {0, 0};
    int total = nlit + ndis, i = 0, previo = 0, ndist = 0, uno = 0;
    while (i < total) {
        G60_PL_RELLENA();
        uint32_t e = pre[bb & 127u];
        if (e & G60_E_MAL) return 0;
        unsigned l = e & 31u, s = e >> 16;
        bb >>= l;
        bc -= (int)l;
        int rep = 1, v;
        if (s < 16) {
            v = (int)s;
        } else if (s == 16) {
            if (!i) return 0;
            v = previo;
            rep = 3 + (int)(bb & 3u);
            bb >>= 2;
            bc -= 2;
        } else if (s == 17) {
            v = 0;
            rep = 3 + (int)(bb & 7u);
            bb >>= 3;
            bc -= 3;
        } else {
            v = 0;
            rep = 11 + (int)(bb & 127u);
            bb >>= 7;
            bc -= 7;
        }
        if (i + rep > total) return 0;
        if (i <= 256 && 256 < i + rep && v == 0) return 0; /* fin de bloque sin código */
        previo = v;
        if (v) {
            for (int j = 0; j < rep; j++, i++) {
                int d = i >= nlit;
                kraft[d] += 32768u >> v;
                if (d) {
                    ndist++;
                    uno = v == 1;
                }
            }
            if (kraft[0] > 32768u || kraft[1] > 32768u) return 0;
        } else {
            i += rep;
        }
    }
#undef G60_PL_RELLENA
    return kraft[0] == 32768u && (kraft[1] == 32768u || ndist == 0 || (ndist == 1 && uno));
}

/* Primer bit en [desde, hasta) con una cabecera dinámica (BFINAL = 0) plausible, o -1.
 * buf contiene los bytes [pos0, ...) del flujo y >= 1100 bytes legibles tras hasta/8. */
static int64_t g60_buscar(const uint8_t *buf, int64_t pos0, int64_t desde, int64_t hasta) {
    for (int64_t byte = desde >> 3; byte * 8 < hasta; byte += 8) {
        const uint8_t *p = buf + (byte - pos0);
        uint64_t x = g60_carga64(p), y = p[8];
        /* bit b: BFINAL = 0 (b), BTYPE = 2 (b+1 = 0, b+2 = 1) */
        uint64_t cand = ~x & ~((x >> 1) | (y << 63)) & ((x >> 2) | (y << 62));
        while (cand) {
            unsigned b = (unsigned)__builtin_ctzll(cand);
            cand &= cand - 1u;
            int64_t bit = byte * 8 + (int64_t)b;
            if (bit < desde || bit >= hasta) continue;
            const uint8_t *q = p + (b >> 3);
            int k = (int)(b & 7u);
            uint64_t w = g60_carga64(q) >> k;
            unsigned hlit = (unsigned)(w >> 3) & 31u, hdist = (unsigned)(w >> 8) & 31u;
            int npre = (int)((w >> 13) & 15u) + 4;
            if (hlit > 29u || hdist > 29u) continue;
            /* longitudes del precódigo desde el bit 17: 18 en una carga, la 19.ª aparte */
            uint64_t v = g60_carga64(q + 2) >> (k + 1);
            int m = npre < 18 ? npre : 18;
            v &= G60_MASCARA(3 * m);
            unsigned suma = (unsigned)g60_kraft4[v & 4095u] + g60_kraft4[(v >> 12) & 4095u] +
                            g60_kraft4[(v >> 24) & 4095u] + g60_kraft4[(v >> 36) & 4095u] +
                            g60_kraft4[(v >> 48) & 4095u];
            if (npre == 19) suma += g60_kraft4[(g60_carga64(q + 8) >> (k + 7)) & 7u];
            if (suma != 128u) continue;
            if (g60_plausible(q, k)) return bit;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ resolución */

static int g60_sin_marcas(const uint16_t *p, size_t n) {
    uint16_t o = 0;
    for (size_t i = 0; i < n; i++) o |= p[i];
    return o < 256u;
}

/* d[i] = tabla[s[i]]: 0..255 identidad, 32768 + k la ventana real. */
static void g60_resolver(const uint16_t *s, const uint8_t *tabla, uint8_t *d, size_t n) {
    size_t k = 0;
#if G60_NEON
    for (; k + 16 <= n; k += 16) {
        uint16x8_t a = vld1q_u16(s + k), b = vld1q_u16(s + k + 8);
        if (vmaxvq_u16(vorrq_u16(a, b)) < 256u) {
            vst1q_u8(d + k, vcombine_u8(vmovn_u16(a), vmovn_u16(b)));
            continue;
        }
        for (size_t j = k; j < k + 16; j++) d[j] = tabla[s[j]];
    }
#endif
    for (; k < n; k++) d[k] = tabla[s[k]];
}

/* Ocho consultas empaquetadas en una palabra. */
static inline void g63_resolver8(const uint16_t *s, const uint8_t *tabla, uint8_t *d) {
    uint64_t x, y;
    memcpy(&x, s, 8);
    memcpy(&y, s + 4, 8);
    const uint64_t v = (uint64_t)tabla[x & 0xFFFFu] | (uint64_t)tabla[(x >> 16) & 0xFFFFu] << 8 |
                       (uint64_t)tabla[(x >> 32) & 0xFFFFu] << 16 | (uint64_t)tabla[x >> 48] << 24 |
                       (uint64_t)tabla[y & 0xFFFFu] << 32 | (uint64_t)tabla[(y >> 16) & 0xFFFFu] << 40 |
                       (uint64_t)tabla[(y >> 32) & 0xFFFFu] << 48 | (uint64_t)tabla[y >> 48] << 56;
    memcpy(d, &v, 8);
}

/* Los mismos bytes que g60_resolver, con ocho consultas empaquetadas en una palabra de 64 bits (idea
 * de resolver() de Quijote 2 v2.0.0, src/inflar.c, MIT, (c) 2026 Damián Verde; reimplementada).
 * Los grupos de 32 símbolos sin marcadores se estrechan directamente. */
static void g63_resolver(const uint16_t *s, const uint8_t *tabla, uint8_t *d, size_t n) {
    size_t k = 0;
#if G60_NEON
    for (; k + 32 <= n; k += 32) {
        const uint16x8_t a = vld1q_u16(s + k), b = vld1q_u16(s + k + 8), c = vld1q_u16(s + k + 16),
                         e = vld1q_u16(s + k + 24);
        if (vmaxvq_u16(vorrq_u16(vorrq_u16(a, b), vorrq_u16(c, e))) < 256u) {
            vst1q_u8(d + k, vcombine_u8(vmovn_u16(a), vmovn_u16(b)));
            vst1q_u8(d + k + 16, vcombine_u8(vmovn_u16(c), vmovn_u16(e)));
            continue;
        }
        for (size_t j = k; j < k + 32; j += 8) g63_resolver8(s + j, tabla, d + j);
    }
#elif G60_X86
    const __m128i alto = _mm_set1_epi16((short)0xFF00);
    for (; k + 32 <= n; k += 32) {
        const __m128i a = _mm_loadu_si128((const __m128i *)(const void *)(s + k)),
                      b = _mm_loadu_si128((const __m128i *)(const void *)(s + k + 8)),
                      c = _mm_loadu_si128((const __m128i *)(const void *)(s + k + 16)),
                      e = _mm_loadu_si128((const __m128i *)(const void *)(s + k + 24));
        const __m128i o = _mm_and_si128(_mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(c, e)), alto);
        if (_mm_movemask_epi8(_mm_cmpeq_epi16(o, _mm_setzero_si128())) == 0xFFFF) {
            _mm_storeu_si128((__m128i *)(void *)(d + k), _mm_packus_epi16(a, b));
            _mm_storeu_si128((__m128i *)(void *)(d + k + 16), _mm_packus_epi16(c, e));
            continue;
        }
        for (size_t j = k; j < k + 32; j += 8) g63_resolver8(s + j, tabla, d + j);
    }
#endif
    for (; k < n; k++) d[k] = tabla[s[k]];
}

/* ------------------------------------------------------------------ tubería */

typedef struct g60_cfg {
    int fd;                /* >= 0: pread; si no, src */
    const uint8_t *src;
    int64_t pos, len;      /* flujo zlib: [pos, pos + len) del fichero o de src */
    int hilos;             /* 2..G60_MAX_HILOS */
    size_t zona;           /* bytes de entrada por zona (0: KRIPTA_G60_ZONA_KIB KiB) */
    size_t zona_ini;       /* zona hasta que la primera aceptada dice la razón del flujo; como mucho zona (0: zona) */
    int fichas;            /* las zonas especuladas, en fichas (kripta_deflate_fichas.inc) y no con marcadores */
    uint64_t parar;        /* parar al coser este número de bytes (0: todo el flujo) */
    int (*mapa8)(void *ctx, int hilo, uint64_t pos, const uint8_t *p, size_t n);
    int (*parte)(void *ctx, int hilo, unsigned k, uint64_t pos, uint8_t *a, size_t na, uint8_t *b, size_t nb);
    uint8_t *(*hueco)(void *ctx, uint64_t pos, size_t *n); /* opcional, con puesto */
    int (*puesto)(void *ctx, uint64_t pos, size_t n);
    void (*fin_parte)(void *ctx, int hilo); /* opcional: tras cada parte, en el mismo hilo */
    void (*sin_zonas)(void *ctx);
    void (*total)(void *ctx, uint64_t n);
    void *ctx;
} g60_cfg;

enum { G60_LIBRE, G60_DECODIFICANDO, G60_DECODIFICADA, G60_COSIDA, G60_MAPEANDO };
#define G60_INI_PEND INT64_MIN
#define G60_INI_NADA ((int64_t)-1)

typedef struct g60_ranura {
    int estado;
    unsigned k;               /* número de zona */
    unsigned orden;           /* número de parte cosida */
    int64_t nominal, fin_zona;/* bytes del flujo comprimido */
    _Atomic int64_t ini;      /* bit de comienzo: G60_INI_PEND, G60_INI_NADA o la posición */
    uint8_t *ent;
    size_t ent_n;
    int64_t ent_pos;
    g60_inf *z;
    uint16_t *b16;            /* G60_VENT marcadores + salida de 16 bits */
    size_t cap16;
    uint8_t *b8;              /* G60_VENT de historia + salida de 8 bits */
    size_t cap8;
    uint8_t *tabla;           /* 65536 entradas para resolver */
    g60_fichas f;             /* con cfg->fichas, en lugar de b16 y tabla; el cosedor las aplica en b8 */
    size_t n16, n8;
    int cambio;               /* pasó a 8 bits: b8[0, G60_VENT) son los últimos bytes de 16 bits */
    int r;
    uint64_t fin;             /* bit donde terminó */
    uint64_t pos;             /* posición de su salida en el flujo decodificado */
} g60_ranura;

typedef struct g60_tub {
    const g60_cfg *cfg;
    int hilos, especular, nran;
    size_t zona, zona_base, cap_ent;
    pthread_mutex_t m;
    pthread_cond_t c;
    g60_ranura ran[G60_RANURAS];
    int libres[G60_RANURAS], nlibres;
    int plan[G60_RANURAS];
    unsigned plan_ini, plan_fin;
    int64_t plan_pos;
    int cosidas[G60_RANURAS];
    unsigned seq_mapa, seq_fin;
    int cosiendo, coser_pend;
    unsigned fallidas, aceptadas; /* zonas especuladas */
    g60_inf *zs;              /* estado del cosedor (siempre en frontera de bloque) */
    uint8_t vent[G60_VENT];   /* ventana real: los hist últimos bytes válidos al final */
    size_t hist;
    uint64_t bits, salida;
    int fin_flujo;
    int repartida;            /* ya se ha llamado a sin_zonas */
    int activos, error, fin;
    uint8_t *pieza[G60_MAX_HILOS];
} g60_tub;

typedef struct g60_hilo_arg {
    g60_tub *t;
    int hilo;
} g60_hilo_arg;

static int g60_leer(const g60_tub *t, uint8_t *dst, int64_t pos, size_t n) {
    const g60_cfg *cfg = t->cfg;
    if (cfg->fd < 0) {
        memcpy(dst, cfg->src + cfg->pos + pos, n);
        return 1;
    }
    int64_t r = G60_PREAD(cfg->fd, dst, n, (uint64_t)(cfg->pos + pos));
    return r == (int64_t)n;
}

/* Carga [desde, hasta) del flujo comprimido en la ranura (hasta se recorta al final). */
static int g60_cargar(const g60_tub *t, g60_ranura *r, int64_t desde, int64_t hasta) {
    int64_t len = t->cfg->len;
    if (hasta > len || len - hasta < 4096) hasta = len;
    if (hasta < desde) hasta = desde;
    if ((size_t)(hasta - desde) > t->cap_ent) hasta = desde + (int64_t)t->cap_ent;
    if (!r->ent) {
        r->ent = (uint8_t *)malloc(t->cap_ent + G60_RELLENO);
        if (!r->ent) return 0;
    }
    r->ent_pos = desde;
    r->ent_n = (size_t)(hasta - desde);
    int ok = g60_leer(t, r->ent, desde, r->ent_n);
    memset(r->ent + r->ent_n, 0, G60_RELLENO);
    return ok;
}

/* R_ENT: vuelve a cargar la entrada desde la posición actual del lector (frontera de símbolo). */
static int g60_deslizar(const g60_tub *t, g60_ranura *r, g60_inf *z) {
    uint64_t bit = g60_posicion(z);
    int64_t desde = (int64_t)(bit >> 3);
    if (r->ent_pos + (int64_t)r->ent_n >= t->cfg->len) return 0;
    if (!g60_cargar(t, r, desde, desde + (int64_t)t->cap_ent)) return 0;
    if (r->ent_n < 16) return 0;
    g60_situar(z, r->ent, r->ent_n, r->ent_pos, bit, r->ent_pos + (int64_t)r->ent_n < t->cfg->len);
    return 1;
}

static int g60_crecer16(g60_ranura *r, size_t need) {
    if (need <= r->cap16) return 1;
    size_t cap = r->cap16 ? r->cap16 : need;
    while (cap < need) cap += cap / 2;
    uint16_t *nb = (uint16_t *)realloc(r->b16, (G60_VENT + cap + G60_HOLGURA) * sizeof(uint16_t));
    if (!nb) return 0;
    r->b16 = nb;
    r->cap16 = cap;
    return 1;
}

static int g60_crecer8(g60_ranura *r, size_t need) {
    if (need <= r->cap8) return 1;
    size_t cap = r->cap8 ? r->cap8 : need;
    while (cap < need) cap += cap / 2;
    uint8_t *nb = (uint8_t *)realloc(r->b8, G60_VENT + cap + G60_HOLGURA);
    if (!nb) return 0;
    r->b8 = nb;
    r->cap8 = cap;
    return 1;
}

static int g60_crecer_fichas(g60_fichas *f, size_t cap) {
    uint32_t *t = (uint32_t *)realloc(f->t, cap * sizeof(*t));
    if (t) f->t = t;
    uint8_t *l = (uint8_t *)realloc(f->l, cap + G60_RELLENO);
    if (l) f->l = l;
    if (!t || !l) return 0;
    f->cap = cap;
    return 1;
}

static void g60_fichas_liberar(g60_fichas *f) {
    free(f->t);
    free(f->l);
    *f = (g60_fichas){0};
}

/* Memoria. Todo escala con zona_base (KRIPTA_G60_ZONA_KIB, o cfg->zona). Por ranura, con zona_base = 1 MiB y
 * G60_RETENER = 4:
 *   ent   zona_base + G60_MARGEN + G60_RELLENO            ~1,13 MiB, siempre (g60_cargar);
 *   b8    cosedor: 3 * zona_base + VENT + HOLGURA        ~3,03 MiB de entrada (g60_memoria);
 *         especulada: lo mismo al pasar a 8 bits; crece x1,5 y g60_recortar solo lo devuelve
 *         por encima de 4 * zona_base, así que retiene hasta ~4 MiB;
 *   b16   zona_base / 2 símbolos de 2 bytes + VENT         ~1,06 MiB de entrada; retiene hasta
 *         4 * zona_base símbolos = ~8 MiB;
 *   tabla 64 KiB y g60_inf ~43 KiB (solo especuladas);
 *   f     con cfg->fichas, en lugar de b16 y tabla: zona_base / 4 fichas de 4 bytes y otros tantos literales, ~1,25 MiB de
 *         entrada; retiene hasta G60_RETENER veces más.
 * Peor retenido por ranura ~13 MiB, con 2 * hilos + 4 ranuras (28 con 12 hilos: cota ~370 MiB).
 * Con entrada hostil cada parte está acotada por G60_SAL_TOPE (8 Mi símbolos, ~24 MiB por ranura
 * activa). Para bajarlo: desacoplar de zona_base la preasignación y el umbral de g60_recortar. */
static int g60_memoria(const g60_tub *t, g60_ranura *r, int especulada) {
    /* Capacidades iniciales: crecen bajo demanda (x1,5) y g60_recortar suelta los búferes que crecen de más. b16
     * solo guarda lo decodificado antes de pasar a 8 bits; en una zona especulada b8 se reserva al pasar. */
    if (!especulada) return g60_crecer8(r, 3 * t->zona_base);
    if (!r->z && !(r->z = (g60_inf *)malloc(sizeof(g60_inf)))) return 0;
    if (t->cfg->fichas) return r->f.cap || g60_crecer_fichas(&r->f, t->zona_base / 4 + 1024u);
    if (!r->b16) {
        if (!g60_crecer16(r, t->zona_base / 2)) return 0;
        for (unsigned k = 0; k < G60_VENT; k++) r->b16[k] = (uint16_t)(0x8000u + k);
    }
    if (!r->tabla) {
        if (!(r->tabla = (uint8_t *)calloc(65536, 1))) return 0;
        for (unsigned k = 0; k < 256; k++) r->tabla[k] = (uint8_t)k;
    }
    return 1;
}

static g60_ranura *g60_zona_del_plan(g60_tub *t, unsigned k) {
    pthread_mutex_lock(&t->m);
    g60_ranura *r = (k - t->plan_ini < t->plan_fin - t->plan_ini) ? t->ran + t->plan[k % G60_RANURAS] : NULL;
    pthread_mutex_unlock(&t->m);
    return r;
}

/* En paralelo: decodifica a ciegas una zona desde su primer bloque dinámico hasta la frontera
 * de bloque donde empieza la siguiente (o la primera >= fin de zona). */
static void g60_decodificar(g60_tub *t, g60_ranura *r) {
    r->n16 = r->n8 = 0;
    r->cambio = 0;
    r->r = G60_R_ERR;
    r->fin = 0;
    if (!g60_memoria(t, r, 1) || !g60_cargar(t, r, r->nominal, r->fin_zona + G60_MARGEN)) {
        atomic_store(&r->ini, G60_INI_NADA);
        return;
    }
    const int64_t hasta = r->fin_zona < r->ent_pos + (int64_t)r->ent_n - 1100 ? r->fin_zona
                                                                          : r->ent_pos + (int64_t)r->ent_n - 1100;
    int64_t desde_bit = r->nominal * 8;
    int64_t ini = hasta > r->nominal ? g60_buscar(r->ent, r->ent_pos, desde_bit, hasta * 8) : -1;
    atomic_store(&r->ini, ini < 0 ? G60_INI_NADA : ini);
    for (int intento = 0; ini >= 0; intento++) {
        g60_inf *z = r->z;
        memset(z, 0, offsetof(g60_inf, lit));
        z->saltar = 1;
        if (r->ent_pos != r->nominal && !g60_cargar(t, r, r->nominal, r->fin_zona + G60_MARGEN)) break;
        g60_situar(z, r->ent, r->ent_n, r->ent_pos, (uint64_t)ini, r->ent_pos + (int64_t)r->ent_n < t->cfg->len);
        uint64_t meta = (uint64_t)r->fin_zona * 8u;
        unsigned sig = r->k + 1;
        size_t o16 = 0, o8 = 0; /* símbolos escritos en cada modo */
        r->n16 = r->n8 = 0;
        r->cambio = 0;
        r->f.nt = r->f.nl = r->f.sueltos = r->f.sal = 0;
        int res, abandono = 0;
        for (;;) {
            if (t->cfg->fichas) {
                res = BP_X86_FN(g60_leer_fichas)(z, &r->f, G60_SAL_TOPE);
                o8 = r->f.sal;
            } else if (r->cambio) {
                uint8_t *o = r->b8 + G60_VENT + o8;
                res = BP_X86_FN(g60_nucleo8)(z, &o, r->b8 + G60_VENT + r->cap8, r->b8, meta);
                o8 = (size_t)(o - (r->b8 + G60_VENT));
            } else {
                uint16_t *o = r->b16 + G60_VENT + o16;
                res = BP_X86_FN(g60_nucleo16)(z, &o, r->b16 + G60_VENT + r->cap16, r->b16, 0);
                o16 = (size_t)(o - (r->b16 + G60_VENT));
            }
            if (res == G60_R_LLENO) {
                if (o16 + o8 >= G60_SAL_TOPE) {
                    res = G60_R_ERR;
                    abandono = 1;
                    break;
                }
                int ok = t->cfg->fichas ? g60_crecer_fichas(&r->f, r->f.cap + r->f.cap / 2)
                         : r->cambio    ? g60_crecer8(r, r->cap8 + r->cap8 / 2)
                                        : g60_crecer16(r, r->cap16 + r->cap16 / 2);
                if (!ok) {
                    res = G60_R_ERR;
                    break;
                }
                continue;
            }
            if (res == G60_R_ENT) {
                if (g60_deslizar(t, r, z)) continue;
                res = G60_R_ERR;
                break;
            }
            if (res != G60_R_BLOQUE) break;
            uint64_t pos = g60_posicion(z);
            if (pos >= meta) {
                /* ¿Empieza aquí la zona siguiente? Si su comienzo está más allá, seguir hasta él. */
                int mas = 0;
                for (; meta != 0;) {
                    g60_ranura *s = g60_zona_del_plan(t, sig);
                    int64_t suyo = s ? atomic_load(&s->ini) : G60_INI_PEND;
                    if (suyo == G60_INI_PEND) break;
                    if (suyo >= 0) {
                        if ((uint64_t)suyo > pos) {
                            meta = (uint64_t)suyo;
                            mas = 1;
                        }
                        break;
                    }
                    sig++;
                    if (pos < (uint64_t)s->fin_zona * 8u) {
                        meta = (uint64_t)s->fin_zona * 8u;
                        mas = 1;
                        break;
                    }
                }
                if (!mas) break;
            }
            if (!r->cambio && o16 >= G60_VENT && g60_sin_marcas(r->b16 + o16, G60_VENT)) {
                /* La ventana propia ya no tiene marcadores: seguir en bytes. */
                if (!g60_crecer8(r, 3 * t->zona_base)) {
                    res = G60_R_ERR;
                    break;
                }
                const uint16_t *w = r->b16 + o16;
                for (unsigned k = 0; k < G60_VENT; k++) r->b8[k] = (uint8_t)w[k];
                r->cambio = 1;
            }
        }
        /* Pasado el final del flujo solo hay relleno de ceros: la parte no vale. */
        if (G60_RARO(g60_posicion(z) > (uint64_t)t->cfg->len * 8u)) res = G60_R_ERR;
        g60_fichas_soltar(&r->f);
        r->n16 = o16;
        r->n8 = o8;
        r->r = res;
        r->fin = g60_posicion(z);
        if (abandono) {
            /* La parte se abandona: se devuelven sus búferes crecidos (vuelven a su tamaño
             * inicial la próxima vez) para no retener G60_SAL_TOPE símbolos por ranura. */
            free(r->b16);
            r->b16 = NULL;
            r->cap16 = 0;
            free(r->b8);
            r->b8 = NULL;
            r->cap8 = 0;
            g60_fichas_liberar(&r->f);
            r->n16 = r->n8 = 0;
            r->cambio = 0;
        }
        if (res != G60_R_ERR || intento >= 4 || abandono) break;
        /* Comienzo en falso: buscar el siguiente candidato de la zona. */
        if (r->ent_pos != r->nominal && !g60_cargar(t, r, r->nominal, r->fin_zona + G60_MARGEN)) break;
        int64_t h2 = r->fin_zona < r->ent_pos + (int64_t)r->ent_n - 1100 ? r->fin_zona
                                                                     : r->ent_pos + (int64_t)r->ent_n - 1100;
        ini = (ini + 1) / 8 < h2 ? g60_buscar(r->ent, r->ent_pos, ini + 1, h2 * 8) : -1;
        r->n16 = r->n8 = 0;
        r->cambio = 0;
        r->r = G60_R_ERR;
        atomic_store(&r->ini, ini < 0 ? G60_INI_NADA : ini);
    }
}

/* Últimos G60_VENT bytes tras añadir n bytes. */
static void g60_avanzar_ventana(g60_tub *t, const uint8_t *nuevos, size_t n) {
    if (n >= G60_VENT) {
        memcpy(t->vent, nuevos + n - G60_VENT, G60_VENT);
    } else if (n) {
        memmove(t->vent, t->vent + n, G60_VENT - n);
        memcpy(t->vent + G60_VENT - n, nuevos, n);
    }
    t->hist = t->hist + n < G60_VENT ? t->hist + n : G60_VENT;
}

/* El cosedor acepta una zona que empieza donde él está: le da la ventana real y toma la nueva. */
static int g60_aceptar(g60_tub *t, g60_ranura *r) {
    if (t->cfg->fichas) {
        const size_t base = 3 * t->zona_base; /* como en g60_memoria: la ranura sirve para otras partes sin crecer */
        if (!g60_crecer8(r, r->n8 > base ? r->n8 : base)) return 0;
        memcpy(r->b8, t->vent, G60_VENT);
        g60_aplicar_fichas(&r->f, r->b8 + G60_VENT);
        g60_avanzar_ventana(t, r->b8 + G60_VENT, r->n8);
        t->bits = r->fin;
        return 1;
    }
    memcpy(r->tabla + 32768, t->vent, G60_VENT); /* lo no válido de vent está a cero */
    if (r->cambio) {
        /* b8[n8, n8 + VENT) son los últimos G60_VENT bytes de la parte */
        memcpy(t->vent, r->b8 + r->n8, G60_VENT);
        t->hist = G60_VENT;
    } else {
        size_t m = r->n16 < G60_VENT ? r->n16 : G60_VENT;
        uint8_t tmp[G60_VENT];
        g60_resolver(r->b16 + G60_VENT + r->n16 - m, r->tabla, tmp, m);
        g60_avanzar_ventana(t, tmp, m);
    }
    t->bits = r->fin;
    return 1;
}

/* El cosedor decodifica él mismo, con la ventana real, hasta la primera frontera >= meta o
 * hasta G60_SAL_TOPE símbolos (entonces se detiene en una frontera de símbolo, a mitad de
 * bloque, y la siguiente llamada sigue desde ahí con el mismo estado t->zs). */
static int g60_seguir(g60_tub *t, g60_ranura *s, uint64_t meta) {
    if (!g60_memoria(t, s, 0)) return 0;
    s->n16 = s->n8 = 0;
    s->cambio = 0;
    int64_t desde = (int64_t)(t->bits >> 3);
    if (!g60_cargar(t, s, desde, desde + (int64_t)t->cap_ent)) return 0;
    memcpy(s->b8, t->vent, G60_VENT);
    g60_inf *z = t->zs;
    z->saltar = z->fase == G60_F_CAB; /* no parar en la frontera de partida */
    g60_situar(z, s->ent, s->ent_n, s->ent_pos, t->bits, s->ent_pos + (int64_t)s->ent_n < t->cfg->len);
    size_t o8 = 0;
    uint64_t antes = t->bits;
    int res;
    for (;;) {
        uint8_t *o = s->b8 + G60_VENT + o8;
        res = BP_X86_FN(g60_nucleo8)(z, &o, s->b8 + G60_VENT + s->cap8, s->b8 + G60_VENT - t->hist, meta);
        o8 = (size_t)(o - (s->b8 + G60_VENT));
        if (res == G60_R_LLENO) {
            if (o8 >= G60_SAL_TOPE) break; /* entrega a mitad de bloque */
            if (!g60_crecer8(s, s->cap8 + s->cap8 / 2)) {
                res = G60_R_ERR;
                break;
            }
            continue;
        }
        if (res == G60_R_ENT) {
            if (g60_deslizar(t, s, z)) continue;
            res = G60_R_ERR;
        }
        break;
    }
    /* Si el lector ha pasado de los 8 * len bits del flujo, lo decodificado incluye símbolos del
     * relleno de ceros: error (truncado, como en zlib) y no se entrega nada de la parte. */
    if (G60_RARO(g60_posicion(z) > (uint64_t)t->cfg->len * 8u)) {
        res = G60_R_ERR;
        o8 = 0;
    }
    s->n8 = o8;
    s->r = res;
    t->bits = g60_posicion(z);
    g60_avanzar_ventana(t, s->b8 + G60_VENT, o8);
    if (res == G60_R_ERR) return 0;
    return o8 || t->bits != antes || res == G60_R_FIN;
}

static void g60_soltar(g60_tub *t, g60_ranura *r) {
    r->estado = G60_LIBRE;
    t->libres[t->nlibres++] = (int)(r - t->ran);
    t->coser_pend = 1;
}

static void g60_entregar(g60_tub *t, g60_ranura *r) {
    size_t n = r->n16 + r->n8;
    if (!n) {
        g60_soltar(t, r);
        return;
    }
    r->pos = t->salida;
    t->salida += n;
    r->estado = G60_COSIDA;
    r->orden = t->seq_fin;
    t->cosidas[t->seq_fin++ % G60_RANURAS] = (int)(r - t->ran);
    pthread_cond_broadcast(&t->c); /* despierta a quien vaya a mapearla */
    if (t->cfg->parar && t->salida >= t->cfg->parar) t->fin_flujo = 1; /* parada limpia */
}

/* En serie (con el cerrojo): avanza el flujo todo lo que se pueda. */
static void g60_coser(g60_tub *t) {
    while (!t->fin_flujo && !t->error) {
        g60_ranura *c = t->plan_ini != t->plan_fin ? t->ran + t->plan[t->plan_ini % G60_RANURAS] : NULL;
        uint64_t meta = UINT64_MAX;
        if (c) {
            int64_t ini = atomic_load(&c->ini);
            if (c->estado == G60_DECODIFICADA) {
                if (ini < 0 || (uint64_t)ini < t->bits || c->r == G60_R_ERR) {
                    t->plan_ini++;
                    /* Sin ninguna zona aceptada tras 4*hilos intentos (flujo sin bloques
                     * dinámicos localizables): se deja de especular y sigue el cosedor solo. */
                    if (++t->fallidas >= 4u * (unsigned)t->hilos && t->aceptadas == 0) t->especular = 0;
                    g60_soltar(t, c);
                    continue;
                }
                /* Solo en frontera de bloque: a mitad de bloque, un candidato falso en el mismo
                 * bit no debe tomarse por cabecera.
                 * Con menos de G60_VENT bytes de historia, los marcadores anteriores al comienzo
                 * del flujo se resolverían con ceros; entonces cose el cosedor, que
                 * comprueba dist > out - base como zlib. */
                if ((uint64_t)ini == t->bits && t->zs->fase == G60_F_CAB && t->hist == G60_VENT) {
                    t->plan_ini++;
                    pthread_mutex_unlock(&t->m);
                    const int hecho = g60_aceptar(t, c);
                    pthread_mutex_lock(&t->m);
                    if (!hecho) {
                        g60_soltar(t, c);
                        t->error = 1;
                        return;
                    }
                    if (c->r == G60_R_FIN) t->fin_flujo = 1; /* con el cerrojo: lo leen los demás hilos */
                    t->aceptadas++;
                    /* Zonas más cortas si el flujo comprime mucho (memoria por parte). */
                    double ent = (double)(c->fin / 8u) - (double)((uint64_t)ini / 8u);
                    double sal = (double)(c->n16 + c->n8);
                    if (ent > 4096.0 && sal > 0.0) {
                        double z = (double)(2u * 1024u * 1024u) / (sal / ent);
                        if (z > (double)t->zona_base) z = (double)t->zona_base;
                        if (z < 16384.0) z = 16384.0;
                        t->zona = (size_t)z;
                    }
                    g60_entregar(t, c);
                    continue;
                }
                meta = (uint64_t)ini;
            } else {
                if (ini == G60_INI_NADA) return; /* acabará enseguida */
                meta = ini == G60_INI_PEND ? (uint64_t)c->nominal * 8u : (uint64_t)ini;
                if (t->bits >= meta) return;     /* esperar a que termine */
            }
        } else if (t->especular && t->plan_pos + 2048 < t->cfg->len) {
            return; /* enseguida habrá una zona repartida */
        }
        if (!t->nlibres) return;
        g60_ranura *s = t->ran + t->libres[--t->nlibres];
        s->estado = G60_DECODIFICANDO;
        pthread_mutex_unlock(&t->m);
        int ok = g60_seguir(t, s, meta);
        pthread_mutex_lock(&t->m);
        if (ok && s->r == G60_R_FIN) t->fin_flujo = 1;
        g60_entregar(t, s);
        if (!ok) t->error = 1;
    }
}

/* En paralelo: entrega una parte cosida. */
static int g60_mapear_parte(g60_tub *t, g60_ranura *r, int hilo) {
    const g60_cfg *cfg = t->cfg;
    size_t n16 = r->n16;
    if (cfg->parte) {
        uint8_t *a = NULL, *b = NULL;
        const size_t na = r->cambio ? n16 - G60_VENT : n16, nb = r->n8 + (r->cambio ? G60_VENT : 0);
        if (na) {
            /* En su sitio: el símbolo i ocupa los bytes 2i y 2i + 1 y su byte va al i, ya leído. */
            a = (uint8_t *)(r->b16 + G60_VENT);
            g63_resolver(r->b16 + G60_VENT, r->tabla, a, na);
        }
        if (nb) b = r->cambio ? r->b8 : r->b8 + G60_VENT;
        return cfg->parte(cfg->ctx, hilo, r->orden, r->pos, a, na, b, nb);
    }
    if (n16) {
        /* Los últimos G60_VENT símbolos de 16 bits ya están en b8[0, VENT) si hubo cambio. */
        size_t hasta = r->cambio ? n16 - G60_VENT : n16;
        for (size_t k = 0, m; k < hasta; k += m) {
            m = hasta - k;
            if (cfg->hueco) {
                uint8_t *d = cfg->hueco(cfg->ctx, r->pos + k, &m);
                if (!d) return -1;
                g63_resolver(r->b16 + G60_VENT + k, r->tabla, d, m);
                if (cfg->puesto(cfg->ctx, r->pos + k, m)) return -1;
                continue;
            }
            if (m > G60_PIEZA) m = G60_PIEZA;
            g63_resolver(r->b16 + G60_VENT + k, r->tabla, t->pieza[hilo], m);
            if (cfg->mapa8(cfg->ctx, hilo, r->pos + k, t->pieza[hilo], m)) return -1;
        }
        if (r->cambio && cfg->mapa8(cfg->ctx, hilo, r->pos + hasta, r->b8, G60_VENT + r->n8)) return -1;
        return 0;
    }
    if (r->n8 && cfg->mapa8(cfg->ctx, hilo, r->pos, r->b8 + G60_VENT, r->n8)) return -1;
    return 0;
}
static int g60_mapear(g60_tub *t, g60_ranura *r, int hilo) {
    int e = g60_mapear_parte(t, r, hilo);
    if (t->cfg->fin_parte) t->cfg->fin_parte(t->cfg->ctx, hilo);
    return e;
}

/* Zonas base que puede retener cada búfer de una ranura. kripta_contenido_tuberia.inc pide más: con contenido de razón
 * ~4 las partes de la primera tanda de zonas pasan de 4 * zona_base y cada una volvería a pedir su memoria. */
#if defined(AO_G60_RETENER)
#define G60_RETENER ((size_t)AO_G60_RETENER)
#else
#define G60_RETENER ((size_t)4)
#endif

/* Tras entregar una parte: una ranura que creció mucho (parte del cosedor de hasta
 * G60_SAL_TOPE símbolos, flujo muy comprimible) vuelve a su tamaño inicial, para que las ranuras
 * que se van turnando no retengan cada una su máximo. */
static void g60_recortar(const g60_tub *t, g60_ranura *r) {
    if (r->cap8 > G60_RETENER * t->zona_base) {
        free(r->b8);
        r->b8 = NULL;
        r->cap8 = 0;
    }
    if (r->cap16 > G60_RETENER * t->zona_base) {
        free(r->b16);
        r->b16 = NULL;
        r->cap16 = 0;
    }
    if (r->f.cap > G60_RETENER * (t->zona_base / 4 + 1024u)) g60_fichas_liberar(&r->f);
}

#if G60_X86
/* Arranque: la zona k del plan (k = 0 es la cabeza, que cose el cosedor) mide (k + 1) / (2 * hilos) de la zona
 * base, con 64 KiB como mínimo, hasta alcanzarla (o la zona ya ajustada a la razón del flujo). La cabeza sale así
 * pronto y en partes cortas que se entregan en paralelo, y no en partes de una zona base entera que un solo hilo
 * entrega en serie mientras el consumidor espera en orden. */
static int64_t g60_zona_plan(const g60_tub *t, unsigned k) {
    size_t z = t->zona_base / (2u * (size_t)t->hilos) * ((size_t)k + 1u);
    if (z < 65536u) z = 65536u;
    return (int64_t)(z < t->zona ? z : t->zona);
}
#endif

/* Dónde acaba la zona que empieza en pos, de z bytes. Las últimas son cada vez más cortas, un hilo-ésimo de lo que queda con
 * 128 KiB como mínimo: así todos los hilos acaban a la vez, y no esperan a la de uno lento. */
static int64_t g60_fin_zona(const g60_tub *t, int64_t pos, int64_t z) {
    const int64_t queda = t->cfg->len - pos, parte = queda / t->hilos;
    if (parte < z) z = parte > 128 * 1024 ? parte : z < 128 * 1024 ? z : 128 * 1024;
    return z < queda ? pos + z : t->cfg->len;
}

/* Con el cerrojo. */
static void g60_ver_zonas(g60_tub *t) {
    if (t->repartida || (t->especular && !t->fin_flujo && t->plan_pos + 2048 < t->cfg->len)) return;
    t->repartida = 1;
    if (t->cfg->sin_zonas) t->cfg->sin_zonas(t->cfg->ctx);
}

static void g60_trabajar(g60_tub *t, int hilo) {
    const g60_cfg *cfg = t->cfg;
    pthread_mutex_lock(&t->m);
    for (;;) {
        g60_ver_zonas(t);
        if (t->fin) break;
        if (!t->error) {
            if (!t->cosiendo && t->coser_pend && !t->fin_flujo) {
                t->coser_pend = 0;
                t->cosiendo = 1;
                t->activos++;
                g60_coser(t);
                if (t->fin_flujo && !t->error && cfg->total) cfg->total(cfg->ctx, t->salida);
                t->activos--;
                t->cosiendo = 0;
                pthread_cond_broadcast(&t->c);
                continue;
            }
            if (t->seq_mapa != t->seq_fin) {
                g60_ranura *r = t->ran + t->cosidas[t->seq_mapa++ % G60_RANURAS];
                r->estado = G60_MAPEANDO;
                t->activos++;
                pthread_mutex_unlock(&t->m);
                int e = g60_mapear(t, r, hilo);
                g60_recortar(t, r);
                pthread_mutex_lock(&t->m);
                t->activos--;
                if (e) t->error = 1;
                g60_soltar(t, r);
                pthread_cond_broadcast(&t->c);
                continue;
            }
            if (t->especular && !t->fin_flujo && t->plan_pos + 2048 < cfg->len && t->nlibres > G60_RESERVA &&
                t->plan_fin - t->plan_ini < (unsigned)(t->nran - G60_RESERVA)) {
                g60_ranura *r = t->ran + t->libres[--t->nlibres];
                r->estado = G60_DECODIFICANDO;
                r->k = t->plan_fin;
                r->nominal = t->plan_pos;
#if G60_X86
                r->fin_zona = g60_fin_zona(t, t->plan_pos, g60_zona_plan(t, r->k + 1u));
#else
                r->fin_zona = g60_fin_zona(t, t->plan_pos, (int64_t)t->zona);
#endif
                if (cfg->len - r->fin_zona < 4096) r->fin_zona = cfg->len;
                t->plan_pos = r->fin_zona;
                g60_ver_zonas(t);
                atomic_store(&r->ini, G60_INI_PEND);
                t->plan[t->plan_fin++ % G60_RANURAS] = (int)(r - t->ran);
                t->coser_pend = 1;
                t->activos++;
                pthread_cond_broadcast(&t->c);
                pthread_mutex_unlock(&t->m);
                g60_decodificar(t, r);
                pthread_mutex_lock(&t->m);
                t->activos--;
                r->estado = G60_DECODIFICADA;
                t->coser_pend = 1;
                pthread_cond_broadcast(&t->c);
                continue;
            }
        }
        if (!t->activos && (t->error || (t->fin_flujo && t->seq_mapa == t->seq_fin))) {
            t->fin = 1;
            pthread_cond_broadcast(&t->c);
            break;
        }
        pthread_cond_wait(&t->c, &t->m);
    }
    pthread_mutex_unlock(&t->m);
}

static void *g60_hilo_main(void *p) {
    g60_hilo_arg *a = (g60_hilo_arg *)p;
    g60_trabajar(a->t, a->hilo);
    return NULL;
}

static int g60_flujo(const g60_cfg *cfg, uint64_t *total_out) {
    if (total_out) *total_out = 0;
    if (!cfg || (!cfg->mapa8 && !cfg->parte) || cfg->len < 6 || cfg->hilos < 2) return 1;
    if (cfg->fd < 0 && !cfg->src) return 1;
    uint8_t cab[2];
    if (cfg->fd < 0) {
        cab[0] = cfg->src[cfg->pos];
        cab[1] = cfg->src[cfg->pos + 1];
    } else if (G60_PREAD(cfg->fd, cab, 2, (uint64_t)cfg->pos) != 2) {
        return 1;
    }
    if ((cab[0] & 0x0Fu) != 8u || (cab[0] >> 4) > 7u || (((unsigned)cab[0] << 8) | cab[1]) % 31u != 0u ||
        (cab[1] & 0x20u))
        return 1;
    pthread_once(&g60_kraft_una, g60_kraft_preparar);

    g60_tub *t = (g60_tub *)calloc(1, sizeof(g60_tub));
    if (!t) return -1;
    t->cfg = cfg;
    t->hilos = cfg->hilos < G60_MAX_HILOS ? cfg->hilos : G60_MAX_HILOS;
    if (t->hilos > (G60_RANURAS - 2 * G60_RESERVA) / 2) t->hilos = (G60_RANURAS - 2 * G60_RESERVA) / 2;
    t->zona = t->zona_base = cfg->zona ? cfg->zona : (size_t)KRIPTA_G60_ZONA_KIB * 1024u;
    if (cfg->zona_ini) t->zona = cfg->zona_ini;
    t->especular = (int64_t)t->zona * 2 <= cfg->len;
    t->cap_ent = t->zona_base + G60_MARGEN;
    t->nran = 2 * t->hilos + 2 * G60_RESERVA;
    for (int i = t->nran - 1; i >= 0; i--) t->libres[t->nlibres++] = i;
    t->bits = 16;
#if G60_X86
    t->plan_pos = 2 + g60_zona_plan(t, 0);
#else
    t->plan_pos = 2 + (int64_t)t->zona;
#endif
    t->coser_pend = 1;
    int rc = 0;
    t->zs = (g60_inf *)calloc(1, sizeof(g60_inf));
    if (!t->zs) rc = -1;
    for (int h = 0; h < t->hilos && !rc; h++)
        if (!(t->pieza[h] = (uint8_t *)malloc(G60_PIEZA + 64))) rc = -1;
    if (pthread_mutex_init(&t->m, NULL) != 0) rc = -1;
    if (pthread_cond_init(&t->c, NULL) != 0) rc = -1;
    pthread_t tid[G60_MAX_HILOS];
    g60_hilo_arg arg[G60_MAX_HILOS];
    int lanzados = 0;
    if (!rc) {
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 512u * 1024u);
        for (int h = 1; h < t->hilos; h++) {
            arg[h].t = t;
            arg[h].hilo = h;
            if (bp_hilo_crear(&tid[h], &at, g60_hilo_main, &arg[h]) != 0) break;
            lanzados++;
        }
        pthread_attr_destroy(&at);
        /* Con menos hilos lanzados el trabajo sigue siendo correcto: el hilo 0 participa. */
        g60_trabajar(t, 0);
        for (int h = 1; h <= lanzados; h++) pthread_join(tid[h], NULL);
        rc = t->error ? -1 : 0;
        if (!rc && t->cfg->parar == 0 && !t->fin_flujo) rc = -1;
    }
    if (total_out) *total_out = t->salida;
    for (int i = 0; i < G60_RANURAS; i++) {
        g60_ranura *r = t->ran + i;
        free(r->ent);
        free(r->z);
        free(r->b16);
        free(r->b8);
        free(r->tabla);
        g60_fichas_liberar(&r->f);
    }
    for (int h = 0; h < G60_MAX_HILOS; h++) free(t->pieza[h]);
    free(t->zs);
    pthread_mutex_destroy(&t->m);
    pthread_cond_destroy(&t->c);
    free(t);
    return rc;
}

#endif /* BP_G60_FLUJO_INC */
