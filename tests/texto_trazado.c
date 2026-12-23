/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pruebas del texto trazado (Kripta Studios, ISO 32000-1, 9.3.6 y 9.4.4). En las páginas de 1024 px con varios hilos,
 * las cadenas van a la lista de dibujo del lienzo diferido, que un recorte vacía y otra cadena larga vuelve a abrir.
 * Se comparan con el mismo texto dentro de un recorte a toda la página, que no pasa por la lista. Las páginas de
 * 256 px comparan dos formas de invertir el texto. Una máscara suave constante da lo mismo que un alfa (11.6.4.3).
 * En cada par, imágenes idénticas con 1 y con 8 hilos. */
#include "pares.h"

#define L30 "Quosque BOSCO & 8069 Sagres @$"
#define LARGA "(" L30 L30 L30 L30 L30 ") Tj"
#define LINEAS(tr) "BT /F1 1.3 Tf 1 TL 3 90 Td " tr " Tr " LARGA " T* " LARGA " T* " LARGA " ET "
#define BAJO(tr) "BT /F1 1.3 Tf 1 0.2 -0.2 1 6 20 Tm " tr " Tr " LARGA " ET "
#define SUELTA(c) "q 0 0 100 100 re W n " c "Q "
#define ROJO "q 20 10 30 85 re W n 1 0 0 rg 0 60 60 40 re f Q "
#define AZUL "0 0 1 rg 40 20 30 72 re f 0 g "
#define DOS(estado, tr) estado LINEAS(tr) BAJO(tr), estado SUELTA(LINEAS(tr)) SUELTA(BAJO(tr))
#define MEZCLA(estado, tr) estado LINEAS(tr) ROJO BAJO(tr) AZUL LINEAS(tr) ROJO, \
                           estado SUELTA(LINEAS(tr)) ROJO SUELTA(BAJO(tr)) AZUL SUELTA(LINEAS(tr)) ROJO

/* Lo que va recortado por el texto se pinta encima de él. */
#define FRANJAS "1 0 0 rg 0 0 50 100 re f 0 0.6 0 rg 50 0 20 100 re f 0 g "
#define TEXTO_Y_RECORTE "BT /F1 1.3 Tf 1 TL 3 90 Td 7 Tr (Sagres) Tj 0 Tr T* " LARGA " ET "

static const par pares[] = {
    {"trazo fino", DOS("0.05 w ", "1"), 1024, 0},
    {"relleno y trazo", DOS("0.12 w 0 0.4 0 RG ", "2"), 1024, 0},
    {"trazo grueso", DOS("0.4 w ", "1"), 1024, 0},
    {"con guiones", DOS("0.1 w [0.3 0.2] 0 d ", "1"), 1024, 0},
    {"translúcido", DOS("/G gs 0.1 w ", "2"), 1024, 0},
    {"entre recortes y rectángulos", MEZCLA("0.1 w ", "1"), 1024, 0},
    {"relleno entre recortes y rectángulos", MEZCLA("", "0"), 1024, 0},
    {"relleno que recorta", "q " LINEAS("4") FRANJAS "Q " BAJO("0"), SUELTA(LINEAS("4") FRANJAS) SUELTA(BAJO("0")), 1024, 0},
    {"relleno y trazo que recortan", "0.1 w q " LINEAS("6") FRANJAS "Q " BAJO("1"),
     "0.1 w " SUELTA(LINEAS("6") FRANJAS) SUELTA(BAJO("1")), 1024, 0},
    {"relleno con máscara suave", "/M gs " LINEAS("0") BAJO("0"), "/R gs " LINEAS("0") BAJO("0"), 1024, 1},
    {"trazo con máscara suave", "0.1 w /M gs " BAJO("1"), "0.1 w 0.4 G " BAJO("1"), 1024, 1},
    {"relleno y trazo con máscara suave", "0.1 w /M gs " LINEAS("2") BAJO("6"), "0.1 w /R gs " LINEAS("2") BAJO("6"), 1024, 1},
    {"relleno y trazo con máscara suave y /AIS", "0.1 w /A gs /M gs " BAJO("2"),
     "0.1 w /M gs " BAJO("0") BAJO("1"), 1024, 1},
    {"relleno tras un recorte de texto", "q " TEXTO_Y_RECORTE FRANJAS "Q ", SUELTA(TEXTO_Y_RECORTE FRANJAS), 1024, 0},
    /* ISO 32000-1, 9.4.4: el signo de Tfs se puede trasladar a los dos ejes de Tm si se invierten también
     * el espaciado y la subida, que no dependen de Tfs. El ajuste numérico de TJ sí depende de él. */
    {"Tj con cuerpo negativo", "BT /F1 -20 Tf 2 Tr 80 75 Td (Faro) Tj ET",
     "BT /F1 20 Tf 2 Tr -1 0 0 -1 80 75 Tm (Faro) Tj ET", 256, 0},
    {"TJ con cuerpo negativo y recorte",
     "BT /F1 -16 Tf 7 Tr 75 Tz 1 Tc 2 Tw 3 Ts 80 60 Td [(F ) 140 (aro)] TJ ET " FRANJAS,
     "BT /F1 16 Tf 7 Tr 75 Tz -1 Tc -2 Tw -3 Ts -1 0 0 -1 80 60 Tm [(F ) 140 (aro)] TJ ET " FRANJAS, 256, 0},
};

/* Luminancia 0,6 en toda la página: /M es /R escrito con una máscara suave, y el negro, un gris 0,4. */
static const par_objeto mascara = {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceGray >>",
                                   "0.6 g 0 0 100 100 re f"};

int main(void) {
    pares_correr("texto_trazado",
                        "/Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >>"
                        " /ExtGState << /G << /CA 0.5 /ca 0.7 >> /R << /CA 0.6 /ca 0.6 >> /A << /AIS true >>"
                        " /M << /SMask << /S /Luminosity /G 3 0 R >> >> >>",
                        &mascara, 1, pares, sizeof(pares) / sizeof(pares[0]));
    return fallos != 0;
}
