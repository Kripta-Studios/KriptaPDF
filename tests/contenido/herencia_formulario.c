/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de lo que hereda un Form XObject (Kripta Studios; ISO 32000-1, 8.10.1): su contenido empieza con el estado
 * gráfico de quien ejecuta Do, así que da lo mismo que escrito en su sitio. Cada formulario se llama también varias veces
 * con estados distintos, para que ninguna textura guardada sirva a otro. */
#include "pares.h"

#define CUADRO "10 10 40 40 re f"
#define LINEAS "8 60 m 60 90 l 92 60 l S"
#define TEXTO "BT 10 70 Td (Hola) Tj T* (que tal) Tj ET"
#define PROPIO "0 0.5 0 rg 5 5 20 20 re f q 1 0 1 rg 40 5 20 20 re f Q 70 5 20 20 re f"
#define PATRON "0 0 100 100 re f"

#define COLOR "0.8 0.1 0 rg 0 0.2 0.7 RG "
#define TRAZO COLOR "6 w 1 J 1 j [14 11] 4 d "
#define LETRA COLOR "/F 22 Tf 2 Tc 5 Tw 80 Tz 24 TL 3 Ts "

/* Un árbol: la rama llama dos veces a la hoja, con q/Q anidados, y la hoja trae sus propios recursos. */
#define HOJA(rg, RG, c) rg RG "q /E gs " LINEAS " q 0 .4 0 rg Q " c " Do Q 60 60 20 20 re f"
#define RAMA(a, b) "q q 0 0 1 RG q " a " Do Q Q 0.5 0 0 0.5 50 0 cm " b " Do Q 5 85 10 10 re f"
#define CUARTO(x, y, dentro) "q .5 0 0 .5 " x " " y " cm " dentro " Do Q "

/* Una página que anida más formularios de los que se dibujan (48), todos con estado heredado, no deja nada a la
 * siguiente. */
static void probar_tope(void) {
    enum { NIVELES = 60 };
    static char dic[NIVELES][128];
    par_objeto objetos[NIVELES];
    for (int i = 0; i < NIVELES; i++) {
        const bool ultimo = i + 1 == NIVELES;
        snprintf(dic[i], sizeof(dic[i]), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /F %d 0 R >> >>",
                 ultimo ? 3 : 4 + i);
        objetos[i] = (par_objeto){dic[i], ultimo ? CUADRO : CUADRO " /F Do"};
    }
    /* Se dibujan a, b, a y b, seguidas. Lo único heredado es el grosor, que se vería en las líneas de a. */
    static const par pares[] = {
        {"a detrás de b", CUADRO " " LINEAS, "9 w /F Do 1 w " LINEAS, 200, 1},
        {"otra página detrás de b", LINEAS, "1 w " LINEAS, 200, 0},
    };
    pares_correr("herencia_formulario, 60 niveles", "/XObject << /F 3 0 R >>", objetos, NIVELES, pares, 2);
}

/* Los n bytes de c, comprimidos y en hexadecimal: para /Filter [/ASCIIHexDecode /FlateDecode]. */
static char *en_hex(const char *c) {
    texto z = zlib_sin_comprimir(c, strlen(c)), h = {0};
    for (size_t i = 0; i < z.n; i++) poner(&h, "%02x", (unsigned)(uint8_t)z.b[i]);
    poner(&h, ">");
    free(z.b);
    return h.b;
}

/* Formularios comprimidos que heredan y se llaman unos a otros: cada uno se lee para saber qué hereda, y se dibuja lo que
 * lleva él, aunque antes se haya leído otro que al final no se dibuja, o uno que lo contiene. La rama se llama varias veces por página, con dos estados. */
static void probar_comprimidos(void) {
#define COMPRIMIDO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Filter [/ASCIIHexDecode /FlateDecode] /Resources << "
#define CLARO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << "
#define HIJOS(h, k, i) "/XObject << /H " h " 0 R /K " k " 0 R /I " i " 0 R >> >>"
#define TRONCO "/H Do q .5 0 0 .5 50 50 cm /K Do Q q 1 0 0 1 500 500 cm /K Do Q /I Do q .5 0 0 .5 0 50 cm /H Do Q " CUADRO
#define VERDE_ "0 .6 0 rg 0 0 1 RG 3 w "
    enum { N = 14 };
    static const char *const dic[N] = {
        /*  3 H  */ COMPRIMIDO ">>",
        /*  4 K  */ COMPRIMIDO ">> /Group << /S /Transparency /K true >>",
        /*  5 I  */ COMPRIMIDO "/XObject << /H 3 0 R >> >>",
        /*  6 O  */ COMPRIMIDO HIJOS("3", "4", "5"),
        /*  7 a 10, lo mismo con TRAZO dentro */ CLARO ">>", CLARO ">> /Group << /S /Transparency /K true >>",
        CLARO "/XObject << /H 7 0 R >> >>", CLARO HIJOS("7", "8", "9"),
        /* 11 a 14, con VERDE_ */ CLARO ">>", CLARO ">> /Group << /S /Transparency /K true >>",
        CLARO "/XObject << /H 11 0 R >> >>", CLARO HIJOS("11", "12", "13"),
        /* 15 S, 16 D */ CLARO ">>", CLARO ">> /Group << /S /Transparency /K true >>",
    };
#define PROPIO_S "1 0 0 rg " CUADRO
#define FORMA_I "q .4 0 0 .4 55 5 cm /H Do Q 45 45 8 8 re f"
    static const char *const datos[N] = {
        LINEAS, CUADRO " " LINEAS, FORMA_I, TRONCO,
        TRAZO LINEAS, TRAZO CUADRO " " LINEAS, TRAZO FORMA_I, TRAZO TRONCO,
        VERDE_ LINEAS, VERDE_ CUADRO " " LINEAS, VERDE_ FORMA_I, VERDE_ TRONCO,
        PROPIO_S, "0 .6 0 rg 60 60 30 30 re f",
    };
    par_objeto objetos[N];
    char *hex[4];
    for (int i = 0; i < N; i++) {
        if (i < 4) hex[i] = en_hex(datos[i]);
        objetos[i] = (par_objeto){dic[i], i < 4 ? hex[i] : datos[i]};
    }
    static const par pares[] = {
        {"rama comprimida", "/OT Do", "q " TRAZO "/O Do Q", 200, 0},
        {"repetida, con dos estados", CUARTO("0", "0", "/OT") CUARTO("50", "0", "/OV") CUARTO("0", "50", "/OT") CUARTO("50", "50", "/OV"),
         CUARTO("0", "0", TRAZO "/O") CUARTO("50", "0", VERDE_ "/O") CUARTO("0", "50", TRAZO "/O") CUARTO("50", "50", VERDE_ "/O"), 200, 0},
        /* La segunda vez S se lee, por si hereda el color, y sale de la textura de la primera: lo leído no es para D, que no
         * hereda nada y no se lee antes. */
        {"detrás de uno que ya tiene textura", "q .5 0 0 .5 0 0 cm " PROPIO_S " Q q .5 0 0 .5 50 0 cm " PROPIO_S " Q 0 .6 0 rg 60 60 30 30 re f",
         "q .5 0 0 .5 0 0 cm /S Do Q q .5 0 0 .5 50 0 cm 0 0 1 rg /S Do Q /D Do", 200, 2},
    };
    pares_correr("herencia_formulario, comprimidos",
                 "/XObject << /H 3 0 R /K 4 0 R /I 5 0 R /O 6 0 R /OT 10 0 R /OV 14 0 R /S 15 0 R /D 16 0 R >> /Pattern << /P << /PatternType 2 /Shading"
                 " << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 1 0] /Function << /FunctionType 2 /Domain [0 1] /N 1 >> >>"
                 " >> >>", objetos, N, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    for (int i = 0; i < 4; i++) free(hex[i]);
}

/* Sin /Group ni /Resources, los modos de fusión que pone el formulario son de los recursos de la página, y lo que pinta se
 * funde con ella. */
static void probar_fusion_heredada(void) {
#define FONDO_F "0.8 0.6 0.5 rg 0 0 100 100 re f "
#define FUNDE "/M gs 0 1 1 rg 10 10 50 50 re f 1 0 0 rg 40 40 50 50 re f"
#define NUEVE_VECES(x) x x x x x x x x x
#define NORMAL "1 1 0 rg 0 0 100 5 re f "
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", FUNDE},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", "/A gs " NORMAL},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >>"
         " /Resources << /ExtGState << /M << /BM /Multiply >> >> >>", FUNDE},
    };
    static const par pares[] = {
        {"una vez", FONDO_F FUNDE, FONDO_F "/F Do", 200, 1},
        /* El que solo pone /Normal no es un grupo, aunque la página tenga otros modos: no gasta el presupuesto del último. */
        {"después de otros que no funden", FONDO_F NORMAL "/T Do", FONDO_F NUEVE_VECES("/N Do ") "/T Do", 600, 0},
    };
    pares_correr("herencia_formulario, fusión heredada", "/XObject << /F 3 0 R /N 4 0 R /T 5 0 R >> /ExtGState << /A << /BM /Normal >> /M << /BM /Multiply >> >>",
                 objetos, 3, pares, 2);
}

/* En un formulario sin grupo de transparencia cada objeto se compone por separado (ISO 32000-1, 8.10.1 y 11.3).
 * El rojo y el azul se solapan y el trazo verde usa CA. El mismo formulario se vuelve a usar con otro modo y opacidad. */
static void probar_tintas(void) {
#define MARCAS "1 0 0 rg 10 10 80 80 re f 0 0 1 rg 20 20 60 60 re f 0 1 0 RG 8 w 40 20 m 40 80 l S"
#define FONDO "0.8 0.6 0.5 rg 0 0 100 100 re f 0 g 0 0 10 10 re f "
#define TINTE(modo, cuerpo) "q /" modo " gs " cuerpo " Q "
#define BANDA_ENTERA(x) "q " x " 0 25 100 re W n /M gs /F Do Q "
#define BANDA(x) "q " x " 0 25 100 re W n /M gs .96 0 0 .96 2 2 cm /F Do Q "
    static const char recursos[] = "/XObject << /F 3 0 R /H 4 0 R /G 5 0 R /O 6 0 R"
        " /Z 7 0 R /T 10 0 R >> /Shading << /D 8 0 R >> /ExtGState << "
        "/A << /ca .5 /CA .75 >> /M << /BM /Multiply /ca .5 /CA .75 >> /S << /BM /Screen /ca .5 /CA .75 >> "
        "/B << /BM /Multiply /ca .5 /CA .25 >> /C << /ca 0 /CA 1 >> /D << /ca 1 /CA 0 >>"
        " /X << /BM /Difference /ca .75 /CA .5 >> /L << /BM /Luminosity /ca .75 /CA .5 >>"
        " /K << /SMask << /S /Luminosity /G 9 0 R >> /ca .6 /CA .8 >> >>";
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
#define OCHO "1 0 0 rg 10 10 80 80 re f 0 .7 0 rg 15 15 70 70 re f 0 0 .6 rg 20 20 60 60 re f " \
             ".2 g 25 25 50 50 re f .6 g 30 30 40 40 re f .4 g 35 35 30 30 re f .3 g 40 40 20 20 re f " \
             "0 1 0 RG 8 w 40 20 m 40 80 l S"
#define SOMBRA "q 10 10 80 80 re W n /D sh Q /DeviceRGB CS 0 1 0 SCN 8 w 40 20 m 40 80 l S"
    static const par_objeto objetos[] = {
        {FORMULARIO "/Resources << >>", MARCAS},
        {FORMULARIO, MARCAS},
        {FORMULARIO "/Resources << >> /Group << /S /Transparency /I true >>", MARCAS},
        {FORMULARIO "/Resources << >>", OCHO},
        {FORMULARIO "/Resources << /Shading << /D 8 0 R >> >>", SOMBRA},
        {"/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] "
         "/Function << /FunctionType 2 /Domain [0 1] /C0 [.2 .3 .4] /C1 [.2 .3 .4] /N 1 >>", NULL},
        {FORMULARIO "/Resources << >> /Group << /S /Transparency /CS /DeviceGray >>", ".5 g 0 0 100 100 re f"},
        {FORMULARIO "/Resources << >>", "0 1 0 RG 8 w 40 20 m 40 80 l S"},
    };
    static const par pares[] = {
        {"Normal, dos opacidades", FONDO TINTE("A", MARCAS), FONDO TINTE("A", "/F Do"), 200, 1},
        {"Multiply, dos opacidades", FONDO TINTE("M", MARCAS), FONDO TINTE("M", "/F Do"), 200, 1},
        {"Screen, dos opacidades", FONDO TINTE("S", MARCAS), FONDO TINTE("S", "/F Do"), 200, 1},
        {"Difference", FONDO TINTE("X", MARCAS), FONDO TINTE("X", "/F Do"), 200, 1},
        {"Luminosity", FONDO TINTE("L", MARCAS), FONDO TINTE("L", "/F Do"), 200, 1},
        {"Máscara de luminancia", FONDO TINTE("K", MARCAS), FONDO TINTE("K", "/F Do"), 200, 2},
        {"Ocho objetos", FONDO TINTE("X", OCHO), FONDO TINTE("X", "/O Do"), 200, 1},
        {"Sombreado recortado y trazo", FONDO TINTE("X", SOMBRA), FONDO TINTE("X", "/Z Do"), 200, 1},
        {"Solo trazo", FONDO TINTE("C", "0 1 0 RG 8 w 40 20 m 40 80 l S"), FONDO TINTE("C", "/T Do"), 200, 1},
        {"Multiply, sin recursos", FONDO TINTE("M", MARCAS), FONDO TINTE("M", "/H Do"), 200, 1},
        {"Otra opacidad de trazo", FONDO TINTE("B", MARCAS), FONDO TINTE("B", "/F Do"), 200, 1},
        {"Relleno invisible", FONDO TINTE("C", MARCAS), FONDO TINTE("C", "/F Do"), 200, 1},
        {"Trazo invisible", FONDO TINTE("D", MARCAS), FONDO TINTE("D", "/F Do"), 200, 1},
        {"Grupo aislado, ca cero", FONDO, FONDO TINTE("C", "/G Do"), 200, 0},
        {"Más grande que la página", FONDO "1.2 0 0 1.2 -10 -10 cm " TINTE("M", MARCAS),
         FONDO "1.2 0 0 1.2 -10 -10 cm " TINTE("M", "/F Do"), 1100, 1},
        {"Recortes a escala de la página", FONDO BANDA_ENTERA("0") BANDA_ENTERA("25") BANDA_ENTERA("50") BANDA_ENTERA("75"),
         FONDO BANDA_ENTERA("75") BANDA_ENTERA("50") BANDA_ENTERA("25") BANDA_ENTERA("0"), 300, 0},
        {"Recortes disjuntos", FONDO BANDA("0") BANDA("25") BANDA("50") BANDA("75"),
         FONDO BANDA("75") BANDA("50") BANDA("25") BANDA("0"), 960, 0},
    };
    pares_correr("herencia_formulario, opacidad y fusión", recursos, objetos, 8, pares,
                 (int)(sizeof(pares) / sizeof(pares[0])));
    /* En estos recursos hay tantas combinaciones asociativas como objetos. La misma textura se vuelve
     * a usar en los recortes y hay que distinguir los modos de dos dibujos consecutivos. */
    static const char pocos[] = "/XObject << /F 3 0 R >> /ExtGState << "
        "/A << /ca .5 /CA .75 >> /M << /BM /Multiply /ca .5 /CA .75 >> /S << /BM /Screen /ca .5 /CA .75 >> >>";
    static const par fijos[] = {
        {"Normal", FONDO TINTE("A", MARCAS), FONDO TINTE("A", "/F Do"), 200, 1},
        {"Multiply", FONDO TINTE("M", MARCAS), FONDO TINTE("M", "/F Do"), 200, 1},
        {"Screen", FONDO TINTE("S", MARCAS), FONDO TINTE("S", "/F Do"), 200, 1},
        {"Dos modos", FONDO TINTE("M", MARCAS) TINTE("S", MARCAS),
         FONDO TINTE("M", "/F Do") TINTE("S", "/F Do"), 200, 1},
        {"Recortes a escala de la página", FONDO BANDA_ENTERA("0") BANDA_ENTERA("25") BANDA_ENTERA("50") BANDA_ENTERA("75"),
         FONDO BANDA_ENTERA("75") BANDA_ENTERA("50") BANDA_ENTERA("25") BANDA_ENTERA("0"), 300, 0},
        {"Recortes disjuntos", FONDO BANDA("0") BANDA("25") BANDA("50") BANDA("75"),
         FONDO BANDA("75") BANDA("50") BANDA("25") BANDA("0"), 960, 0},
    };
    pares_correr("herencia_formulario, opacidades constantes", pocos, objetos, 1, fijos,
                 (int)(sizeof(fijos) / sizeof(fijos[0])));
#undef OCHO
#undef SOMBRA
#undef FORMULARIO
#undef BANDA_ENTERA
#undef BANDA
#undef TINTE
#undef FONDO
#undef MARCAS
}

/* Lo mismo con formularios que no son unos pocos rellenos y trazos: nueve objetos, texto, gs, B, formularios anidados, una
 * imagen y un patrón de quien lo llama. Cada objeto se compone también por separado. */
static void probar_tintas_muchas(void) {
#define FONDO "0.8 0.6 0.5 rg 0 0 100 100 re f 0 g 0 0 10 10 re f "
#define TINTE(modo, cuerpo) "q /" modo " gs " cuerpo " Q "
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << "
#define ESTADOS "/ExtGState << /V << /LW 6 >> /A << /ca .5 /CA .75 >> /M << /BM /Multiply /ca .5 /CA .75 >>" \
                " /X << /BM /Difference /ca .75 /CA .5 >> /K << /SMask << /S /Luminosity /G 9 0 R >> /ca .6 /CA .8 >> >> "
#define LETRAS "/Font << /T << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >> "
#define NUEVE "1 0 0 rg 10 10 80 80 re f 0 .7 0 rg 15 15 70 70 re f 0 0 .6 rg 20 20 60 60 re f " \
              ".2 g 25 25 50 50 re f .6 g 30 30 40 40 re f .4 g 35 35 30 30 re f .3 g 40 40 20 20 re f " \
              ".9 g 45 45 10 10 re f 0 1 0 RG 8 w 40 20 m 40 80 l S"
#define ESCRITO "1 0 0 rg 10 10 80 80 re f 0 0 1 rg BT /T 60 Tf 15 30 Td (HO) Tj ET"
#define CON_GS "1 0 0 rg 10 10 80 80 re f /V gs 0 0 1 rg 0 1 0 RG 20 20 60 60 re f 40 20 m 40 80 l S"
#define CON_B "1 0 0 rg 0 0 1 RG 10 w 20 20 40 40 re B 0 1 0 rg 40 40 40 40 re B*"
#define FOTO "1 0 0 rg 10 10 80 80 re f q 50 0 0 50 25 25 cm /I Do Q"
#define TRAMA "20 20 60 60 re f 0 0 1 rg 40 40 50 50 re f"
    static const char recursos[] = "/XObject << /N 3 0 R /E 4 0 R /G 5 0 R /B 6 0 R /D 7 0 R /I 8 0 R /F 10 0 R /P 11 0 R >> "
        "/Pattern << /Q 12 0 R >> " ESTADOS LETRAS;
    static const par_objeto objetos[] = {
        /*  3 N */ {FORMULARIO ">>", NUEVE},
        /*  4 E */ {FORMULARIO LETRAS ">>", ESCRITO},
        /*  5 G */ {FORMULARIO ESTADOS ">>", CON_GS},
        /*  6 B */ {FORMULARIO ">>", CON_B},
        /*  7 D */ {FORMULARIO "/XObject << /N 3 0 R /B 6 0 R >> >> /Matrix [.8 0 0 .8 10 10]",
                    "q .5 0 0 .5 5 5 cm /N Do Q /B Do"},
        /*  8 I */ {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8", "@~"},
        /*  9 */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >> /Group << /S /Transparency /CS /DeviceGray >>",
                  ".5 g 0 0 100 100 re f"},
        /* 10 F */ {FORMULARIO "/XObject << /I 8 0 R >> >>", FOTO},
        /* 11 P */ {FORMULARIO ">>", TRAMA},
        /* 12 Q */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 16 16] /XStep 16 /YStep 16"
                    " /Resources << >>", "1 0 0 rg 0 0 16 16 re f 0 .5 0 rg 8 8 8 8 re f"},
    };
#define CASO(nombre, modo, dentro, letra) {nombre, FONDO TINTE(modo, dentro), FONDO TINTE(modo, "/" letra " Do"), 200, 1}
    static const par pares[] = {
        CASO("Nueve objetos, Normal", "A", NUEVE, "N"),
        CASO("Nueve objetos, Multiply", "M", NUEVE, "N"),
        CASO("Nueve objetos, máscara", "K", NUEVE, "N"),
        CASO("Texto, Normal", "A", ESCRITO, "E"),
        CASO("Texto, Difference", "X", ESCRITO, "E"),
        CASO("gs, Normal", "A", CON_GS, "G"),
        CASO("gs, Multiply", "M", CON_GS, "G"),
        CASO("B, Difference", "X", CON_B, "B"),
        CASO("Imagen, Normal", "A", FOTO, "F"),
        CASO("Imagen, máscara", "K", FOTO, "F"),
        CASO("Formularios anidados", "M", "q .8 0 0 .8 10 10 cm q .5 0 0 .5 5 5 cm " NUEVE " Q " CON_B " Q", "D"),
        {"Patrón de quien lo llama", FONDO TINTE("A", "/Pattern cs /Q scn " TRAMA), FONDO TINTE("A", "/Pattern cs /Q scn /P Do"), 200, 1},
        {"Patrón de quien lo llama, formulario girado", FONDO TINTE("M", "/Pattern cs /Q scn .8 .3 -.3 .8 20 0 cm " TRAMA),
         FONDO TINTE("M", "/Pattern cs /Q scn .8 .3 -.3 .8 20 0 cm /P Do"), 200, 1},
        {"Recorte de la /BBox", FONDO "0 0 60 60 re W n " TINTE("A", "1 0 0 1 -40 -40 cm " NUEVE),
         FONDO TINTE("A", "1 0 0 1 -40 -40 cm /N Do"), 200, 1},
    };
    pares_correr("herencia_formulario, opacidad objeto a objeto", recursos, objetos, 10, pares,
                 (int)(sizeof(pares) / sizeof(pares[0])));
#undef CASO
#undef TRAMA
#undef FOTO
#undef CON_B
#undef CON_GS
#undef ESCRITO
#undef NUEVE
#undef LETRAS
#undef ESTADOS
#undef FORMULARIO
#undef TINTE
#undef FONDO
}

/* Dos copias iguales, antes y después de más de 16 MiB de contenido de otras. Si la opacidad depende del
 * presupuesto de herencia, una de las copias cambia de color. El comentario alarga cada flujo sin añadir tinta. */
static void probar_tintas_repetidas(void) {
    texto forma = {0}, recursos = {0}, otras = {0}, a = {0}, b = {0};
    poner(&forma, "%%%062000d\n1 0 0 rg 0 0 100 100 re f 0 0 1 rg 0 0 100 100 re f", 0);
    poner(&recursos, "/XObject << /F 3 0 R >> /ExtGState << /M << /BM /Multiply /ca .5 >> ");
    for (int i = 0; i < 300; i++) {
        poner(&recursos, "/G%d << /BM /Multiply /ca .%d >> ", i, 600 + i);
        poner(&otras, "q /G%d gs .1 0 0 .1 50 50 cm /F Do Q ", i);
    }
    poner(&recursos, ">>");
    const char *marca = "q /M gs .1 0 0 .1 10 10 cm /F Do Q ";
    poner(&a, "%s%s", marca, otras.b);
    poner(&b, "%s%s", otras.b, marca);
    const par p = {"Marca antes y después", a.b, b.b, 200, 0};
    const par_objeto f = {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>", forma.b};
    pares_correr("herencia_formulario, opacidades repetidas", recursos.b, &f, 1, &p, 1);
    free(forma.b);
    free(recursos.b);
    free(otras.b);
    free(a.b);
    free(b.b);
}


int main(void) {
    static const char recursos[] = "/XObject << /C 3 0 R /L 4 0 R /T 5 0 R /P 6 0 R /N 7 0 R /R 8 0 R /K 9 0 R /M 10 0 R"
        " /U 11 0 R /G 12 0 R /S 16 0 R"
        " /C1 19 0 R /C2 20 0 R /C3 21 0 R /N1 22 0 R /R1 23 0 R /U1 24 0 R /CT 26 0 R /LT 27 0 R /V 29 0 R /V1 38 0 R /V2 39 0 R /V3 40 0 R /V4 41 0 R /W 42 0 R >> /Font << /F 13 0 R /G 18 0 R >> /Pattern << /P 14 0 R /Q 15 0 R >>"
        " /ColorSpace << /X [/Indexed /DeviceRGB 1 <FF000000A000>] >>"
        " /ExtGState << /E << /LW 7 /LC 1 /D [[9 12] 3] >> /A << /ca 0.5 /CA 0.5 >> >>";
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << "
    static const par_objeto objetos[] = {
        /*  3 C */ {FORM ">>", CUADRO},
        /*  4 L */ {FORM ">>", LINEAS},
        /*  5 T */ {FORM ">>", TEXTO},
        /*  6 P */ {FORM ">>", PROPIO},
        /*  7 N */ {FORM "/XObject << /C 3 0 R /L 4 0 R >> >>", "q 0 0 1 rg /C Do Q 0.5 0 0 0.5 50 50 cm /C Do /L Do"},
        /*  8 R */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", CUADRO " " LINEAS}, /* sin /Resources */
        /*  9 K */ {FORM "/XObject << /M 10 0 R >> >>", "q 60 0 0 60 20 20 cm /M Do Q"},
        /* 10 M */ {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /ImageMask true /BitsPerComponent 1", "\x40\x80"},
        /* 11 U */ {FORM ">>", PATRON},
        /* 12 G */ {FORM ">> /Group << /S /Transparency /K true >>", CUADRO " " LINEAS},
        /* 13 F */ {"/Type /Font /Subtype /Type1 /BaseFont /Helvetica", NULL},
        /* 14 P */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 16 16] /XStep 16 /YStep 16"
                    " /Resources << >>", "1 0 0 rg 0 0 8 8 re f 0 0 1 rg 8 8 8 8 re f"},
        /* 15 Q */ {"/PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [10 0 90 0] /Extend [true true]"
                    " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >>", NULL},
        /* 16 S */ {FORM ">>", "1 sc " CUADRO},
        /* 17 */ {"", "500 0 d0 0 0 400 400 re f 60 w 0 500 m 400 700 l S"},
        /* 18 G */ {"/Type /Font /Subtype /Type3 /FontBBox [0 0 500 700] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 72"
                    " /LastChar 72 /Widths [500] /Encoding << /Differences [72 /H] >> /CharProcs << /H 17 0 R >>"
                    " /Resources << >>", NULL},
        /* Los mismos formularios con el estado escrito dentro. */
        /* 19 */ {FORM ">>", "1 0 0 rg " CUADRO},
        /* 20 */ {FORM ">>", "0 .6 0 rg " CUADRO},
        /* 21 */ {FORM ">>", "0 0 1 rg " CUADRO},
        /* 22 */ {FORM "/XObject << /B 21 0 R /C 26 0 R /L 27 0 R >> >>", "q /B Do Q 0.5 0 0 0.5 50 50 cm /C Do /L Do"},
        /* 23 */ {FORM ">>", COLOR "6 w " CUADRO " " LINEAS},
        /* 24 */ {FORM "/Pattern << /P 25 0 R >> >>", "/Pattern cs /P scn " PATRON},
        /* 25 */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 16 16] /XStep 16 /YStep 16"
                  " /Matrix [2 0 0 2 -40 -60] /Resources << >>", "1 0 0 rg 0 0 8 8 re f 0 0 1 rg 8 8 8 8 re f"},
        /* 26 */ {FORM ">>", TRAZO CUADRO},
        /* 27 */ {FORM ">>", TRAZO LINEAS},
        /* 28 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("", "", "/C")},
        /* 29 V */ {FORM "/XObject << /H 28 0 R >> >>", RAMA("/H", "/H")},
        /* 30 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("1 0 0 rg ", "0 0 1 RG ", "/C1")},
        /* 31 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("1 0 0 rg ", "0 G ", "/C1")},
        /* 32 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 .6 0 rg ", "0 0 1 RG ", "/C2")},
        /* 33 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 .6 0 rg ", "0 G ", "/C2")},
        /* 34 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 0 1 rg ", "0 0 1 RG ", "/C3")},
        /* 35 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 0 1 rg ", "0 G ", "/C3")},
        /* 36 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 g ", "0 0 1 RG ", "/C")},
        /* 37 */ {FORM "/ExtGState << /E << /LW 3 >> >> /XObject << /C 3 0 R /C1 19 0 R /C2 20 0 R /C3 21 0 R >> >>", HOJA("0 g ", "0 G ", "/C")},
        /* 38 */ {FORM "/XObject << /H 30 0 R /I 31 0 R >> >>", "1 0 0 rg " RAMA("/H", "/I")},
        /* 39 */ {FORM "/XObject << /H 32 0 R /I 33 0 R >> >>", "0 .6 0 rg " RAMA("/H", "/I")},
        /* 40 */ {FORM "/XObject << /H 34 0 R /I 35 0 R >> >>", "0 0 1 rg " RAMA("/H", "/I")},
        /* 41 */ {FORM "/XObject << /H 36 0 R /I 37 0 R >> >>", "0 g " RAMA("/H", "/I")},
        /* 42 W */ {FORM ">>", "0 40 m 100 40 l S"},
    };
    static const par pares[] = {
        {"color de relleno", COLOR CUADRO, COLOR "/C Do", 200, 1},
        {"trazo entero", TRAZO LINEAS, TRAZO "/L Do", 200, 1},
        {"inglete", COLOR "9 w 1.2 M " LINEAS, COLOR "9 w 1.2 M /L Do", 200, 1},
        {"ExtGState", COLOR "/E gs " LINEAS, COLOR "/E gs /L Do", 200, 1},
        {"texto", LETRA TEXTO, LETRA "/T Do", 200, 1},
        {"texto trazado", LETRA "1 Tr 1.5 w " TEXTO, LETRA "1 Tr 1.5 w /T Do", 200, 1},
        {"texto Type3", COLOR "/G 40 Tf BT 10 40 Td (HH) Tj ET", COLOR "/G 40 Tf /T Do 1 g 0 60 100 40 re f 0 0 100 38 re f", 200, 255},
        {"lo que pone el formulario manda", TRAZO PROPIO, TRAZO "/P Do", 200, 1},
        {"el estado de fuera no cambia", COLOR PROPIO " 0.8 0.1 0 rg 60 60 30 30 re f", COLOR "/P Do 60 60 30 30 re f", 200, 1},
        {"formularios anidados", "/N1 Do", TRAZO "/N Do", 200, 0},
        {"sin /Resources", TRAZO CUADRO " " LINEAS, TRAZO "/R Do", 200, 1},
        {"plantilla", COLOR "q 60 0 0 60 20 20 cm /M Do Q", COLOR "/K Do", 200, 1},
        {"grupo knockout", TRAZO CUADRO " " LINEAS, TRAZO "/G Do", 200, 1},
        {"patrón de mosaico", "/Pattern cs /P scn 0 0 100 100 re f", "/Pattern cs /P scn /U Do", 200, 1},
        {"patrón de mosaico, formulario movido", "q 0.5 0 0 0.5 20 30 cm /U1 Do Q",
         "/Pattern cs /P scn q 0.5 0 0 0.5 20 30 cm /U Do Q", 200, 1},
        {"patrón de sombreado", "/Pattern cs /Q scn 20 30 50 50 re f", "/Pattern cs /Q scn q 0.5 0 0 0.5 20 30 cm /U Do Q", 200, 1},
        {"trazo con patrón de mosaico", "/Pattern CS /P SCN 30 w 0 40 m 100 40 l S", "/Pattern CS /P SCN 30 w /W Do", 200, 1},
        {"trazo con patrón de sombreado", "/Pattern CS /Q SCN 20 w 20 50 m 70 50 l S",
         "/Pattern CS /Q SCN 40 w q 0.5 0 0 0.5 20 30 cm /W Do Q", 200, 1},
        {"espacio de color", "/X cs 0 sc 1 sc " CUADRO, "/X cs 0 sc /S Do", 200, 1},
        {"cuatro colores", "q .3 0 0 .3 0 0 cm /C1 Do Q q .3 0 0 .3 50 0 cm /C2 Do Q q .3 0 0 .3 0 50 cm /C3 Do Q"
         " q .3 0 0 .3 50 50 cm /C Do Q",
         "q .3 0 0 .3 0 0 cm 1 0 0 rg /C Do Q q .3 0 0 .3 50 0 cm 0 .6 0 rg /C Do Q q .3 0 0 .3 0 50 cm 0 0 1 rg /C Do Q"
         " q .3 0 0 .3 50 50 cm /C Do Q", 200, 0},
        {"árbol, cuatro apariciones", CUARTO("0", "0", "/V1") CUARTO("50", "0", "/V2") CUARTO("0", "50", "/V3") CUARTO("50", "50", "/V4"),
         CUARTO("0", "0", "1 0 0 rg /V") CUARTO("50", "0", "0 .6 0 rg /V") CUARTO("0", "50", "0 0 1 rg /V") CUARTO("50", "50", "0 g /V"), 200, 0},
        {"árbol, en otro orden", CUARTO("0", "50", "/V3") CUARTO("0", "0", "/V1") CUARTO("50", "50", "/V4") CUARTO("50", "0", "/V2"),
         CUARTO("0", "50", "0 0 1 rg /V") CUARTO("0", "0", "1 0 0 rg /V") CUARTO("50", "50", "0 g /V") CUARTO("50", "0", "0 .6 0 rg /V"), 200, 0},
        {"opacidad", "0 0 30 100 re f /A gs /R1 Do", "0 0 30 100 re f " COLOR "6 w /A gs /R Do", 200, 0},
    };
    pares_correr("herencia_formulario", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    probar_tope();
    probar_tintas();
    probar_tintas_muchas();
    probar_tintas_repetidas();
    probar_comprimidos();
    probar_fusion_heredada();
    return fallos != 0;
}
