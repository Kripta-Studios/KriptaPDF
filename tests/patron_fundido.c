/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los modos de fusión dentro de la celda de un patrón de mosaico (Kripta Studios; ISO 32000-1, 11.6.7): el
 * mosaico es un grupo de transparencia no aislado, así que lo que lleva la celda se funde con lo que hay debajo. Cada par
 * es la celda repetida con cm sobre la página (o dentro de un formulario con un grupo no aislado) y la celda como patrón,
 * con la rejilla en píxeles enteros y en fracciones. Sale con 0 si todo va bien. */
#include "pares.h"

/* Debajo, dos colores y el papel, que es transparente (11.4.7). */
#define PAGINA ".2 .6 .9 rg 0 0 100 40 re f .9 .8 .3 rg 20 30 60 50 re f "
#define CELDA_C "/MU gs .8 .5 .3 rg 5 5 40 30 re f /DI gs .4 .7 .2 rg 20 20 25 25 re f"
#define CELDA_LLENA "/MU gs .8 .5 .3 rg -1 -1 60 60 re f"
#define CELDA_INC "/MU gs 5 5 40 30 re f /ME gs 20 20 25 25 re f"
#define CELDA_FORM "/FM Do q 1 0 0 1 20 20 cm /ME gs /FM Do Q"
#define CELDA_PISA "/MU gs .9 .4 .4 rg 0 0 25 25 re f /DI gs .3 .5 .9 rg 25 0 25 25 re f /MU gs .5 .8 .5 rg 5 25 20 25 re f"

#define VECES(c) "q " c " Q q 1 0 0 1 50 0 cm " c " Q q 1 0 0 1 0 50 cm " c " Q q 1 0 0 1 50 50 cm " c " Q "
#define EN(x, y, c) "q 1 0 0 1 " x " " y " cm " c " Q "
#define FILA25(y, c) EN("-25", y, c) EN("0", y, c) EN("25", y, c) EN("50", y, c) EN("75", y, c)
#define VECES25(c) FILA25("-25", c) FILA25("0", c) FILA25("25", c) FILA25("50", c) FILA25("75", c)
#define LLENA(n) "/Pattern cs /" n " scn 0 0 100 100 re f"

#define EGS "/ExtGState << /MU << /BM /Multiply >> /DI << /BM [/Difference] >> /ME << /BM /Multiply /ca .5 >>" \
    " /A << /ca .4 >> /AM << /ca .7 /BM /Multiply >> >> "
#define FORMA " /XObject << /FM 3 0 R /GN 4 0 R /GA 5 0 R /M 12 0 R >> "
#define RES EGS FORMA "/ColorSpace << /Inc [/Pattern /DeviceRGB] >> "
#define MOSAICO(pt, lado, paso) "/Type /Pattern /PatternType 1 /PaintType " pt " /TilingType 1 /BBox [0 0 " lado " " lado "]" \
    " /XStep " paso " /YStep " paso " /Resources << " RES "/Pattern << /P 6 0 R >> >>"

static const par_objeto objetos[] = {
    {"/Type /XObject /Subtype /Form /BBox [0 0 30 30] /Resources << " EGS " >>", "/MU gs .3 .9 .6 rg 2 2 20 20 re f"},
    {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >> /Resources << " EGS " >>", VECES(CELDA_C)},
    {"/Type /XObject /Subtype /Form /BBox [0 0 50 50] /Group << /S /Transparency /I true >> /Resources << " EGS " >>", CELDA_C},
    {MOSAICO("1", "50", "50"), CELDA_C},
    {MOSAICO("1", "50", "50"), CELDA_LLENA},
    {MOSAICO("2", "50", "50"), CELDA_INC},
    {MOSAICO("1", "50", "50"), CELDA_FORM},
    {MOSAICO("1", "50", "25"), CELDA_PISA},
    {MOSAICO("1", "50", "50"), "/Pattern cs /P scn 0 0 50 50 re f"},
    {"/Type /XObject /Subtype /Image /ImageMask true /Width 2 /Height 2 /BitsPerComponent 1", "\x40\x80"},
    {MOSAICO("1", "50", "50"), "/GA Do"},
};

/* A 200 px la celda mide 100 justos y todo es exacto; a 225, 112,5: los bordes van por muestras. */
static const par pares[] = {
    {"celda entera", PAGINA VECES(CELDA_C), PAGINA LLENA("P"), 200, 1},
    {"con fracciones", PAGINA VECES(CELDA_C), PAGINA LLENA("P"), 225, 40},
    {"sin juntas", PAGINA "/MU gs .8 .5 .3 rg 0 0 100 100 re f", PAGINA LLENA("LL"), 225, 1},
    {"incolora", PAGINA ".6 .7 .2 rg " VECES(CELDA_INC), PAGINA "/Inc cs .6 .7 .2 /INC scn 0 0 100 100 re f", 200, 1},
    {"formularios en la celda", PAGINA VECES(CELDA_FORM), PAGINA LLENA("FO"), 200, 1},
    {"celdas que se pisan", PAGINA VECES25(CELDA_PISA), PAGINA LLENA("PI"), 200, 1},
    {"un mosaico dentro de otro", PAGINA VECES(CELDA_C), PAGINA LLENA("PP"), 200, 1},
    {"con alfa al usarla", PAGINA "/A gs /GN Do", PAGINA "/A gs " LLENA("P"), 200, 1},
    {"con alfa y un modo al usarla", PAGINA "/AM gs /GN Do", PAGINA "/AM gs " LLENA("P"), 200, 1},
    {"a través de una plantilla", PAGINA "q 10 50 40 40 re 50 10 40 40 re W n " VECES(CELDA_C) "Q",
     PAGINA "/Pattern cs /P scn 80 0 0 80 10 10 cm /M Do", 200, 1},
    {"en un trazo", PAGINA "q 10 40 80 20 re W n " VECES(CELDA_C) "Q", PAGINA "/Pattern CS /P SCN 20 w 10 50 m 90 50 l S", 200, 1},
    {"un grupo aislado no ve lo de debajo", PAGINA VECES("/GA Do"), PAGINA LLENA("AI"), 200, 12}, /* los bordes */
};

/* Añadir recursos que no se usan no debe alterar la cobertura de los bordes, tampoco
 * dentro de otro patrón. Un nombre escapado o separado de gs por un comentario sí cuenta. */
static void estados_de_celda(void) {
    const char *dibujo = "/Velo gs .12 .5 .8 rg .8 .6 5.2 7.3 re f";
    const char *dentro = "/Pattern cs /Hijo scn 0 0 9 9 re f";
    const char *tinta = "/Tinta gs .25 .5 1 rg 0 0 9 9 re f";
    const char *celda = "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 9 9] /XStep 9 /YStep 9 ";
    const char *estados = "/Velo << /ca .45 >> /Tinta << /BM /Multiply >>";
    char dic[5][256];
    snprintf(dic[0], sizeof(dic[0]), "%s/Resources << /ExtGState << /Velo << /ca .45 >> >> >>", celda);
    snprintf(dic[1], sizeof(dic[1]), "%s/Resources << /ExtGState << %s >> >>", celda, estados);
    for (int i = 0; i < 3; i++)
        snprintf(dic[2 + i], sizeof(dic[2 + i]), "%s/Resources << /Pattern << /Hijo %d 0 R >> >>", celda, 3 + i);
    const par_objeto celdas[] = {
        {dic[0], dibujo}, {dic[1], dibujo}, {dic[1], tinta}, {dic[2], dentro}, {dic[3], dentro}, {dic[4], dentro},
        {dic[1], "/T#69nta % un comentario\ngs .25 .5 1 rg 0 0 9 9 re f"},
    };
    const par casos[] = {
        {"estado sin uso", PAGINA LLENA("A"), PAGINA LLENA("B"), 256, 0},
        {"estado sin uso en la hija", PAGINA LLENA("C"), PAGINA LLENA("D"), 256, 0},
        {"modo de la hija", PAGINA LLENA("M"), PAGINA LLENA("N"), 200, 1},
        {"nombre con escape", PAGINA LLENA("M"), PAGINA LLENA("E"), 200, 0},
    };
    pares_correr("estados de la celda", "/Pattern << /A 3 0 R /B 4 0 R /M 5 0 R /C 6 0 R /D 7 0 R /N 8 0 R /E 9 0 R >>",
                 celdas, sizeof(celdas) / sizeof(celdas[0]), casos, sizeof(casos) / sizeof(casos[0]));
}

/* Dentro de un knockout, una sola celda con opacidad y un segundo estado que no se usa.
 * La rejilla no cae en píxeles enteros. Comprobar también las franjas tras pintar la página. */
static void franjas_de_grupo(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 256 256] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>");
    pdf_contenido(&p, "1 .5 0 rg 0 0 256 256 re f /F Do");
    const char *grupo = "1 0 0 rg 0 0 256 256 re f /Pattern cs /P scn 32 56 192 144 re f";
    pdf_flujo(&p, grupo, strlen(grupo), "/Type /XObject /Subtype /Form /BBox [0 0 256 256] /Group << /S /Transparency /K true >> "
              "/Resources << /Pattern << /P 6 0 R >> >>");
    const char *celda = "/T gs .25 .5 1 rg 0 0 9.225 16 re f";
    texto z = zlib_sin_comprimir(celda, strlen(celda));
    pdf_flujo(&p, z.b, z.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 16 16] /XStep 16 /YStep 16 "
              "/Matrix [1.01 0 0 1.01 1.3 2.1] /Filter /FlateDecode /Resources << /ExtGState << /T << /ca .5 >> /Otro << /BM /Darken >> >> >>");
    free(z.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    comprobar_ventanas(d, 0, 256, 64);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    estados_de_celda();
    franjas_de_grupo();
    pares_correr("patron_fundido", RES "/Pattern << /P 6 0 R /LL 7 0 R /INC 8 0 R /FO 9 0 R /PI 10 0 R /PP 11 0 R /AI 13 0 R >>",
                 objetos, sizeof(objetos) / sizeof(objetos[0]), pares, sizeof(pares) / sizeof(pares[0]));
    return fallos != 0;
}
