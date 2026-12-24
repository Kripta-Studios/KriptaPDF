/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fuentes de un PDF que no son Type3 (ISO 32000-1, 9.6 a 9.8). Kripta Studios, 2026-12-20.
 *
 * Une el diccionario de fuente del PDF con su programa incrustado (src/kripta_fnt_prog.c):
 *   - fuentes simples /Type1, /MMType1 y /TrueType con FontFile, FontFile2 o FontFile3 (Type1C, OpenType):
 *     /Encoding (nombre o diccionario con /BaseEncoding y /Differences), /FirstChar, /Widths, /MissingWidth
 *     y las reglas de 9.6.6.4 para escoger el cmap de una TrueType (simbólica o no);
 *   - fuentes compuestas /Type0 con CIDFontType2 (FontFile2 y /CIDToGIDMap) o CIDFontType0 (FontFile3
 *     CIDFontType0C u OpenType): /Encoding Identity-H, Identity-V o un CMap incrustado (codespacerange,
 *     cidrange, cidchar), /W, /DW, /DW2.
 * Las fuentes sin programa incrustado (o con uno ilegible) se dibujan con una cara TrueType del sistema
 * (Arial, Times New Roman o Courier New; en otros Unix, las equivalentes que haya o, si no hay ninguna, las de
 * reserva que lleva el motor, sacadas de las URW base35) que se lee con el mismo lector:
 * código -> nombre de glifo -> Unicode -> glifo en las simples, código -> /ToUnicode -> glifo en las
 * compuestas. Symbol y ZapfDingbats salen siempre con las de reserva. Un Tf sin diccionario de fuente válido usa
 * Helvetica (es decir, Arial).
 * Devuelve contornos en el espacio de usuario, listos para los rasterizadores de cobertura del motor; no
 * pinta nada por sí mismo. */
#ifndef KRIPTA_FUENTES_H
#define KRIPTA_FUENTES_H

#include "bp_internal.h"

typedef struct bp_kf_fuente bp_kf_fuente;

/* El nombre de una fuente como se guarda en el estado gráfico: entero o, si no cabe, su principio y una huella. */
#define KF_NOMBRE_MAX 63
void bp_kf_nombre(char dst[KF_NOMBRE_MAX + 1], const char *nombre);

/* La fuente de /Font /<nombre> en `resources`, con el nombre que da bp_kf_nombre (o, si es un ExtGState, la de su /Font [fuente tamaño]), o NULL si no se
 * puede dibujar (Type3, o ninguna cara a mano). El resultado vive hasta bp_close() y es de solo lectura (vale
 * entre hilos). */
const bp_kf_fuente *bp_kf_buscar(bp_doc *doc, const bp_val *resources, const char *nombre);

/* Al empezar a dibujar una página de wpx x hpx píxeles: repone los presupuestos de la página (pasos para
 * construir contornos y pintura de texto). */
void bp_kf_pagina(bp_doc *doc, int wpx, int hpx);
/* Pintura de texto por página, en unidades de trabajo del rasterizador: una unidad es lo que cuesta componer
 * un píxel de relleno en un hilo (unos 12 ns en un núcleo de eficiencia). Una cadena cuesta los
 * píxeles de su caja en el lienzo, BP_KF_COSTE_ARISTA por cada fila que cruza una de sus aristas y por el
 * logaritmo de los cortes que el barrido ordena en cada fila (los glifos apilados en el mismo sitio son
 * cientos de miles de cortes por fila en una caja diminuta), y BP_KF_PINTURA_FIJO por preparar el relleno.
 * bp_kf_gastar descuenta `unidades` si caben en lo que queda (si no, no descuenta nada); bp_kf_queda dice si cabe
 * todavía la cadena más barata. */
#define BP_KF_PINTURA_FIJO 2000.0
#define BP_KF_COSTE_ARISTA 2.25
bool bp_kf_gastar(bp_doc *doc, double unidades);
bool bp_kf_queda(bp_doc *doc);
/* Letra a letra, un patrón se pinta entero en cada una: por página, como mucho en 512. */
bool bp_kf_sueltas(bp_doc *doc, size_t n);
/* Coste de pintar `ruta` (en el espacio de usuario, con la CTM `ctm`) en un lienzo de w x h; `margen` es la
 * mitad del trazo en píxeles (0 para un relleno). */
double bp_kf_coste(bp_mat ctm, const bp_path *ruta, double margen, int w, int h);
/* Cobra la pintura de `ruta` y dice cuántos de sus primeros subcaminos se pueden pintar: todos si cabe entera; si
 * no, los primeros que quepan en lo que queda (sin cobrar el resto), o 0. Una cadena que apila millones de glifos
 * en el mismo sitio se ve igual con los primeros. */
int bp_kf_gastar_ruta(bp_doc *doc, bp_mat ctm, const bp_path *ruta, double margen, int w, int h);

/* Libera la caché de fuentes del documento (bp_close) o solo los contornos guardados (bp_trim_caches). */
void bp_kf_cache_liberar(struct bp_kf_cache *c);
void bp_kf_cache_recortar(struct bp_kf_cache *c);

/* Puntos como mucho en la ruta de una cadena y en el recorte de texto acumulado: una cadena de millones de
 * glifos sobre el lienzo no puede pedir gigas de ruta (lo que pase del tope no se pinta). */
#define BP_KF_MAX_PUNTOS (1 << 22)

typedef struct bp_kf_estado {
    bp_mat tm, ctm;   /* matriz de texto y CTM */
    double tam;       /* Tfs */
    double tc, tw;    /* espaciado de carácter y de palabra */
    double th;        /* escala horizontal (Tz / 100) */
    double subida;    /* Ts */
    int w, h;         /* lienzo, para descartar glifos que caen fuera */
    double margen;    /* margen de descarte en píxeles (medio grosor del trazo) */
} bp_kf_estado;

/* Alto, en píxeles, por debajo del cual el texto no se dibuja: no deja tinta apreciable. */
#define BP_KF_ALTO_MINIMO 0.25

bool bp_kf_es_vertical(const bp_kf_fuente *f);
/* ¿Se dibuja con una cara que no viene en el PDF? */
bool bp_kf_es_sustituta(const bp_kf_fuente *f);
/* Bytes del primer código de una cadena con len > 0; de 1 a len. */
size_t bp_kf_primer_codigo(const bp_kf_fuente *f, const uint8_t *bytes, size_t len);
/* Añade a `ruta` (puede ser NULL: solo avance) los contornos de la cadena, en el espacio de usuario, y
 * devuelve en (dx, dy) el desplazamiento total en el espacio de texto, con Tc, Tw y Tz ya aplicados.
 * *hubo queda en true si la cadena tenía algún glifo (aunque cayera fuera del lienzo). */
void bp_kf_trazar(const bp_kf_fuente *f, const uint8_t *bytes, size_t len, const bp_kf_estado *e,
                  bp_path *ruta, double *dx, double *dy, bool *hubo);

#endif /* KRIPTA_FUENTES_H */
