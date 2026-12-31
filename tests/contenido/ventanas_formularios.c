/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los formularios y los rectángulos por ventanas (Kripta Studios; kripta_ventana.inc): cada ventana, igual que ese trozo de la
 * página entera, aunque el formulario sea mayor que la ventana, aunque ya haya salido fuera de ella y aunque lo de fuera decida cómo es el
 * borde de un recorte que se ve. Cada una, dos veces seguidas: la segunda ya sabe qué hay en los formularios que quedan fuera
 * (kripta_ventana_releido.inc). Y la página, igual otra vez con lo que ya se ha guardado de ella. Y repetir un recorte no cambia nada. En 3 x 3 ventanas, una tira y otra mayor, con 1 y con 4 hilos. Sale con 0 si va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 600, N = 3, VENTANA = LADO / N, TOPE = 1, CADENA = 24 };

/* Los formularios: /T, de 120 puntos con texto y un cuadro; /G, uno grande, de 280; /I, con una imagen girada; /D, que pinta /T, e /J, que
 * pinta /I; /P, del tamaño de la página; /M, un grupo que funde; /L, /I en grande; /K, que pinta otro de una capa apagada; /C, una cadena; /R, una máscara con una imagen girada; /H, una hoja con un sombreado; /O, lo mismo en un grupo que funde; /Q, un grupo knockout de cuadros que se tocan; /X, /I sin grupo; /Y, un trozo de /G; /Z, trazos finos; /E, que funde /X; /N, un grupo que solo ve un trozo de /X, en un grupo; /B, un grupo con /I y un cuadro; y /F, un grupo que funde dos veces otro. La página mide 300 puntos: 2 píxeles por punto. */
/* 200 muestras de blanco y negro en una fila */
#define MUESTRAS "BI /W 200 /H 1 /CS /G /BPC 1 /F /AHx ID F0F0F0F0F0CCCCCCCCCCFF00FF00FFAAAAAAAAAA0FF00FF00F> EI Q "
static const struct {
    const char *que, *pagina;
} casos[] = {
    {"mayor que la ventana", "q 1 0 0 1 81.3 77.7 cm /T Do Q"},
    {"girado", "q .94 .342 -.342 .94 90 60 cm /T Do Q"},
    {"ampliado", "q 2.1 0 0 2.1 20 25 cm /T Do Q"},
    {"el segundo de dos iguales", "q 1 0 0 1 -20 -10 cm /G Do Q q .8 0 0 .8 45.4 61.3 cm /G Do Q"},
    {"el segundo de dos grandes", "q 1 0 0 1 -150 -160 cm /G Do Q q .95 0 0 .95 45.4 41.3 cm /G Do Q"},
    {"dos grandes con otros dentro, y luego uno de esos", "q 1 0 0 1 -195 -203 cm /D Do Q q .97 0 0 .97 60.2 72.1 cm /D Do Q q .97 0 0 .97 20.2 22.1 cm /G Do Q"},
    {"un grande dos veces por la pagina y otra dentro de otro", "q .97 0 0 .97 -205 -203 cm /D Do Q q 1 0 0 1 -150 -160 cm /G Do Q q .95 0 0 .95 45.4 41.3 cm /G Do Q"},
    {"el tercero de tres", "q .3 0 0 .3 3 3 cm /G Do Q q .3 0 0 .3 203 3 cm /G Do Q q .9 0 0 .9 15.4 30.3 cm /G Do Q"},
    /* desde la tercera copia que queda fuera no se mira qué tiene: decide lo mismo que las otras (bp_vt_quieto) */
    {"seis iguales, y otro mas grande", "q .3 0 0 .3 3 3 cm /G Do Q q .3 0 0 .3 203 3 cm /G Do Q q .3 0 0 .3 3 103 cm /G Do Q q .3 0 0 .3 203 103 cm /G Do Q q .3 0 0 .3 3 203 cm /G Do Q q .3 0 0 .3 203 203 cm /G Do Q q .9 0 0 .9 15.4 30.3 cm /G Do Q"},
    /* un grupo knockout mayor que una textura va directo si es opaco: con un patrón puesto, no, y la tercera copia no es como las otras */
    {"dos knockout grandes con patron, otro sin el y otro mas pequeno", "/Pattern cs /W scn q 1.75 0 0 1.75 285 285 cm /KO Do Q q 1.75 0 0 1.75 288 285 cm /KO Do Q 0 g q 1.75 0 0 1.75 286 288 cm /KO Do Q q .8 0 0 .8 15.4 30.3 cm /KO Do Q"},
    {"copias iguales fuera, y luego imagenes giradas, en su recorte", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /T Do Q q .2 0 0 .2 6 5 cm /T Do Q q .2 0 0 .2 7 5 cm /T Do Q q .2 0 0 .2 8 5 cm /T Do Q q .2 0 0 .2 5 5 cm /I Do Q q .2 0 0 .2 6 5 cm /I Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"uno que ya salio dentro de otro", "q 1 0 0 1 -205 -203 cm /D Do Q q .97 0 0 .97 20.2 22.1 cm /G Do Q"},
    {"del tamano de la pagina", "/P Do"},
    {"del tamano de la pagina, dos veces", "/P Do q 1 0 0 1 .3 .2 cm /P Do Q"},
    {"trazos finos, del tamano de la pagina y dos veces", "/Z Do /Z Do"},
    {"del tamano de la pagina, girado y dos veces", "q 0 1 -1 0 300 0 cm /P Do /Z Do /P Do /Z Do Q"},
    {"del tamano de la pagina, reflejado y dos veces", "q 1 0 0 -1 0 300 cm /Z Do /P Do /Z Do /P Do Q"},
    {"con opacidad", "/A gs q 1 0 0 1 81.3 77.7 cm /T Do Q"},
    {"un grupo que funde", ".9 .8 .2 rg 0 0 300 150 re f q 1 0 0 1 60.3 70.2 cm /M Do Q"},
    {"un grupo que funde otro mas grande que la ventana", ".9 .8 .2 rg 0 0 300 150 re f /F Do"},
    {"imagen girada fuera, en su recorte", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /I Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, dos formularios adentro", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /J Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un formulario grande", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q 1 0 0 1 -240 -250 cm /L Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un formulario que va por textura", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /X Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un formulario que hereda como funde otro", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /E Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un formulario con la opacidad de la pagina", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n /A gs q .2 0 0 .2 5 5 cm /X Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un grupo mas grande que el que lo pinta", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .8 0 0 .8 5 5 cm /N Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"imagen girada fuera, en un grupo que se ve en parte", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n /B Do .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"una imagen recta fuera, en un recorte girado", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .188 -.0684 .0684 .188 5 5 cm /I Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    {"un formulario sin imagenes fuera, en un recorte girado", "q .94 .342 -.342 .94 90 5 cm 0 0 200 180 re W n q .2 0 0 .2 5 5 cm /T Do Q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    /* el recorte oblicuo del sombreado hace que también el de la página lleve su borde, aunque estén lejos */
    {"un sombreado fuera, en una hoja girada", "80 200 m 200 206 l 195.5 296 l 75.5 290 l h W n q .94 .342 -.342 .94 90 10 cm /H Do Q .2 .3 .8 rg -9 -9 400 400 re f"},
    {"lo mismo, en un grupo que funde", "80 200 m 200 206 l 195.5 296 l 75.5 290 l h W n q .94 .342 -.342 .94 90 10 cm /O Do Q .2 .3 .8 rg -9 -9 400 400 re f"},
    {"un recorte que se repite, con otro en medio, y un relleno fuera", "-5 -5 m 305 -5 305 305 -5 305 c h W* n q 148.4 170 14 120 re W n 190 20 40 40 re f -5 -5 m 305 -5 305 305 -5 305 c h W* n .2 .3 .8 rg 60 180 120 80 re f Q"},
    {"lo mismo, con un circulo", "250 150 m 250 205 205 250 150 250 c 95 250 50 205 50 150 c 50 95 95 50 150 50 c 205 50 250 95 250 150 c h W n q 98.4 20 104.3 260 re W n 190 1 9 9 re f 250 150 m 250 205 205 250 150 250 c 95 250 50 205 50 150 c 50 95 95 50 150 50 c 205 50 250 95 250 150 c h W n .2 .3 .8 rg 9 9 280 280 re f Q"},
    {"el mismo recorte, quince veces", "q .5 0 0 .5 0 0 cm 36.606 139.791 437.5 598.237 re W n 117.5 333.727 285.5 37.204 re W f 11.5 -7.23 m 542.5 -7.23 542.5 472.64 11.5 472.64 c W n q 36.606 139.791 437.5 598.237 re W n 450.5 40.01 m 347 80.01 l 470.5 78.87 l f 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 36.606 139.791 437.5 598.237 re W n 2 0 0 2 0 0 cm /P Do Q Q"},
    /* al lado de un recorte oblicuo, otro que en la ventana parece un rectángulo: su curva, o sus letras, solo se ven fuera de ella */
    {"un recorte con una curva fuera, y otro oblicuo", "-28.5 190.5 m 60 420 l 58.6 420.6 l -29.9 191 l h W* n 0 0 300 300 re 280 -4.5 m 280 34.5 600 34.5 600 -4.5 c W f q .99875 .04998 -.04998 .99875 0 204.876 cm BI /W 1 /H 1 /BPC 8 /CS /G /F /AHx ID 17> EI Q .8 .231 .25 rg 0 180 60 120 re f"},
    {"un recorte de letras fuera, y otro oblicuo", "256.18 120.634 m 256.747 122.094 l -9.823 225.731 l -10.391 224.271 l h W* n q BT /F 14 Tf 7 Tr 3 3 Td (Hola) Tj ET 200 20 -20 200 9 9 cm BI /W 1 /H 1 /BPC 8 /CS /G /F /AHx ID 17> EI Q .2 .3 .8 rg -9 -9 400 400 re f"},
    {"en un recorte curvo", "q 150 20 m 320 40 260 290 150 280 c 10 270 10 40 150 20 c W n q .5 0 0 .5 5 5 cm /T Do Q .2 .3 .8 rg 60 -9 400 400 re f Q"},
    {"mascara suave", "/S gs .8 .2 .1 rg 20 20 260 260 re f"},
    {"mascara con una imagen girada, y fuera un recorte oblicuo", "10 20 m 290 60 l 150 290 l W n /R gs .1 .2 .7 rg 0 0 300 300 re f"},
    {"la misma mascara, primero con un recorte y luego sin el", "/R gs 0 0 9 9 re f q 60 60 5 5 re W n 0 0 300 300 re f Q 0 0 300 300 re f"},
    {"grupos que quitan, y al ultimo no le llega el cupo de la pagina", "/Q Do /Q Do /Q Do /Q Do /Q Do q 1 0 0 1 23 17 cm /Q Do Q"},
    {"uno que no salio: estaba en una capa apagada", "q 1 0 0 1 -205 -203 cm /K Do Q q .97 0 0 .97 20.2 22.1 cm /G Do Q"},
    {"uno que ya salio, y mas grande, dentro de una textura", "q 1 0 0 1 9 240 cm /Y Do Q q .97 0 0 .97 20.2 -12.1 cm /G Do Q"},
    {"unos dentro de otros, cada uno dos veces", "/C Do"}, /* 2^24: ni acabaría si se dibujara cada vez */
    /* sin formularios: el redondeo de los rectángulos, que en la página depende de cuánto se salgan */
    {"rectangulos tras un fondo", "1 g 0 0 300 300 re f .9 .2 .1 rg 122.512 76.053 150.11 133.12 re f 0 0 1 RG 3 w 40.27 31.13 200.6 90.3 re S"},
    {"un recorte recto tras un fondo", "1 g 0 0 300 300 re f q 122.512 76.053 150.11 133.12 re W n 400 0 0 400 -9 -9 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI Q"},
    /* de los tres de dentro, un grupo no aislado hace que no se pinte a cuatro muestras por pixel, tambien donde no se ve */
    {"un grupo de tres formularios, y uno es otro grupo", ".9 .9 .5 rg 0 50 300 150 re f q .8 0 0 .8 92 17.5 cm /U3 Do Q"},
    {"rectangulos tras uno que se sale de la pagina", ".5 g -50 10 60 5 re f .9 .2 .1 rg 122.512 76.053 150.11 133.12 re f"},
    {"una imagen torcida justo .0001 pixeles, y mas fina que uno", "q .055 .00005 0 200 150.035 45 cm BI /W 1 /H 1 /CS /G /BPC 8 /F /AHx ID 00> EI Q q 200 0 .00005 .055 60 250.035 cm BI /W 1 /H 1 /CS /G /BPC 8 /F /AHx ID 00> EI Q"},
    /* el borde de cada pixel cae justo entre dos muestras de la imagen */
    {"una imagen reducida, justo entre dos muestras", "q .625 0 0 .625 0 0 cm 15 0 0 26.4 88 206.675 cm " MUESTRAS
     "q .625 0 0 .625 0 0 cm 15 0 0 26.4 184 300.1 cm " MUESTRAS
     "q .625 0 0 .625 0 0 cm 15 0 0 40.3 328 51.7 cm " MUESTRAS
     "q .625 0 0 .625 0 0 cm 45 0 0 33.3 24 391.3 cm " MUESTRAS
     "q .625 0 0 .625 0 0 cm 75 0 0 21.7 200 120.9 cm " MUESTRAS
     "q .625 0 0 .625 0 0 cm 30 0 0 30 344 400 cm " MUESTRAS},
    {"un patron con la orilla de la celda en una fila de muestras", "/Pattern cs /W scn 45 110.4 m 47 244.2 l 81 210.7 l 81 110.4 l f 100 20 180 270 re f"},
    {"otro, que ademas se pinta por muestras de la celda", "/Pattern cs /U scn 45 110.4 m 47 244.2 l 81 210.7 l 81 110.4 l f 100 20 180 270 re f"},
    /* desde dónde se mide el patrón lo dice el relleno entero, también lo que no se ve */
    {"un patron con una curva que no se ve", "/Pattern cs /W scn 100 20 180 270 re 5.3 7 m 5 40 40 5 61.7 8 c h f"},
    {"otro, por muestras de la celda", "/Pattern cs /U scn 100 20 180 270 re 5.3 7 m 5 40 40 5 61.7 8 c h f"},
    {"un patron con una caja que no se ve", "/Pattern cs /W scn 100 20 180 270 re 5.3 7 21 17 re f"},
    {"otro, con otra caja que no se ve", "/Pattern cs /U scn 100 20 180 270 re 5.3 7 21 17 re f"},
    /* con f*, van por filas de muestras: un borde justo en una cae a un lado o al otro por el último bit */
    {"un borde en una fila de muestras", "q .5 0 0 .5 0 0 cm 89.941 162.375 518.471 329.689 re f* 205.147 123.145 387.333 12.5 re f* Q"},
    {"otro, con otra escala", "q .45 0 0 .45 0 .5 cm 70.945 77.596 513.068 358.662 re f* Q"},
    {"otro, dos escalas seguidas y un desplazamiento", "q .7 0 0 .7 5.6 2.8 cm 69.709 54.123 454.904 269.844 re f* Q q .5 0 0 .5 0 0 cm 1 0 0 1 0 0 cm 122.611 112.136 392.231 466.819 re f* Q"},
    /* la página va por franjas, y cada una decide por su cuenta: parecida */
    {"con poca memoria", "q .47 0 0 .47 .3 .1 cm /V gs .13 .21 .94 rg 0 0 600 600 re f Q q 1 0 0 1 150 140 cm .47 0 0 .47 .3 .1 cm /V gs .9 .21 .1 rg 0 0 600 600 re f Q"},
};

/* Repetir un recorte que ya está no quita nada: la página es la misma sin los repetidos. */
static const struct {
    const char *que, *con, *sin;
} parejas[] = {
    {"un circulo y un rectangulo, otra vez", "250 150 m 250 205 205 250 150 250 c 95 250 50 205 50 150 c 50 95 95 50 150 50 c 205 50 250 95 250 150 c h W n BT /F 100 Tf 30 100 Td (Aqg) Tj ET 50.185 60.305 190.225 200.65 re W n .2 .6 0 rg 15 15 m 295 45 l 150 295 l h f 250 150 m 250 205 205 250 150 250 c 95 250 50 205 50 150 c 50 95 95 50 150 50 c 205 50 250 95 250 150 c h W n q 250 45 -45 250 45 10 cm /X Do Q 50.185 60.305 190.225 200.65 re W n BT /F 100 Tf 30 100 Td (Aqg) Tj ET .2 .6 0 rg 15 15 m 295 45 l 150 295 l h f ",
     "250 150 m 250 205 205 250 150 250 c 95 250 50 205 50 150 c 50 95 95 50 150 50 c 205 50 250 95 250 150 c h W n BT /F 100 Tf 30 100 Td (Aqg) Tj ET 50.185 60.305 190.225 200.65 re W n .2 .6 0 rg 15 15 m 295 45 l 150 295 l h f q 250 45 -45 250 45 10 cm /X Do Q BT /F 100 Tf 30 100 Td (Aqg) Tj ET .2 .6 0 rg 15 15 m 295 45 l 150 295 l h f "},
    {"un rectangulo, tres veces y otra dentro de q", "11.08 12.15 250.23 108.48 re W* n 11.08 12.15 250.23 108.48 re W* n 11.08 12.15 250.23 108.48 re W n .1 .5 .6 rg -9 -9 400 400 re f q 11.08 12.15 250.23 108.48 re W* n .2 .3 .8 rg -9 -9 400 400 re f Q",
     "11.08 12.15 250.23 108.48 re W* n .1 .5 .6 rg -9 -9 400 400 re f q .2 .3 .8 rg -9 -9 400 400 re f Q"},
    /* no repite: la misma caja, con otra esquina quitada. Lo que queda son dos rectángulos */
    {"dos eles", "40 40 m 240 40 l 240 140 l 140 140 l 140 240 l 40 240 l h W n 40 40 m 240 40 l 240 240 l 140 240 l 140 140 l 40 140 l h W n .2 .3 .8 rg -9 -9 400 400 re f",
     ".2 .3 .8 rg 40 40 200 100 re f"},
};

/* pdf_flujo; los formularios, comprimidos, como casi todos los de verdad. */
COMO_PRINTF(4, 5) static void flujo(pdf *p, const void *datos, size_t n, const char *fmt, ...) {
    texto dic = {0};
    va_list ap;
    va_start(ap, fmt);
    poner_va(&dic, fmt, ap);
    va_end(ap);
    if (strstr(dic.b, "/Subtype /Form")) {
        texto z = zlib_sin_comprimir((const char *)datos, n);
        pdf_flujo(p, z.b, z.n, "%s /Filter /FlateDecode", dic.b);
        free(z.b);
    } else pdf_flujo(p, datos, n, "%s", dic.b);
    free(dic.b);
}

static bp_doc *documento(pdf *p, const char *pagina, int memoria) {
    static const char texto_f[] = ".9 .2 .1 rg 6.3 5.2 m 106.7 7.2 l 103.7 93.8 l 8.3 90.8 l f 0 0 .4 rg BT /F 30 Tf 9 40 Td (Kripta) Tj ET 0 0 0 RG 2 w 10 10 m 100 30 l S";
    static const char grande[] = ".2 .7 .3 rg 6.3 5.2 m 256.7 9.2 l 253.1 245.8 l 9.3 240.8 l f 0 0 .4 rg BT /F 70 Tf 19 140 Td (Kripta) Tj ET 3 w 10 10 m 260 130 l S";
    static const char imagen[] = "(un \\) texto) pop % Do\nq 60 25 -25 60 30 10 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI Q";
    static const char otro[] = "q 1 0 0 1 3 3 cm /T Do /G Do Q", con_imagen[] = "q .9 0 0 .9 3 3 cm /I Do Q";
    static const char funde[] = "/B gs .9 .2 .1 rg 6.3 5.2 m 106.7 7.2 l 103.7 93.8 l 8.3 90.8 l f .2 .3 .9 rg 40.1 30.2 m 140.5 33.2 l 137.5 118.8 l 43.1 115.8 l f";
    static const char quita[] = ".8 .1 .2 rg 40 30 m 140 47 l 120 165 l 20 148 l f 140 47 m 240 64 l 220 182 l 120 165 l f 20 148 m 120 165 l 100 283 l 0 266 l f";
    static const char girada[] = "q 160 40 -35 130 90 70 cm BI /W 1 /H 1 /CS /G /BPC 8 /F /AHx ID FF> EI Q";
    static const char trazos[] = ".5 .5 0 RG .4 w 90 80 m 390 89 l S 90 82.3 m 390 82.3 l S 90 84.6 m 390 93.6 l S 40 50 m 47 350 l S";
    static const char lisa[] = "1 g 30.3 30.2 m 231 33.2 l 228 240.6 l 33.3 236.6 l f .5 g 80.2 90.3 m 140.3 93.3 l 137 291.1 l 83.2 288.1 l f";
#define FUNDE "/ExtGState << /B << /BM /Multiply >> >>" /* la página los dibuja directos */
#define FORMA(caja, mas, res) "/Type /XObject /Subtype /Form /BBox [" caja "] " mas " /Resources << /Font << /F 5 0 R >>" \
    " /XObject << /T 6 0 R /G 7 0 R /I 8 0 R >> " res " >>"
    memset(p, 0, sizeof *p);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [15 0 R] /D << /OFF [15 0 R] >> >> >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R /Resources << /XObject << /T 6 0 R /G 7 0 R /I 8 0 R"
                  " /D 9 0 R /J 10 0 R /P 11 0 R /M 12 0 R /L 14 0 R /K 17 0 R /C 18 0 R /Q %d 0 R /X %d 0 R /Y %d 0 R /Z %d 0 R /H %d 0 R /O %d 0 R /E %d 0 R /N %d 0 R /B %d 0 R /F %d 0 R /U3 %d 0 R /KO %d 0 R >> /ExtGState << /A << /ca .5 >> /S << /SMask << /Type /Mask /S /Luminosity /G 13 0 R >> >>"
                  " /V << /SMask << /Type /Mask /S /Luminosity /G 9 0 R >> >> /R << /SMask << /Type /Mask /S /Alpha /G %d 0 R >> >> >> /Pattern << /W %d 0 R /U %d 0 R >> >> >>", 19 + CADENA, 20 + CADENA, 21 + CADENA, 22 + CADENA, 25 + CADENA, 26 + CADENA, 27 + CADENA, 28 + CADENA, 30 + CADENA, 31 + CADENA, 33 + CADENA, 36 + CADENA, 18 + CADENA, 23 + CADENA, 24 + CADENA);
    pdf_contenido(p, pagina);
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    flujo(p, texto_f, sizeof texto_f - 1, FORMA("0 0 120 120", "", ""));
    flujo(p, grande, sizeof grande - 1, FORMA("0 0 280 280", "", ""));
    flujo(p, imagen, sizeof imagen - 1, FORMA("0 0 100 100", "/Group << /S /Transparency >>", FUNDE));
    flujo(p, otro, sizeof otro - 1, FORMA("0 0 300 300", "", ""));
    flujo(p, con_imagen, sizeof con_imagen - 1, FORMA("0 0 100 100", "/Group << /S /Transparency >>", FUNDE));
    flujo(p, grande, sizeof grande - 1, FORMA("0 0 300 300", "", ""));
    flujo(p, funde, sizeof funde - 1, FORMA("0 0 150 150", "/Group << /S /Transparency >>", FUNDE));
    flujo(p, lisa, sizeof lisa - 1, FORMA("0 0 280 280", "/Group << /S /Transparency /CS /DeviceGray >>", ""));
    flujo(p, imagen, sizeof imagen - 1, FORMA("0 0 280 280", "", ""));
    pdf_objeto(p, "<< /Type /OCG /Name (Apagada) >>");
    flujo(p, otro, sizeof otro - 1, FORMA("0 0 300 300", "/OC 15 0 R", ""));
    flujo(p, "/N Do", 5, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Resources << /XObject << /N 16 0 R >> >>");
    for (int k = 0; k < CADENA; k++) {
        flujo(p, "/N Do /N Do", 11, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Resources << /XObject << /N %d 0 R >> >>",
                  k + 1 < CADENA ? 19 + k : 13);
    }
    flujo(p, girada, sizeof girada - 1, FORMA("0 0 300 300", "/Group << /S /Transparency /CS /DeviceGray >>", ""));
    flujo(p, quita, sizeof quita - 1, FORMA("0 0 300 300", "/Group << /S /Transparency /K true >>", ""));
    flujo(p, imagen, sizeof imagen - 1, FORMA("0 0 100 100", "", ""));
    flujo(p, "/G Do", 5, FORMA("0 0 50 50", "", ""));
    flujo(p, trazos, sizeof trazos - 1, FORMA("0 0 300 300", "", ""));
    flujo(p, "136.3 21.1 m 52.3 26.1 l 58.3 26.1 l f", 38, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 80 25.7] /XStep 64 /YStep 25.7"
              " /Matrix [.625 0 0 .625 0 0] /Resources << >>");
    flujo(p, "136.3 21.1 l h 52.3 26.1 l 58.3 26.1 l f", 40, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 80 25.7] /XStep 64 /YStep 25.7"
              " /Matrix [.625 0 0 .625 0 0] /Resources << >>"); /* sin m: no es de los que se saben por dentro */
#define SOMBRA "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 60 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /N 1 >> >> >> "
    flujo(p, "q 20 20 30 20 re W n /S sh Q", 28, FORMA("0 0 60 60", "/Group << /S /Transparency >>", SOMBRA));
    flujo(p, "q 20 20 30 20 re W n /S sh Q", 28, FORMA("0 0 60 60", "/Group << /S /Transparency >>", SOMBRA FUNDE));
#define CON_X "/Resources << /XObject << /X %d 0 R >> " FUNDE " >>"
    flujo(p, "/B gs q .9 0 0 .9 3 3 cm /X Do Q", 33, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] " CON_X, 20 + CADENA);
    flujo(p, "/X Do", 5, "/Type /XObject /Subtype /Form /BBox [20 10 45 40] /Group << /S /Transparency >> " CON_X, 29 + CADENA);
    flujo(p, imagen, sizeof imagen - 1, FORMA("0 0 100 100", "/Group << /S /Transparency /I true >>", ""));
    flujo(p, "q .2 0 0 .2 5 5 cm /I Do Q .5 g 190 40 60 130 re f", 50, FORMA("0 0 280 280", "/Group << /S /Transparency >>", FUNDE));
    static const char dos[] = "/B gs q .5 0 0 .5 5 5 cm /V Do Q q .45 .2 -.2 .45 130 20 cm /V Do Q";
    flujo(p, dos, sizeof dos - 1, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true >> /Resources << /XObject"
              " << /V %d 0 R >> " FUNDE " >>", 32 + CADENA);
    flujo(p, grande, sizeof grande - 1, FORMA("0 0 280 280", "/Group << /S /Transparency /I true >>", ""));
    static const char tres[] = "q .427 0 0 .501 111.57 107.07 cm /A gs /W Do Q q .273 0 0 .563 167.19 174.38 cm /S gs /V Do Q q .716 0 0 .679 -13.72 10.37 cm /B gs /W Do Q";
    flujo(p, tres, sizeof tres - 1, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true >> /Resources << /XObject"
              " << /V %d 0 R /W %d 0 R >> /ExtGState << /A << /ca .5 >> /B << /BM /Multiply >> /S << /BM /Screen /ca .8 >> >> >>", 34 + CADENA, 35 + CADENA);
    flujo(p, ".2 .6 .9 rg 5.2 6.3 m 290 30 l 150 285 l f", 42, FORMA("0 0 300 300", "/Group << /S /Transparency >>", FUNDE));
    static const char curva[] = ".9 .3 .2 rg 150 10 m 290 10 290 290 150 290 c 10 290 10 10 150 10 c f 0 g 10 w 0 0 m 300 300 l S";
    flujo(p, curva, sizeof curva - 1, FORMA("0 0 300 300", "", FUNDE));
    flujo(p, quita, sizeof quita - 1, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /K true >> /Resources << >>");
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    if (memoria) d->mem_budget_bytes = (size_t)memoria << 20;
    return d;
}

/* La ventana de w x h píxeles que empieza en (x0, y0) contra ese trozo de la página: los píxeles que pasan de tope y el peor. */
static int ventana(const char *contenido, const uint8_t *pagina, int x0, int y0, int w, int h, int hilos, int memoria, int tope, int *peor) {
    static uint8_t px[LADO * LADO * 4], antes[LADO * LADO * 4];
    pdf p;
    bp_doc *d = documento(&p, contenido, memoria);
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)x0 / LADO, o.vx1 = (double)(x0 + w) / LADO;
    o.vy0 = (double)y0 / LADO, o.vy1 = (double)(y0 + h) / LADO;
    for (int k = 0; k < 2; k++) {
        if (k == 1) memcpy(antes, px, (size_t)w * (size_t)h * 4u);
        COMPROBAR(bp_render_page(d, 0, w, h, &o, px) == 0, "bp_render_page de una ventana");
    }
    COMPROBAR(memcmp(antes, px, (size_t)w * (size_t)h * 4u) == 0, "%s: la ventana cambia al repetirla", contenido);
    int malos = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int m = 0;
            for (int c = 0; c < 3; c++) {
                const int e = abs((int)px[4 * (y * w + x) + c] - (int)pagina[4 * ((y + y0) * LADO + x + x0) + c]);
                if (e > m) m = e;
            }
            if (m > *peor) *peor = m;
            malos += m > tope;
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return malos;
}

/* Copias iguales seguidas, y luego otras mayores: de la tercera que queda fuera ya no se mira qué tiene (bp_vt_quieto). Con otro formulario
 * entre cada dos, en la esquina de arriba a la derecha, se miran todas: las demás ventanas, igual. */
static void seguidas(void) {
    static const char *const matrices[] = {".3 0 0 .3 203 3", ".3 0 0 .3 213 13", ".3 0 0 .3 200 23", ".3 0 0 .3 190 9", "1 0 0 1 -150 -160", "1 0 0 1 -140 -170",
                                           ".95 0 0 .95 45.4 41.3", ".3 0 0 .3 3 203", ".3 0 0 .3 13 200", ".3 0 0 .3 23 203", ".95 0 0 .95 5.4 1.3"};
    static uint8_t px[2][VENTANA * VENTANA * 4];
    for (int forma = 0; forma < 3; forma++) {
        texto c[2] = {{0}, {0}};
        for (int j = 0; j < 2; j++) {
            for (size_t i = 0; i < sizeof matrices / sizeof matrices[0]; i++) {
                if (j) poner(&c[j], "%s", "q .1 0 0 .1 280 285 cm /M Do Q ");
                poner(&c[j], "q %s cm /%c Do Q ", matrices[i], "GDX"[forma]);
            }
        }
        for (int v = 0; v < N * N; v++) {
            if (v == N - 1) continue;
            for (int j = 0; j < 2; j++) {
                pdf p;
                bp_doc *d = documento(&p, c[j].b, 0);
                bp_render_opts o;
                memset(&o, 0, sizeof o);
                o.num_threads = 1;
                o.use_viewport = 1;
                o.vx0 = (double)(v % N) / N, o.vx1 = (double)(v % N + 1) / N;
                o.vy0 = (double)(v / N) / N, o.vy1 = (double)(v / N + 1) / N;
                COMPROBAR(bp_render_page(d, 0, VENTANA, VENTANA, &o, px[j]) == 0, "bp_render_page de una ventana");
                bp_close(d);
                pdf_liberar(&p);
            }
            COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "copias seguidas de /%c: la ventana %d no es la de mirarlas todas", "GDX"[forma], v);
        }
        free(c[0].b);
        free(c[1].b);
    }
}

int main(void) {
    static uint8_t pagina[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        const int memoria = strcmp(casos[i].que, "con poca memoria") == 0 ? 64 : 0; /* MiB; 0, lo de siempre */
        pdf p;
        bp_doc *d = documento(&p, casos[i].pagina, memoria);
        if (memoria) dibujar(d, 0, LADO, LADO, 1, pagina); /* la otra lo abre otra vez, con la de siempre */
        else dibujar_igual(d, 0, LADO, pagina);
        for (int k = 0; k < 2; k++) {
            dibujar(d, 0, LADO, LADO, 1, otra);
            COMPROBAR(memcmp(otra, pagina, sizeof otra) == 0, "%s: la pagina cambia al repetirla", casos[i].que);
        }
        bp_close(d);
        pdf_liberar(&p);
        /* La cadena, pasadas BP_VT_TROZOS repeticiones, va con la textura de la ventana y no con la de la página: casi igual. */
        const int tope = strcmp(casos[i].pagina, "/C Do") == 0 ? 8 : memoria ? 12 : TOPE;
        int malos = 0, peor = 0;
        for (int k = 0; k < N * N; k++) {
            malos += ventana(casos[i].pagina, pagina, k % N * VENTANA, k / N * VENTANA, VENTANA, VENTANA, k & 1 ? 4 : 1, memoria, tope, &peor);
        }
        malos += ventana(casos[i].pagina, pagina, 0, 430, LADO, 90, 1, memoria, tope, &peor);
        if (tope == TOPE) malos += ventana(casos[i].pagina, pagina, 0, 240, 420, 180, 4, memoria, tope, &peor);
        COMPROBAR(malos == 0, "%s: %d pixeles de las ventanas no son los de la pagina, hasta %d niveles", casos[i].que, malos, peor);
    }
    for (size_t i = 0; i < sizeof parejas / sizeof parejas[0]; i++) {
        pdf p, q;
        bp_doc *d = documento(&p, parejas[i].con, 0), *e = documento(&q, parejas[i].sin, 0);
        dibujar_igual(d, 0, LADO, pagina);
        dibujar_igual(e, 0, LADO, otra);
        COMPROBAR(memcmp(otra, pagina, sizeof otra) == 0, "%s: la pagina no es la de sin repetir", parejas[i].que);
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    seguidas();
    return resultado("ventanas_formularios");
}
