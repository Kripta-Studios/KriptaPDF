/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fuentes de un PDF que no son Type3 (ISO 32000-1, 9.6 a 9.8). Kripta Studios, 2026-12-20.
 *
 * Une el diccionario de fuente del PDF con su programa incrustado (src/fuentes/kripta_fnt_prog.c):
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
/* Vuelve a dejar que se intente cargar lo que no se ha podido por falta de memoria. bp_kf_pagina ya lo hace. */
void bp_kf_reintentar(bp_doc *doc);
/* Pintura de texto por página, en unidades de trabajo del rasterizador: una unidad es lo que cuesta componer
 * un píxel de relleno en un hilo (unos 12 ns en un núcleo de eficiencia). Una cadena cuesta los
 * píxeles de su caja en el lienzo, BP_KF_COSTE_ARISTA por cada fila que cruza una de sus aristas y por el
 * logaritmo de los cortes que el barrido ordena en cada fila (los glifos apilados en el mismo sitio son
 * cientos de miles de cortes por fila en una caja diminuta), y BP_KF_PINTURA_FIJO por preparar el relleno.
 * bp_kf_gastar descuenta `unidades` si caben en lo que queda (si no, no descuenta nada); bp_kf_queda dice si cabe
 * todavía la cadena más barata. */
#define BP_KF_PINTURA_FIJO 2000.0
#define KF_MAX_PINTURA 2.0e9 /* por página, o más si es muy grande */
#define BP_KF_COSTE_ARISTA 2.25
bool bp_kf_gastar(bp_doc *doc, double unidades);
bool bp_kf_queda(bp_doc *doc);
/* Letra a letra, un patrón se pinta entero en cada una: por página, como mucho en 512. */
#define KF_MAX_SUELTAS 512
#define KF_MAX_PASOS 200000000L /* pasos de intérprete para construir glifos, por página: para los caros y, aparte, para los demás */
bool bp_kf_sueltas(bp_doc *doc, size_t n);
/* Lo que se sabe de los contornos de una cadena sin volver a mirar sus puntos, que ya se miraron al aplanar cada glifo. */
typedef struct bp_kf_resumen {
    double x0, y0, x1, y1; /* caja en el espacio de usuario; x0 > x1 si no hay ninguno */
    double alto;           /* lo que suben y bajan en y todas las aristas, también las que cierran */
    double area;           /* la de todos, con signo */
    double largo;          /* de cada uno, sus puntos por el ancho y el alto de su caja, sumados */
    double error;          /* lo que puede bailar `area` por el redondeo de sus cuentas, sin contar el de colocar los puntos */
    double firme;          /* el menor cociente de un área, quitado su redondeo, y ese producto suyo: su signo no cambia si los puntos se mueven menos */
    int64_t puntos;        /* los que son: si la ruta no lleva los mismos (no hubo memoria, o llegó a su tope), el resumen no es el suyo */
    bool suelto;           /* alguno es un punto solo, que está en la ruta o no según lo que venga detrás */
    bool huecos[2];        /* [0]: todos los de área negativa son huecos (bp_kf_del_reves) de otro de su glifo; [1]: los de positiva */
} bp_kf_resumen;
/* ¿Dice el resumen que lo que gira al revés que el conjunto de los contornos de ruta son huecos? Con las áreas de los puntos ya colocados,
 * que es donde se miran: colocarlos redondea cada uno a su posición, y si el signo de un área puede depender de eso, false. */
static inline bool bp_kf_solo_huecos(const bp_kf_resumen *r, const bp_path *ruta) {
    if ((!r->huecos[0] && !r->huecos[1]) || r->suelto || r->puntos != ruta->pt_len) return false;
    const double lejos = fmax(fmax(fabs(r->x0), fabs(r->x1)), fmax(fabs(r->y0), fabs(r->y1))), baile = 0x1p-48 * lejos;
    if (!(r->firme > baile)) return false;
    if (r->huecos[0] && r->huecos[1]) return true;
    return fabs(r->area) > baile * r->largo + (1.0 + (double)ruta->sub_len) * r->error && r->huecos[r->area < 0.0];
}
/* Coste de pintar `ruta` (en el espacio de usuario, con la CTM `ctm`) en un lienzo de w x h; `margen` es la
 * mitad del trazo en píxeles (0 para un relleno). Con su resumen (o NULL) no siempre hay que recorrerla: lo
 * que se cobra, su parte entera, es siempre lo que saldría de recorrerla. */
double bp_kf_coste(bp_mat ctm, const bp_path *ruta, const bp_kf_resumen *res, double margen, int w, int h);
/* Cobra la pintura de `ruta` y dice cuántos de sus primeros subcaminos se pueden pintar: todos si cabe entera; si
 * no, los primeros que quepan en lo que queda (sin cobrar el resto), o 0. Una cadena que apila millones de glifos
 * en el mismo sitio se ve igual con los primeros. */
int bp_kf_gastar_ruta(bp_doc *doc, bp_mat ctm, const bp_path *ruta, const bp_kf_resumen *res, double margen, int w, int h);

/* ¿Hay de dónde sacar esa letra para una fuente sin incrustar de esa escritura (BP_SCRIPT_…) y ese estilo (BP_FONT_…)? También si aún está por
 * llegar (bp_set_font_source). */
bool bp_kf_tiene(bp_doc *doc, int escritura, int estilo, uint32_t u);

/* Libera la caché de fuentes del documento (bp_close) o solo los contornos guardados (bp_trim_caches). */
void bp_kf_cache_liberar(struct bp_kf_cache *c);
void bp_kf_cache_recortar(struct bp_kf_cache *c);

/* Inflar en otros hilos los programas de las fuentes de una página (kripta_fuentes_adelantadas.inc). De lo que hay en
 * fuentes (un diccionario /Font, o una referencia a él o a una fuente), bp_kf_faltan deja en num los objetos que ni son fuentes ya
 * cargadas ni ha dado antes, como mucho max, y dice cuántos son. Entre bp_kf_adelanto_abrir, si da
 * true, y bp_kf_adelanto_cerrar, bp_kf_adelantar encarga el flujo de un programa; no hace falta que stm siga vivo. */
int bp_kf_faltan(bp_doc *doc, const bp_val *fuentes, int *num, int max);
bool bp_kf_adelanto_abrir(bp_doc *doc, int hilos);
void bp_kf_adelantar(bp_doc *doc, const bp_val *stm);
void bp_kf_adelanto_cerrar(bp_doc *doc);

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
    struct bp_kf_memo *memo; /* de quien llama, a cero al empezar, o NULL */
    uint32_t pagina; /* la que dibuja (bp_cuenta.pagina); 0: nadie lleva la cuenta de las letras que paga */
    bool *falta; /* NULL, o de quien llama y en false: si hace falta un glifo sin construir, o caro y sin pagar, se deja en true y no se sigue.
                  * Gasta pasos de la página (KF_MAX_PASOS), y quién se queda sin ellos depende del orden */
    bp_kf_resumen *res; /* NULL, o donde dejar el de los contornos añadidos */
} bp_kf_estado;

/* Los últimos contornos que ha usado un hilo: los que encuentra aquí no necesitan el cerrojo de la fuente, así que varios pueden
 * trazar texto a la vez. Mientras apunta a una fuente (prog), bp_kf_cache_recortar no toca sus cachés: hay que acabar con
 * bp_kf_memo_soltar. */
enum { BP_KF_MEMO = 256 };
typedef struct bp_kf_memo {
    struct kf_prog *prog;
    const void *plano[BP_KF_MEMO]; /* por el resto de su glifo */
} bp_kf_memo;
void bp_kf_memo_soltar(bp_kf_memo *memo);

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

/* Lo que dicen las cadenas de una página (kripta_lectura.inc), para bp_extract_text. Un lector es de un solo hilo y no toca nada del
 * documento ni de lo que gasta el dibujo. bp_kf_lector_pagina, al empezar cada página. La fuente que da bp_kf_lector_fuente vale hasta la
 * página siguiente, y solo para bp_kf_leer, bp_kf_es_vertical y bp_kf_primer_codigo: no se dibuja con ella. */
typedef struct bp_kf_lector bp_kf_lector;
bp_kf_lector *bp_kf_lector_nuevo(void); /* NULL sin memoria */
void bp_kf_lector_pagina(bp_kf_lector *lec);
void bp_kf_lector_liberar(bp_kf_lector *lec);
bool bp_kf_lector_agotado(const bp_kf_lector *lec); /* la página ha gastado su trabajo: lo que quede no se lee */
const bp_kf_fuente *bp_kf_lector_fuente(bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *resources, const char *nombre);
typedef struct bp_kf_avance {
    double em; /* lo que miden las letras, con cuerpo 1; de arriba abajo si la fuente es vertical */
    int64_t letras, espacios; /* cuántas llevan Tc y cuántas, Tw */
} bp_kf_avance;
/* Escribe en o, en UTF-8, los códigos de s desde *pos mientras quede sitio para uno (BP_KF_LEER_SITIO), suma su avance en *av y deja
 * *pos en el que sigue. Devuelve los bytes escritos. */
#define BP_KF_LEER_SITIO 64u
size_t bp_kf_leer(bp_kf_lector *lec, const bp_kf_fuente *f, const uint8_t *s, size_t n, size_t *pos, char *o, size_t cap, bp_kf_avance *av);

#endif /* KRIPTA_FUENTES_H */
