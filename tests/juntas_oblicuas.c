/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los bordes oblicuos que se tocan (Kripta Studios; kripta_imagen_borde.inc y kripta_relleno_junta.inc). Una imagen
 * girada de un color tiene que verse como su paralelogramo relleno, también partida en piezas, unas en la página, otras con su
 * recorte y otras en un formulario; las finas y las separadas pesan lo que miden. Entre dos rellenos que comparten un lado no
 * asoma el fondo, y lo que se pinta entre uno y otro no se pierde. Todo, igual con 1 y con 8 hilos, y también
 * en un contenido de más de 16 MiB comprimidos, que se pinta por bandas. Sale con 0 si va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200 };

#define IMAGEN "BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI "
#define PLANTILLA "BI /W 1 /H 1 /IM true /F /AHx ID 00> EI "
#define AZUL "0.1 0.3 0.8 rg "
#define ROJO "0.9 0.2 0.1 rg "
#define FONDO "0.2 0.9 0.4 rg 0 0 200 200 re f "
#define MARCO "0.94 0.342 -0.342 0.94 60 30 cm " /* 20 grados */
#define CELDAS "0 0 40 40 re 41 0 40 40 re "
#define DENTRO(x) "q 0.94 0.342 -0.342 0.94 60 30 cm " x "Q "

/* Con relleno, delante del contenido van tantos bytes de comentario, sin comprimir. */
static bp_doc *documento(pdf *q, const char *contenido, size_t relleno) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources <<"
                   " /XObject << /F 5 0 R /G 6 0 R /H 8 0 R /M 9 0 R /N 12 0 R /R 13 0 R /T 14 0 R >>"
                   " /ExtGState << /A << /ca 0.5 >> >> /Shading << /S 7 0 R >> /Pattern << /P 11 0 R >> >> >>", LADO, LADO);
    if (relleno) {
        texto c = {0};
        hacer_sitio(&c, relleno + 2);
        c.b[c.n++] = '%';
        memset(c.b + c.n, '.', relleno);
        c.n += relleno;
        c.b[c.n++] = '\n';
        poner(&c, "%s", contenido);
        texto z = zlib_sin_comprimir(c.b, c.n);
        pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
        free(c.b);
        free(z.b);
    } else {
        pdf_contenido(&p, contenido);
    }
    pdf_flujo(&p, IMAGEN, sizeof IMAGEN - 1, "/Type /XObject /Subtype /Form /BBox [-1 -1 2 2]");
    static const char tapa[] = "0 g 10 21 60 2 re f";
    pdf_flujo(&p, tapa, sizeof tapa - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 1 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [0] /N 1 >> >>");
    static const char franjas[] = ROJO "0 0 80 25 re f " AZUL "0 25 80 25 re f";
    pdf_flujo(&p, franjas, sizeof franjas - 1, "/Type /XObject /Subtype /Form /BBox [-9 -9 99 99] /Group << /S /Transparency /K true >>");
    pdf_flujo(&p, "\032\115\314", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8 /SMask 10 0 R");
    pdf_flujo(&p, "\200", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8");
    pdf_objeto(&p, "<< /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1 0] /Extend [true true]"
                   " /Function << /FunctionType 2 /Domain [0 1] /C0 [0.102 0.302 0.8] /C1 [0.102 0.302 0.8] /N 1 >> >> >>");
    pdf_flujo(&p, IMAGEN, sizeof IMAGEN - 1, "/Type /XObject /Subtype /Form /BBox [-1 -1 2 2] /Group << /S /Transparency >>"
                                             " /Resources << /ExtGState << /U << /BM /Multiply >> >> >>");
    static const char recortada[] = "0 0 1 1 re W n " IMAGEN;
    pdf_flujo(&p, recortada, sizeof recortada - 1, "/Type /XObject /Subtype /Form /BBox [-1 -1 2 2]");
    pdf_flujo(&p, recortada, sizeof recortada - 1, "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Group << /S /Transparency >>"
                                                   " /Resources << /ExtGState << /U << /BM /Multiply >> >> >>");
    pdf_acabar(&p);
    *q = p;
    return pdf_abrir(q);
}

static void dibujar_contenido(const char *contenido, uint8_t *px) {
    pdf p;
    bp_doc *d = documento(&p, contenido, 0);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* La mayor diferencia entre los dos contenidos y cuántos píxeles pasan de tope niveles. */
static int comparar(const char *a, const char *b, int tope, int *peor) {
    static uint8_t A[LADO * LADO * 4], B[LADO * LADO * 4];
    dibujar_contenido(a, A);
    dibujar_contenido(b, B);
    int n = 0;
    *peor = 0;
    for (int i = 0; i < LADO * LADO; i++) {
        int m = 0;
        for (int c = 0; c < 3; c++) {
            const int d = abs(A[4 * i + c] - B[4 * i + c]);
            if (d > m) m = d;
        }
        if (m > *peor) *peor = m;
        n += m > tope;
    }
    return n;
}

/* La tinta de una página en blanco y azul, en píxeles. */
static double tinta(const char *contenido) {
    static uint8_t A[LADO * LADO * 4];
    double s = 0.0;
    dibujar_contenido(contenido, A);
    for (int i = 0; i < LADO * LADO; i++) s += (255 - A[4 * i]) / (255.0 - 26.0);
    return s;
}

/* La pieza (i, j) de un mosaico de nx por ny en la caja de ancho por alto, pintada como diga como. */
static void mosaico(texto *t, int nx, int ny, double ancho, double alto, const char *const *como, int cuantos) {
    for (int k = 0; k < nx * ny; k++) {
        const int i = k % nx, j = k / nx;
        poner(t, "q %.5f 0 0 %.5f %.5f %.5f cm %sQ ", ancho / nx, alto / ny, i * ancho / nx, j * alto / ny, como[(i + j) % cuantos]);
    }
}

/* El mismo contenido, corto y largo: los mismos píxeles con cualquier número de hilos. */
static void comprobar_largo(const char *que, const char *contenido) {
    enum { GRANDE = 700 };
    static uint8_t corto[GRANDE * GRANDE * 4], px[GRANDE * GRANDE * 4];
    static const int hilos[] = {1, 4, 8}, lados[] = {LADO, GRANDE};
    pdf p, q;
    bp_doc *d = documento(&p, contenido, 0), *e = documento(&q, contenido, (size_t)17 << 20);
    for (size_t l = 0; l < sizeof lados / sizeof lados[0]; l++) {
        const int n = lados[l];
        dibujar(d, 0, n, n, 1, corto);
        for (size_t h = 0; h < sizeof hilos / sizeof hilos[0]; h++) {
            int distintos = 0;
            dibujar(e, 0, n, n, hilos[h], px);
            for (int k = 0; k < n * n; k++) distintos += memcmp(px + 4 * k, corto + 4 * k, 4) != 0;
            COMPROBAR(distintos == 0, "%s en un contenido largo a %d, %d hilos: %d píxeles distintos", que, n, hilos[h], distintos);
        }
    }
    bp_close(d);
    bp_close(e);
    pdf_liberar(&p);
    pdf_liberar(&q);
}

/* Dos formularios contiguos, cada uno con su imagen, más grandes que una textura: con 8 hilos se graban en un lienzo, si la página no
 * lleva nada más. Con la /BBox ancha son como un relleno; con la justa, el borde es de ella. */
static void comprobar_grandes(void) {
    enum { GRANDE = 1700 };
    static uint8_t px[3][GRANDE * GRANDE * 4];
    static const char *const bbox[] = {"-1 -1 2 2", "0 0 1 1", "-1 -1 2 2"};
    /* el tercero, sin imágenes: dos recortes en triángulo que se tocan */
    static const char *const que[] = {"/I Do", "/I Do", AZUL "q 0 0 m 1 0 l 1 1 l h W n -1 -1 3 3 re f Q 0 0 m 1 1 l 0 1 l h W n -1 -1 3 3 re f"};
    for (int f = 0; f < 3; f++) {
        pdf p = {0}, q;
        pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>", LADO, LADO);
        pdf_contenido(&p, FONDO DENTRO("q 125 0 0 130 -60 5 cm /F Do Q 125 0 0 130 65 5 cm /F Do "));
        pdf_flujo(&p, que[f], strlen(que[f]), "/Type /XObject /Subtype /Form /BBox [%s] /Resources << /XObject << /I 6 0 R >> >>", bbox[f]);
        pdf_flujo(&p, "\032\115\314", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p), *e = documento(&q, FONDO DENTRO(AZUL "-60 5 250 130 re f "), 0);
        dibujar(d, 0, GRANDE, GRANDE, 1, px[0]);
        dibujar(d, 0, GRANDE, GRANDE, 8, px[1]);
        dibujar(e, 0, GRANDE, GRANDE, 1, px[2]);
        int hilos = 0, mal = 0;
        for (int k = 0; k < GRANDE * GRANDE * 4; k++) hilos += px[0][k] != px[1][k], mal += abs(px[0][k] - px[2][k]) > 4;
        COMPROBAR(hilos == 0, "formularios grandes con la /BBox [%s] y %.5s: %d valores distintos con 8 hilos", bbox[f], que[f], hilos);
        COMPROBAR(f == 1 || mal == 0, "formularios grandes con la /BBox [%s]: %d valores distintos de un relleno", bbox[f], mal);
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
}

/* La copia puesta justo en su lienzo se compone con los bordes de su recorte; la movida guarda una textura del mismo tamaño, que a
 * la primera no le vale: la página dibujada otra vez, o después de otra, tiene que salir igual. */
static void comprobar_copias(void) {
    static const char hoja[] = "q 20 20 m 180 60 l 160 250 l 40 230 l h W n 1 0 0 rg 0 0 204 288 re f Q";
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 204 288] /Contents %d 0 R /Resources << /XObject << /F 5 0 R >> >> >>", 6 + i);
    pdf_flujo(&p, hoja, sizeof hoja - 1, "/Type /XObject /Subtype /Form /BBox [0 0 204 288]");
    pdf_contenido(&p, "/F Do /F Do q 1 0 0 1 3 2 cm /F Do Q");
    pdf_contenido(&p, "/F Do");
    pdf_acabar(&p);
    enum { W = 408, H = 576, BYTES = W * H * 4 };
    uint8_t *una = malloc(BYTES), *otra = malloc(BYTES);
    if (!una || !otra) exit(2);
    for (int pagina = 0; pagina < 2; pagina++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, pagina, W, H, 1, una);
        bp_close(d);
        d = pdf_abrir(&p);
        for (int k = 0; k < 4; k++) {
            dibujar(d, 0, W, H, k % 2 ? 8 : 1, otra);
            dibujar(d, pagina, W, H, k < 2 ? 1 : 8, otra);
            COMPROBAR(memcmp(una, otra, BYTES) == 0, "copias de un formulario: la página %d cambia después de dibujar la 1", pagina + 1);
        }
        bp_close(d);
    }
    free(una);
    free(otra);
    pdf_liberar(&p);
}

int main(void) {
    comprobar_grandes();
    static const struct { const char *que, *a, *b; } iguales[] = {
        {"imagen girada", DENTRO("100 0 0 80 0 0 cm " IMAGEN), DENTRO(AZUL "0 0 100 80 re f ")},
        {"imagen girada, translúcida", DENTRO("/A gs 100 0 0 80 0 0 cm " IMAGEN), DENTRO("/A gs " AZUL "0 0 100 80 re f ")},
        {"plantilla girada", FONDO DENTRO(AZUL "100 0 0 80 0 0 cm " PLANTILLA), FONDO DENTRO(AZUL "0 0 100 80 re f ")},
        {"imagen girada con máscara", FONDO DENTRO("100 0 0 80 0 0 cm /M Do "), FONDO DENTRO("/A gs " AZUL "0 0 100 80 re f ")},
        {"imagen sesgada y volteada", "q 90 20 30 -70 40 120 cm " IMAGEN "Q ", AZUL "40 120 m 130 140 l 160 70 l 70 50 l f "},
        {"imagen recortada con su cuadro", FONDO DENTRO("100 0 0 80 0 0 cm 0 0 1 1 re W n " IMAGEN), FONDO DENTRO(AZUL "0 0 100 80 re f ")},
        {"imagen recortada a la mitad", FONDO DENTRO("100 0 0 80 0 0 cm 0 0 .5 1 re W n " IMAGEN), FONDO DENTRO(AZUL "0 0 50 80 re f ")},
        {"imagen en un recorte recto", FONDO "q 70 0 60 200 re W n " DENTRO("100 0 0 80 0 0 cm " IMAGEN) "Q ",
         FONDO "q 70 0 60 200 re W n " DENTRO(AZUL "0 0 100 80 re f ") "Q "},
        {"imagen en un formulario", FONDO DENTRO("100 0 0 80 0 0 cm /F Do "), FONDO DENTRO(AZUL "0 0 100 80 re f ")},
        {"la misma imagen tres veces", DENTRO("100 0 0 80 0 0 cm " IMAGEN IMAGEN IMAGEN), DENTRO(AZUL "0 0 100 80 re f ")},
        {"imagen que se sale de la página", "q 200 90 -80 150 -40 -30 cm " IMAGEN "Q ", AZUL "-40 -30 m 160 60 l 80 210 l -120 120 l f "},
        {"imagen fuera del recorte, pegada a él", FONDO DENTRO("0 0 100 40 re W n 100 0 0 40 0 40 cm " IMAGEN), FONDO},
        {"imagen con su cuadro, fuera del recorte", FONDO DENTRO("0 0 100 40 re W n 100 0 0 40 0 40 cm 0 0 1 1 re W n " IMAGEN), FONDO},
        {"imagen de un formulario, fuera del recorte", FONDO DENTRO("0 0 100 40 re W n 100 0 0 40 0 40 cm /F Do "), FONDO},
        {"línea dentro del recorte", FONDO DENTRO("0 0 100 6 re W n 90 0 0 3 5 2 cm " IMAGEN), FONDO DENTRO(AZUL "5 2 90 3 re f ")},
        {"imagen metida en su marco", FONDO DENTRO("0 0 100 80 re W n 98 0 0 78 1 1 cm " IMAGEN), FONDO DENTRO(AZUL "1 1 98 78 re f ")},
        {"plantilla con patrón", FONDO DENTRO("/Pattern cs /P scn 100 0 0 80 0 0 cm " PLANTILLA), FONDO DENTRO(AZUL "0 0 100 80 re f ")},
        /* a A + (1 - a) B: B por debajo de A. Los demás bordes quedan fuera de la página, para que no cuenten dos veces. */
        {"dos franjas", FONDO DENTRO(ROJO "-300 -300 700 325 re f " AZUL "-300 25 700 25 re f "),
         FONDO DENTRO(AZUL "-300 -300 700 350 re f " ROJO "-300 -300 700 325 re f ")},
        {"tres franjas, la última en medio", FONDO DENTRO(ROJO "-300 -300 700 325 re f " AZUL "-300 25 700 25 re f 0 g -300 50 700 25 re f "),
         FONDO DENTRO("0 g -300 -300 700 375 re f " AZUL "-300 -300 700 350 re f " ROJO "-300 -300 700 325 re f ")},
        {"dos franjas escritas al revés", FONDO DENTRO(ROJO "-300 25 m 400 25 l 400 -300 l -300 -300 l f " AZUL "400 50 m -300 50 l -300 25 l 400 25 l h f* "),
         FONDO DENTRO(AZUL "-300 -300 700 350 re f " ROJO "-300 -300 700 325 re f ")},
        {"dos franjas en un recorte", FONDO "q 50 40 80 90 re W n " DENTRO(ROJO "-300 -300 700 325 re f " AZUL "-300 25 700 25 re f ") "Q ",
         FONDO "q 50 40 80 90 re W n " DENTRO(AZUL "-300 -300 700 350 re f " ROJO "-300 -300 700 325 re f ") "Q "},
        {"dos franjas, cada una con su q", FONDO "q " DENTRO(ROJO "-300 -300 700 325 re f ") DENTRO(AZUL "-300 25 700 25 re f ") "Q ",
         FONDO DENTRO(AZUL "-300 -300 700 350 re f " ROJO "-300 -300 700 325 re f ")},
        {"la segunda franja, fuera del recorte de la primera", FONDO DENTRO(AZUL "q 0 0 40 200 re W n 0 -300 80 325 re f Q -300 25 700 25 re f "),
         FONDO DENTRO(AZUL "q 0 0 40 200 re W n 0 -300 80 325 re f Q q 0 0 m W n Q -300 25 700 25 re f ")},
        {"dos franjas del mismo color", FONDO DENTRO(AZUL "-300 0 700 25 re f -300 25 700 25 re f "), FONDO DENTRO(AZUL "-300 0 700 50 re f ")},
    };
    int peor, n;
    for (size_t i = 0; i < sizeof iguales / sizeof iguales[0]; i++) {
        n = comparar(iguales[i].a, iguales[i].b, 4, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d niveles", iguales[i].que, n, peor);
    }

    /* Dos celdas separadas por un punto en el mismo recorte: ninguna imagen se mete en la de al lado. */
#define CELDA_2 ROJO "40 0 0 40 41 0 cm "
    static const struct { const char *que, *a; } celdas[] = {
        {"dos imágenes en una rejilla", FONDO DENTRO(CELDAS "W n q 40 0 0 40 0 0 cm " IMAGEN "Q " CELDA_2 PLANTILLA)},
        {"dos imágenes en una rejilla, cada una con su recorte",
         FONDO DENTRO(CELDAS "W n q 40 0 0 40 0 0 cm 0 0 1 1 re W n 2 0 0 2 -.5 -.5 cm " IMAGEN "Q " CELDA_2 "0 0 1 1 re W n 2 0 0 2 -.5 -.5 cm " PLANTILLA)},
    };
    for (size_t i = 0; i < sizeof celdas / sizeof celdas[0]; i++) {
        n = comparar(celdas[i].a, FONDO DENTRO(AZUL "0 0 40 40 re f " ROJO "41 0 40 40 re f "), 12, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d niveles", celdas[i].que, n, peor);
    }

    /* Lo que se pinta encima de la primera franja, a dos puntos de la junta, sigue ahí después de la segunda. Con las dos del color
     * del fondo, la junta no se ve y solo queda eso. */
#define FRANJA_1 AZUL "0 0 200 200 re f " MARCO "0 0 80 25 re f "
#define FRANJA_2 AZUL "0 25 80 25 re f "
    static const struct { const char *que, *pinta; } entre[] = {
        {"un trazo", "0 G 2 w 10 22 m 70 22 l S "},
        {"un relleno", "0 g 10 21 60 2 re f "},
        {"un relleno y trazo", "0 g 0 G 10 21 60 2 re B "},
        {"una imagen", "q 60 0 0 2 10 21 cm " IMAGEN "Q "},
        {"un sombreado", "q 10 21 60 2 re W n /S sh Q "},
        {"un formulario", "/G Do "},
        {"un punto", "0 g 40 22 .5 .5 re f "},
        {"rellenos en un recorte", "q 10 21 60 2 re W n 0 g 0 0 80 25 re f Q "},
        {"un trazo del mismo cuadro", "0 G 4 w 0 0 80 25 re S "},
    };
    for (size_t i = 0; i < sizeof entre / sizeof entre[0]; i++) {
        char a[1024], b[1024];
        snprintf(a, sizeof a, "q " FRANJA_1 "%s" FRANJA_2 "Q", entre[i].pinta);
        /* en b, un recorte vacío corta la serie: la franja 2 se pinta sola */
        snprintf(b, sizeof b, "q " FRANJA_1 "%s0 0 m W n Q " DENTRO(FRANJA_2), entre[i].pinta);
        n = comparar(a, b, 1, &peor);
        COMPROBAR(n == 0, "%s entre dos franjas: %d píxeles distintos, el peor por %d niveles", entre[i].que, n, peor);
    }
    /* Donde la junta cruza el borde de un recorte que no es de ejes, el repaso no cuenta más veces su cobertura. */
#define CURVO "-40 -60 m 150 -50 150 90 70 95 c 0 100 -30 60 -40 -60 c "
#define DOS_AZULES AZUL "-300 -300 700 325 re f -300 25 700 300 re f "
    static const struct { const char *que, *recorte; } cruzan[] = {
        {"curvo", CURVO}, {"girado", "3 4 91 63 re "}, {"de lados oblicuos", "-20 -30 m 120 10 l 60 90 l h "},
        {"de tres piezas", "10 -9 m 30 -9 l 40 70 l h 50 -9 m 70 -9 l 60 70 l h 80 -9 m 95 -9 l 97 70 l h "},
    };
    for (size_t i = 0; i < sizeof cruzan / sizeof cruzan[0]; i++) {
        char a[1024], b[1024];
        snprintf(a, sizeof a, FONDO DENTRO("%sW n " DOS_AZULES), cruzan[i].recorte);
        snprintf(b, sizeof b, FONDO DENTRO(AZUL "%sf "), cruzan[i].recorte);
        n = comparar(a, b, 4, &peor);
        COMPROBAR(n == 0, "dos franjas en un recorte %s: %d píxeles distintos, el peor por %d niveles", cruzan[i].que, n, peor);
    }
    /* En los extremos de la junta, a menos de cuatro píxeles, cada una sigue con su borde. */
    n = comparar(FONDO DENTRO(AZUL "0 0 80 25 re f 0 25 80 25 re f "), FONDO DENTRO(AZUL "0 0 80 50 re f "), 4, &peor);
    COMPROBAR(n <= 12, "los extremos de una junta: %d píxeles distintos, el peor por %d niveles", n, peor);
    /* En un grupo knockout cada franja sustituye a lo de debajo: sin arreglo, pero sin color ajeno. */
    n = comparar(FONDO DENTRO("/H Do "), FONDO DENTRO(AZUL "0 0 80 50 re f " ROJO "0 0 80 25 re f "), 130, &peor);
    COMPROBAR(n == 0, "franjas en un grupo knockout: %d píxeles distintos, el peor por %d niveles", n, peor);

    /* Mosaicos: por dentro no asoma nada y por fuera es el paralelogramo entero. */
    static const char *const sola[] = {IMAGEN}, *const recortada[] = {"0 0 1 1 re W n " IMAGEN},
        *const mezcla[] = {IMAGEN, ("0 0 1 1 re W n " IMAGEN), IMAGEN}, *const una_vez[] = {"/F Do ", IMAGEN, IMAGEN},
        *const formulario[] = {IMAGEN, "0 0 1 1 re W n /F Do "}, *const grupo[] = {IMAGEN, "0 0 1 1 re W n /N Do "},
        *const doble[] = {"0 0 1 1 re W n /R Do "}, *const doble_grupo[] = {"0 0 1 1 re W n /T Do "},
        *const doble_mezcla[] = {IMAGEN, "0 0 1 1 re W n /R Do "}, *const patron[] = {IMAGEN, "/Pattern cs /P scn " PLANTILLA};
    static const struct { const char *que; int nx, ny; const char *const *como; int cuantos; } mosaicos[] = {
        {"8 x 6", 8, 6, sola, 1}, {"8 x 6 recortadas", 8, 6, recortada, 1}, {"8 x 6 mezcladas", 8, 6, mezcla, 3},
        {"tiras mezcladas", 1, 16, mezcla, 3}, {"tres, una en un formulario", 3, 1, una_vez, 3}, {"60 x 60", 60, 60, sola, 1},
        {"700 x 5", 700, 5, sola, 1}, {"tiras, unas en un formulario recortado", 1, 6, formulario, 2},
        {"tiras, unas con un patrón", 1, 6, patron, 2}, {"tiras, unas en un grupo que funde", 1, 6, grupo, 2},
        /* el mismo cuadro recorta fuera y dentro del formulario, y en el grupo es también su /BBox: que no cuente dos veces */
        {"tiras recortadas fuera y dentro", 1, 6, doble, 1}, {"tiras recortadas fuera y dentro de un grupo", 1, 6, doble_grupo, 1},
        {"tiras, unas recortadas fuera y dentro", 1, 6, doble_mezcla, 2},
    };
    for (size_t i = 0; i < sizeof mosaicos / sizeof mosaicos[0]; i++) {
        texto t = {0};
        poner(&t, "%sq %s", FONDO, MARCO);
        mosaico(&t, mosaicos[i].nx, mosaicos[i].ny, 100.0, 80.0, mosaicos[i].como, mosaicos[i].cuantos);
        poner(&t, "Q");
        n = comparar((const char *)t.b, FONDO DENTRO(AZUL "0 0 100 80 re f "), 8, &peor);
        COMPROBAR(n == 0, "mosaico de %s: %d píxeles distintos, el peor por %d niveles", mosaicos[i].que, n, peor);
        if (mosaicos[i].nx == 60 || mosaicos[i].cuantos > 1) comprobar_largo(mosaicos[i].que, (const char *)t.b);
        free(t.b);
    }
    /* Casi rectas y de distinto ancho, como un escaneado enderezado: que ninguna deje un borde a medias que otra no completa. */
#define CASI "0 0 0 rg 20 20 152 170 re f q 1 0.000524 -0.000524 1 20.7 20.7 cm "
    texto t = {0};
    poner(&t, CASI);
    for (int k = 0; k < 8; k++) poner(&t, "q %d 0 0 40 %d %d cm %sQ ", k % 2 ? 20 : 130, k % 2 ? 130 : 0, k / 2 * 40, IMAGEN);
    poner(&t, "Q");
    n = comparar((const char *)t.b, CASI AZUL "0 0 150 160 re f Q ", 90, &peor);
    COMPROBAR(n == 0, "baldosas casi rectas: %d píxeles distintos, el peor por %d niveles", n, peor);
    free(t.b);
    /* El recorte sigue suave con la junta interrumpida. */
#define ROMBO FONDO "q 100 20 m 180 60 l 130 180 l 20 120 l h W n " DENTRO(ROJO "-300 -300 700 330 re f %s" AZUL "-300 30 700 300 re f ") "Q "
    char a[1024], b[1024];
    snprintf(a, sizeof a, ROMBO, "BT ET ");
    snprintf(b, sizeof b, ROMBO, "");
    n = comparar(a, b, 24, &peor);
    COMPROBAR(n <= 8, "dos franjas con BT ET en un recorte oblicuo: %d píxeles distintos, el peor por %d niveles", n, peor);

    t = (texto){0};
    poner(&t, "%sq %s", FONDO, MARCO);
    for (int k = 0; k < 12; k++) poner(&t, "%.2f %.2f 0.4 rg 0 %d 100 9 re f%s ", (k % 3) / 2.0, (k % 5) / 4.0, 9 * k, k % 2 ? "*" : "");
    poner(&t, "Q");
    comprobar_largo("doce franjas", (const char *)t.b);
    free(t.b);

    /* Finas y separadas: 40 líneas de 100 puntos de largo, de grosor g y cada paso. */
    static const double finas[][2] = {{0.2, 1.0}, {0.5, 1.4}, {0.3, 0.8}, {1.5, 2.0}};
    for (size_t i = 0; i < sizeof finas / sizeof finas[0]; i++) {
        texto t = {0};
        poner(&t, "q %s", MARCO);
        for (int k = 0; k < 40; k++) poner(&t, "q 100 0 0 %.3f 0 %.3f cm %sQ ", finas[i][0], k * finas[i][1], IMAGEN);
        poner(&t, "Q");
        const double hay = tinta((const char *)t.b), exacta = 40.0 * 100.0 * finas[i][0];
        COMPROBAR(fabs(hay - exacta) <= 0.02 * exacta, "líneas de %.1f cada %.1f: tinta %.0f, y es %.0f", finas[i][0], finas[i][1], hay, exacta);
        free(t.b);
    }
    comprobar_copias();
    return resultado("juntas_oblicuas");
}
