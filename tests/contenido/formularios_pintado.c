/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las texturas de formulario que casi no pintan (Kripta Studios; kripta_formulario_pintado.inc): trabajar solo en la caja de lo
 * pintado da los mismos bytes que hacerlo en la textura entera. La referencia es el mismo dibujo con un /ExtGState al principio que pone el
 * límite del inglete que ya había: no cambia nada, pero con él no se sabe la caja y la textura va entera. Los formularios van dentro de
 * un grupo reducido, como en las figuras que envuelven cada trazo en uno: trazos con ingletes, imágenes giradas, otros formularios,
 * grosores que vienen de fuera o de /ExtGState, copias giradas, reducidas y recortadas, y texturas seguidas que aprovechan la misma
 * memoria. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { W = 408, H = 576, BYTES = W * H * 4 };
static uint8_t entera[BYTES], caja[BYTES];

static const char *const dentro[] = {
    "1 0 0 RG 50 50 m 90 61 l S",
    "20 w 100 200 m 180 210 l 100 220 l S",                    /* un inglete largo, que el límite corta */
    "20 w 60 M 0 0 1 RG 100 200 m 180 210 l 100 220 l S",      /* y el mismo, entero */
    "20 w 60 M 1 j 1 J [30 9] 3 d 100 200 m 180 210 l 100 220 l s",
    "q .5 .4 -.4 .5 100 100 cm 9 w 0 1 0 rg 10 10 60 40 re B Q 300 500 9 9 re f",
    "0 0 1 rg 100 300 m 100 420 180 420 180 300 c 150 250 110 260 v 90 280 100 300 y b*",
    "q 60 20 -20 60 200 400 cm /I Do Q",
    "q .4 0 0 .4 200.3 .7 cm /I Do Q",                         /* una imagen de menos de un píxel */
    "/L gs 200 200 m 230 260 l S",
    "/A gs .3 .6 .1 rg 40 40 80 30 re f 60 50 80 30 re f",
    "q 1 0 0 1 90 80 cm /G Do Q 250 300 20 20 re f",
    "q .9 .3 -.3 .9 90 80 cm /G Do /G Do Q",
    "q 100 100 60 60 re W n /G Do 0 0 408 576 re f Q",
    "/Pattern cs /P scn 60 60 90 50 re f",
    "/Pattern CS /P SCN 12 w 60 60 m 200 90 l S",
    "-900 -900 50 50 re f",
    "0 0 408 576 re W n",
    "0 0 m 0 0 l S 1 J 30 w 300 300 m 300 300 l S",
    "q 1 0 0 1 60 60 cm 20 20 30 30 re f Q Q 5 5 9 9 re f",    /* una Q de más */
    "10 10 m 60 60 l 1 0 0 1 200 200 cm 90 10 l S",            /* un cm a mitad de trayecto */
    "/A gs /S Do",                                              /* con opacidad y sin /Group, objeto a objeto */
    "/A gs /T Do /R Do",                                        /* con una textura por objeto, y objeto a objeto */
    "/A gs /T Do",
    "q 20 20 m 380 60 l 260 550 l h W n /E Do /A gs /R Do Q /T Do", /* con un recorte que no es un rectángulo */
    "/A gs q 20 20 m 380 60 l 260 550 l h W n /T Do Q /R Do /E Do",
};

/* Lo que lleva el grupo, D. */
static const char *const fuera[] = {
    "q /U gs /F Do Q",
    "q /U gs /F Do Q q /U gs /F Do Q q /U gs /G Do Q",
    "30 w 40 M /F Do",
    "q .8 .2 -.2 .8 30 5 cm /F Do Q",
    "q .3 0 0 .3 9.4 9.3 cm /F Do Q q 1.7 0 0 1.7 -80.2 -60.4 cm /A gs /F Do Q",
    "20 20 m 380 60 l 260 550 l 40 430 l h W n /A gs /F Do",
    "q /U gs /F Do Q q /U gs /H Do Q q -1 0 0 1 408 0 cm /F Do Q q /U gs /H Do Q",
    "/F Do 1 0 0 rg 10 10 20 20 re f /G Do",
    "90 w 40 M /F Do 1 0 0 1 9 5 cm /F Do",
    "90 w 40 M .8 0 0 .8 9 5 cm /F Do",
    "90 w q /U gs /F Do Q 1 0 0 1 9 5 cm /G Do /F Do",
};

static const char *const paginas[] = {"q .4 0 0 .4 20 30 cm /D Do Q", "q .3 0 0 .3 40.3 60.2 cm /D Do Q", "q .35 .05 -.05 .35 60 40 cm /A gs /D Do Q"};

/* Un formulario con ese contenido detrás de un /ExtGState que no cambia nada: Y, que no deja saber la caja, o Z. */
static void forma(pdf *p, const char *c, const char *claves, int recursos, bool sin_caja) {
    texto t = {0};
    poner(&t, "/%c gs %s", sin_caja ? 'Y' : 'Z', c);
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 408 576] %s /Resources %d 0 R", claves, recursos);
    free(t.b);
}

/* Los de lo de dentro no funden: un grupo no aislado que funde no va por textura. */
static void recursos(pdf *p, const char *grupo, const char *modo) {
    pdf_objeto(p, "<< /XObject << /F 6 0 R /G 7 0 R /H 8 0 R /I 10 0 R /S 13 0 R /T 14 0 R /R 15 0 R /E 16 0 R%s >> /Pattern << /P 11 0 R >> "
                  "/ExtGState << /A << /ca .5 /CA .4%s >> /L << /LW 40 >> /U << /ca 1 /CA 1 >> /Y << /ML 10 >> /Z << /SA false >> >> >>", grupo, modo);
}

static void hacer(pdf *p, const char *pagina, const char *grupo, const char *c, const char *claves, bool sin_caja) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources 12 0 R >>");
    pdf_contenido(p, pagina);
    recursos(p, "", "");
    forma(p, c, claves, 5, sin_caja);
    forma(p, "0 .5 .5 rg 30 30 40 25 re f 6 w 20 20 m 90 80 l S", "/Group << /S /Transparency >>", 5, sin_caja);
    forma(p, "0 Tr .9 .1 .4 rg 350 520 20 20 re f", "/Group << /S /Transparency >>", 5, sin_caja); /* esta va siempre entera */
    forma(p, grupo, "/Group << /S /Transparency /I true >>", 12, sin_caja);
    char px[12 * 12];
    for (int i = 0; i < 12 * 12; i++) px[i] = (char)(i * 37 + i / 12 * 5);
    pdf_flujo(p, px, sizeof(px), "/Type /XObject /Subtype /Image /Width 12 /Height 12 /ColorSpace /DeviceGray /BitsPerComponent %d", 8);
    pdf_flujo(p, "1 0 0 rg 0 0 4 4 re f 0 0 1 rg 4 4 4 4 re f", 43, "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8] /XStep 8 /YStep %d /Resources << >>", 8);
    recursos(p, " /D 9 0 R", " /BM /Multiply");
    forma(p, "0 0 1 rg 200 350 60 60 re f /E Do", "", 5, sin_caja);
    forma(p, "1 0 1 rg 30 480 50 30 re f 0 1 1 rg 60 470 50 30 re f", "", 5, sin_caja);
    forma(p, "8 w 1 0 0 rg 0 1 0 RG 300 100 50 50 re B", "", 5, sin_caja);
    /* este no hereda nada: su caja se sabe aunque lo lleve uno que se pinta objeto a objeto */
    forma(p, "0 0 0 RG 1 w 0 J 0 j 10 M [] 0 d 0 .6 0 rg 340 500 20 20 re f", "/Group << /S /Transparency /I true >>", 5, sin_caja);
    pdf_acabar(p);
}

int main(void) {
    static const char *const claves[] = {"", "/Group << /S /Transparency >>", "/Matrix [.9 .1 -.1 .9 20 10] /Group << /S /Transparency /K true >>"};
    for (size_t c = 0; c < sizeof(dentro) / sizeof(dentro[0]); c++) {
        for (size_t f = 0; f < sizeof(fuera) / sizeof(fuera[0]); f++) {
            const char *const k = claves[(c + f) % 3];
            pdf a = {0}, b = {0};
            const char *const pag = paginas[(c + 2 * f) % 3];
            hacer(&a, pag, fuera[f], dentro[c], k, true);
            hacer(&b, pag, fuera[f], dentro[c], k, false);
            bp_doc *d = pdf_abrir(&a);
            dibujar(d, 0, W, H, 1, entera);
            bp_close(d);
            for (int hilos = 1; hilos <= 8; hilos *= 2) {
                d = pdf_abrir(&b);
                for (int vez = 0; vez < 2; vez++) {
                    dibujar(d, 0, W, H, hilos, caja);
                    int n = 0;
                    for (int i = 0; i < BYTES; i++) n += entera[i] != caja[i];
                    COMPROBAR(n == 0, "«%s» en «%s» en «%s» (%s), %d hilos, vez %d: %d bytes distintos", dentro[c], fuera[f], pag, k, hilos, vez + 1, n);
                }
                bp_close(d);
            }
            pdf_liberar(&a);
            pdf_liberar(&b);
        }
    }
    return resultado("formularios_pintado");
}
