/* SPDX-License-Identifier: AGPL-3.0-only */
/* Programas de fuente incrustados. Kripta Studios, 2026-12-20.
 *
 * Lector propio, sin dependencias, de los tres formatos de programa de fuente que admite un PDF:
 *   - sfnt con contornos TrueType ('glyf') u OpenType-CFF ('CFF '), con sus 'cmap', 'hmtx' y 'post';
 *   - CFF desnudo (Type1C y CIDFontType0C), con el intérprete de charstrings Type 2;
 *   - Type 1 (PFA/PFB; eexec en binario o en hexadecimal), con el intérprete de charstrings Type 1.
 * Solo da contornos (move/line/quad/cubic/close) en unidades de glifo: los rasteriza el relleno de
 * cobertura del motor, nunca un mapa de bits intermedio.
 *
 * Todo lo que llega aquí es hostil por definición: cada lectura comprueba los límites del búfer, las
 * recursiones (subrutinas, glifos compuestos, seac) tienen tope de profundidad, cada glifo tiene un
 * presupuesto de pasos y de puntos, y ninguna coordenada no finita o desmesurada sale de este módulo.
 * Una fuente abierta es de solo lectura: kfp_contorno() puede llamarse desde varios hilos a la vez. */
#ifndef KRIPTA_FNT_PROG_H
#define KRIPTA_FNT_PROG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { KFP_MOVE = 0, KFP_LINE = 1, KFP_QUAD = 2, KFP_CUBIC = 3, KFP_CLOSE = 4 };

/* Contorno de un glifo: `ops` son KFP_*; `xy` lleva 1, 1, 2, 3 y 0 puntos (x, y) por operación. */
typedef struct kfp_contorno_t {
    uint8_t *ops;
    int n_ops, cap_ops;
    float *xy;
    int n_xy, cap_xy; /* número de floats (dos por punto) */
    bool err;         /* sin memoria, coordenada inválida o tope superado: el contorno se descarta */
} kfp_contorno_t;

void kfp_contorno_ini(kfp_contorno_t *c);
void kfp_contorno_vaciar(kfp_contorno_t *c);
void kfp_contorno_liberar(kfp_contorno_t *c);

enum { KFP_GLYF = 1, KFP_CFF = 2, KFP_TYPE1 = 3 };
enum { KFP_PISTA_AUTO = 0, KFP_PISTA_SFNT = 1, KFP_PISTA_TYPE1 = 3 };

typedef struct kfp_fuente kfp_fuente;

/* Abre un programa de fuente. `datos` es prestado y debe seguir vivo hasta kfp_cerrar(). NULL si no se
 * reconoce o está demasiado roto para sacar un solo glifo. */
kfp_fuente *kfp_abrir(const uint8_t *datos, size_t n, int pista);
/* Lo mismo con la cara número `cara` de una colección (TTC): desde 0. */
kfp_fuente *kfp_abrir_cara(const uint8_t *datos, size_t n, int pista, int cara);
void kfp_cerrar(kfp_fuente *f);

int kfp_clase(const kfp_fuente *f);          /* KFP_GLYF, KFP_CFF o KFP_TYPE1 */
int kfp_n_glifos(const kfp_fuente *f);
void kfp_matriz(const kfp_fuente *f, double m[6]); /* espacio de glifo -> espacio de texto (em = 1) */
bool kfp_es_cid(const kfp_fuente *f);        /* CFF con operador ROS (charset = CID) */

/* Presupuesto de pasos de intérprete, que varias fuentes pueden compartir: cada contorno construido descuenta lo que
 * costó (pasos de charstring, puntos y componentes TrueType) y, agotado, kfp_contorno da glifos vacíos. Así
 * un programa con miles de glifos que agotan cada uno su tope no puede tardar minutos. NULL = sin tope. Con
 * tope > 0, la letra que pase de esos pasos sale vacía. */
void kfp_presupuesto(kfp_fuente *f, long *pasos, long tope);
/* Las TrueType que pueden montar sus letras con instrucciones (kfp_se_prepara) necesitan una vez que se ejecuten sus programas y
 * se prueben unas letras. kfp_preparar lo hace, si no lo hizo ya un contorno (*ahora), y da los pasos que costó, que kfp_contorno no
 * descuenta. kfp_memoria: los bytes que eso guarda, que salen de las tablas de la fuente (0 en las demás). */
bool kfp_se_prepara(const kfp_fuente *f);
long kfp_preparar(const kfp_fuente *f, bool *ahora);
size_t kfp_memoria(const kfp_fuente *f);

/* Contorno y avance (en unidades de glifo; negativo si la fuente no lo da) del glifo `gid`.
 * Devuelve false si gid no existe o el glifo está roto (el contorno queda vacío). */
bool kfp_contorno(const kfp_fuente *f, int gid, kfp_contorno_t *c, double *avance);
/* Solo el avance (sin construir el contorno cuando el formato lo permite). */
double kfp_avance(const kfp_fuente *f, int gid);

int kfp_gid_nombre(const kfp_fuente *f, const char *nombre); /* -1 si no está */
int kfp_gid_cid(const kfp_fuente *f, uint32_t cid);          /* -1 si no está */
int kfp_gid_propio(const kfp_fuente *f, int codigo);         /* codificación propia del programa; -1 */
/* Subtabla (plataforma, codificación) del 'cmap': -1 si no existe, 0 si el código no tiene glifo. */
int kfp_cmap(const kfp_fuente *f, int plataforma, int codificacion, uint32_t codigo);
/* El glifo que pone en lugar de `gid` al escribir en vertical: el del rasgo 'vert' de su 'GSUB'. El mismo, si no dice otro. */
int kfp_vertical(const kfp_fuente *f, int gid);

/* Nombre de glifo -> Unicode (Adobe Glyph List, uniXXXX, uXXXX[XX]; sin el sufijo tras '.'). 0 si no. */
uint32_t kfp_unicode_de_nombre(const char *nombre);
/* Tablas de codificación base: 0 Standard, 1 WinAnsi, 2 MacRoman, 3 MacExpert. Devuelve "" para .notdef. */
const char *kfp_nombre_base(int tabla, int codigo);
/* Código de un nombre en la codificación Roman de Mac OS: la MacRomanEncoding con los cambios de la tabla 115 de
 * ISO 32000-1; -1 si no está. */
int kfp_codigo_mac(const char *nombre);
/* kfp_unicode_de_nombre(kfp_nombre_base(tabla, codigo)), de una tabla (menos la 3): sin buscar en la AGL. */
uint32_t kfp_unicode_base(int tabla, int codigo);

#endif /* KRIPTA_FNT_PROG_H */
