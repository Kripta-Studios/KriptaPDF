/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un recorte curvo conserva su borde suave aunque entre él y lo que se pinta haya algo que no se ve y otro recorte, y el de dentro, el
 * suyo (Kripta Studios; ISO 32000-1, 8.5.4). Con cualquier número de hilos, también en los contenidos largos, que se pintan por
 * bandas, y en una ventana de la página, donde parte de los recortes no quitan nada y parte de lo que se pinta no está. */
#include "pares.h"

#define CIRCULO "80 50 m 80 66.57 66.57 80 50 80 c 33.43 80 20 66.57 20 50 c 20 33.43 33.43 20 50 20 c 66.57 20 80 33.43 80 50 c h W n "
/* sus lados caen entre dos píxeles */
#define FRANJA "28.4 37.2 40.3 10.7 re W n "
#define CIRCULO_PAR "80 50 m 80 66.57 66.57 80 50 80 c 33.43 80 20 66.57 20 50 c 20 33.43 33.43 20 50 20 c 66.57 20 80 33.43 80 50 c h W* n "
#define GIRADO "30 30 m 70 41 l 60 71 l 20 60 l h W n "
#define TODO "0 0 100 100 re f "
#define RECTO "25.3 33.4 40.4 44.4 re W n "
/* no se ve nada de él, pero no es un relleno */
#define PUNTO "99 99 m 99.5 99.5 l S "
#define OCULTO "/OC /Oculta BDC " CIRCULO "EMC "
#define TRAMA "/Pattern cs /Trama scn 80 50 m 80 66.57 66.57 80 50 80 c 33.43 80 20 66.57 20 50 c 20 33.43 33.43 20 50 20 c " \
              "66.57 20 80 33.43 80 50 c h f 0 g "
/* 200.000 veces, 18 MiB */
#define BLANCO "%......................................................................................\n"

/* llega a x = 77,5 en y = 50; arriba, a la izquierda, no quita nada */
#define PANZA "-5 -5 m 105 -5 105 105 -5 105 c h W n "
#define MARCO "q 3.1 -5 110 104.3 re W n "
#define ESTRECHO "q 47.13 60 5.2 30 re W n "
#define ANCHO "q 40.13 20 30.2 60 re W n "
#define FUERA "80 10 15 10 re f "
#define MARCOS MARCO MARCO MARCO MARCO MARCO MARCO
/* cabe en la página y no en ninguna ventana */
#define FRUTO "6 51 m 8 11 81 19.9 94 51 c 89 93 10 98 6 51 c h "
#define LINEA "0 38.803 m 99.8 38.803 l S "
/* dos cajas con un hueco entre ellas, que solo se ve en el centro */
#define HUECO "-5 -5 60 110 re 60 -5 50 110 re W n "
#define PAGINA "-1 -1 102 102 re W n "
/* tiras que solo se ven a la izquierda, en el medio, y dos triángulos largos */
#define TIRAS "0 0 100 100 re W* n 17 48.4 m 32 48.8 l 27.4 49.9 l f 26 48.4 m 31 48.8 l 27 49.9 l f "
#define PICO "62.68 80.07 m 12.51 37.15 l 36.27 29.1 l "
#define ASTA "12.51 37.15 m 62.68 80.07 l 16 42.2 l f 62.68 80.07 m 36.27 29.1 l 16 42.2 l B "
/* sus lados caen entre dos píxeles; las otras cajas se ven en otras ventanas */
#define COMUN "6.75 6.75 20 20 re "
#define OTRA "75.31 75.17 16.3 16.9 re "
#define SUELTA "10.15 10.2 50.1 50.3 re "
#define JOROBA "5 5 m 5 29 28 29 28 5 c h 0 0 99.83 99.85 re "
#define CIRCULO_RUTA "80 50 m 80 66.57 66.57 80 50 80 c 33.43 80 20 66.57 20 50 c 20 33.43 33.43 20 50 20 c 66.57 20 80 33.43 80 50 c h "
/* las letras de lados rectos y las curvas, cada una en su ventana */
#define LETRAS "BT /Letra 60 Tf 7 Tr 3.3 25.2 Td (HO) Tj ET "
#define RECORTE "31 42 m 43 9 66 6 88 58 c 79 116 20 101 31 42 c h "

/* 40 círculos casi iguales, cada uno dentro del anterior: se recorta con ellos en serie y en cada paso se pinta, cada vez más claro. */
static char *cebolla(void) {
    texto t = {0};
    poner(&t, "q ");
    for (int i = 0; i < 40; i++) {
        const double r = 30 - i * 0.003, k = 0.5523 * r;
        poner(&t, "%.3f 50 m %.3f %.3f %.3f %.3f 50 %.3f c ", 50 + r, 50 + r, 50 + k, 50 + k, 50 + r, 50 + r);
        poner(&t, "%.3f %.3f %.3f %.3f %.3f 50 c ", 50 - k, 50 + r, 50 - r, 50 + k, 50 - r);
        poner(&t, "%.3f %.3f %.3f %.3f 50 %.3f c ", 50 - r, 50 - k, 50 - k, 50 - r, 50 - r);
        poner(&t, "%.3f %.3f %.3f %.3f %.3f 50 c h W n %.2f g " TODO, 50 + k, 50 - r, 50 + r, 50 - k, 50 + r, 0.01 * i);
    }
    poner(&t, "Q");
    return t.b;
}

/* Un recorte con siete púas altas, en dos trazos: una ventana estrecha ve media, y no por eso son demasiados bordes. */
#define PUAS "3 3 m 9 97 l 15 3 l 22 97 l 29 3 l 36 97 l 43 3 l h 45 3 m 50 97 l 57 3 l 64 97 l 71 3 l 78 97 l 85 3 l 91 97 l 97 3 l h "

/* Muchas púas juntas, que son demasiados bordes; con una caja lejos, que la ventana no ve, dejan de serlo. */
static char *peine(void) {
    texto t = {0};
    poner(&t, "q 1 1 3 3 re 90 75 m ");
    for (int i = 0; i < 24; i++) poner(&t, "%.2f 95 l %.2f 75 l ", 90.17 + 0.2 * i, 90.31 + 0.2 * i);
    poner(&t, "h W n " TODO "Q");
    return t.b;
}

/* Las púas, y 100 cajas altas que la ventana no ve: con ellas sí son demasiados bordes. */
static char *cajas_altas(void) {
    texto t = {0};
    poner(&t, "q ");
    for (int i = 0; i < 100; i++) poner(&t, "%.2f 1 .3 98 re ", 0.5 + 0.7 * i);
    poner(&t, "75 3 m 91 97 l 97 3 l h W n " TODO "Q");
    return t.b;
}

/* Con guiones, una caja que empieza en vertical cuenta por sus dos lados altos: con la mitad ya son demasiados. */
static char *cajas_de_pie(void) {
    texto t = {0};
    poner(&t, "q [3 2] 0 d ");
    for (int i = 0; i < 50; i++) poner(&t, "%.2f 1 m %.2f 99 l %.2f 99 l %.2f 1 l h ", 0.5 + 1.4 * i, 0.5 + 1.4 * i, 0.8 + 1.4 * i, 0.8 + 1.4 * i);
    poner(&t, "75 3 m 91 97 l 97 3 l h W n " TODO "Q");
    return t.b;
}

/* Una ventana estrecha con ese contenido, contra la página. */
static void ventana_estrecha(const char *que, const char *contenido, int menos) {
    enum { LADO = 1200, X = 1080, ANCHO_V = 60 };
    const par p = {que, contenido, TODO, 0, 0};
    pdf doc = pares_pdf("", NULL, 0, &p, 1);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t entera[LADO * LADO * 4], trozo[ANCHO_V * LADO * 4];
    dibujar(d, 0, LADO, LADO, 1, entera);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    o.use_viewport = 1;
    o.vx0 = (double)X / LADO;
    o.vx1 = (double)(X + ANCHO_V) / LADO;
    o.vy1 = 1.0;
    COMPROBAR(bp_render_page(d, 0, ANCHO_V, LADO, &o, trozo) == 0, "no dibuja la ventana estrecha");
    int peor = 0, medios = 0;
    for (int i = 0; i < ANCHO_V * LADO; i++) {
        const int a = entera[4 * (i / ANCHO_V * LADO + i % ANCHO_V + X)], e = abs(a - (int)trozo[4 * i]);
        if (e > peor) peor = e;
        medios += a > 40 && a < 215;
    }
    COMPROBAR(peor <= 3 && medios >= menos, "%s: una ventana estrecha se aparta %d niveles de la página, con %d píxeles a medias", que, peor, medios);
    bp_close(d);
    pdf_liberar(&doc);
}

/* La página entera y sus 3 x 3 ventanas. */
static void ventanas(void) {
    enum { LADO = 300, V = LADO / 3 };
    static const struct { const char *que, *contenido; bool escalones; /* sin borde suave en la página */ } casos[] = {
        {"un rectángulo entre dos veces la misma curva", PANZA ESTRECHO FUERA PANZA TODO},
        {"lo mismo, cruzado por la curva", PANZA ANCHO FUERA PANZA TODO},
        {"la misma curva, con otro grosor", "0.3 w " FRUTO "W n 0.06 w " LINEA PAGINA FRUTO "W n " TODO},
        {"lo mismo, tras q", "9 w " FRUTO "W n 0.06 w " LINEA "q " PAGINA FRUTO "W n " TODO "Q "},
        {"la misma curva, con guiones", FRUTO "W n [2 1] 0 d " LINEA PAGINA FRUTO "W n " TODO},
        {"más de los que se apuntan, y uno que no se ve en todas partes", HUECO CIRCULO MARCOS MARCOS MARCO MARCO MARCO "60 w 0 50 m 100 50 l S "},
        {"un rectángulo que no toca la curva", RECORTE "W n 33 20 18 13 re f " RECORTE "W* n " RECORTE "f " RECORTE "W n " TODO},
        {"unos rellenos que no se ven en todas partes, entre dos recortes", TIRAS PICO "W n " ASTA},
        {"dos recortes que comparten una caja", COMUN "75 75 16 16 re W n " COMUN "75 7 16 16 re W n " TODO, true},
        {"el segundo, con una de las dos cajas", COMUN "75 75 16 16 re W n " COMUN "W n " TODO},
        {"un relleno de una caja y un pico, antes de un recorte", "q " OTRA "5 90 m 9 91 l 7 95 l f " SUELTA "W n " SUELTA "f Q "},
        {"dos cajas rellenas, antes de un recorte", "q " OTRA COMUN "f " SUELTA "W n " SUELTA "f Q "},
        {"una curva y una caja con el borde a medio píxel, y su relleno", "q " JOROBA "W n " JOROBA "f Q "},
        {"un polígono de un píxel, con una caja que no se ve", OTRA "15.11 15.2 m 15.49 15.22 l 15.3 15.55 l h f "},
        {"unas cajas trazadas, antes de un recorte", "q " OTRA COMUN "S " SUELTA "W n " SUELTA "f Q "},
        {"un círculo, y el mismo con una caja", "q " CIRCULO CIRCULO_RUTA OTRA "W n 30 w 0 0 m 100 100 l S Q "},
        {"una curva y una caja, con las dos reglas", "q " FRUTO OTRA "W n " FRUTO OTRA "W* n " TODO "Q "},
        {"un recorte de letras, unas rectas y otras curvas", "q " LETRAS TODO "Q "},
        {"lo mismo, dentro de una curva", "q " CIRCULO LETRAS TODO "Q "},
        {"más recortes de los que se apuntan", "q " PANZA MARCO "1 0 0 rg 0 95 5 4 re f 0 g " MARCOS MARCOS MARCOS TODO},
    };
    for (size_t k = 0; k < sizeof(casos) / sizeof(casos[0]); k++) {
        const par p = {casos[k].que, casos[k].contenido, TODO, 0, 0};
        pdf doc = pares_pdf("/Font << /Letra << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >>", NULL, 0, &p, 1);
        bp_doc *d = pdf_abrir(&doc);
        static uint8_t entera[LADO * LADO * 4], trozo[V * V * 4];
        dibujar(d, 0, LADO, LADO, 1, entera);
        int peor = 0, medios = 0;
        for (int v = 0; v < 9; v++) {
            const int x0 = v % 3 * V, y0 = v / 3 * V;
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = v % 2 ? 4 : 1;
            o.use_viewport = 1;
            o.vx0 = (double)x0 / LADO;
            o.vx1 = (double)(x0 + V) / LADO;
            o.vy0 = (double)y0 / LADO;
            o.vy1 = (double)(y0 + V) / LADO;
            COMPROBAR(bp_render_page(d, 0, V, V, &o, trozo) == 0, "%s: no dibuja la ventana %d", casos[k].que, v);
            for (int i = 0; i < V * V; i++) {
                const int a = entera[4 * ((i / V + y0) * LADO + i % V + x0)], e = abs(a - (int)trozo[4 * i]);
                if (e > peor) peor = e;
                medios += a > 40 && a < 215;
            }
        }
        COMPROBAR(peor <= 3, "%s: la ventana se aparta %d niveles de la página", casos[k].que, peor);
        COMPROBAR(medios > 50 || casos[k].escalones, "%s: solo %d píxeles a medias en el borde", casos[k].que, medios);
        bp_close(d);
        pdf_liberar(&doc);
    }
}

int main(void) {
    static const char con[] = "q " CIRCULO "2 95 m 2.3 95 l 2 95.3 l h f 5 5 90 90 re W n 0 0 45 45 re f Q";
    static const char sin[] = "q " CIRCULO "0 0 45 45 re f Q";
    char *largo = pares_largo(BLANCO, con), *largo_sin = pares_largo(BLANCO, sin), *capas = cebolla();
    const par pares[] = {
        {"triángulo diminuto y otro recorte", con, sin, 200, 1},
        {"en un contenido largo", largo, largo_sin, 200, 1},
        {"largo y corto", largo, con, 200, 1},
        {"rectángulo dentro, tras q", "q " CIRCULO "q " FRANJA TODO "Q Q", "q " CIRCULO FRANJA TODO "Q", 200, 8},
        {"rectángulo dentro, dos rellenos", "q " CIRCULO "q " FRANJA "0 0 45 100 re f 45 0 55 100 re f Q Q", "q " CIRCULO FRANJA TODO "Q", 200, 8},
        {"el mismo dentro, tras q", "q " CIRCULO "q " CIRCULO TODO "Q Q", "q " CIRCULO TODO "Q", 200, 8},
        {"girado dentro, tras q", "q " CIRCULO "q " GIRADO TODO "Q Q", "q " CIRCULO GIRADO TODO "Q", 200, 32},
        {"dos dentro, tras q", "q " CIRCULO "q " FRANJA GIRADO TODO "Q Q", "q " CIRCULO FRANJA GIRADO TODO "Q", 200, 32},
        {"el mismo, con un rectángulo en medio", "q " PANZA ANCHO PANZA TODO "Q Q", "q " PANZA ANCHO TODO "Q Q", 200, 1},
        {"el mismo, con uno girado y un rectángulo", "q " PANZA "q " GIRADO ANCHO PANZA TODO "Q Q Q",
         "q " PANZA "q " GIRADO ANCHO TODO "Q Q Q", 200, 1},
        {"rectángulo y curva; la curva, otra vez tras el relleno", "q " RECTO CIRCULO TODO CIRCULO PUNTO "Q",
         "q " RECTO CIRCULO TODO "Q", 200, 1},
        {"lo mismo, tras q", "q " RECTO CIRCULO TODO "q " CIRCULO PUNTO "Q Q", "q " RECTO CIRCULO TODO "Q", 200, 1},
        {"el mismo en una capa oculta", "q " CIRCULO OCULTO TODO "Q", "q " CIRCULO TODO "Q", 200, 1},
        {"el mismo en una capa oculta, tras un sombreado", "q " CIRCULO "/Tono sh " OCULTO TODO "Q", "q " CIRCULO TODO "Q", 200, 1},
        /* el relleno tapa entera la curva de debajo: de ella no asoma un ribete */
        {"dos veces, sobre un patrón con la misma curva", TRAMA "q " CIRCULO "q " CIRCULO TODO "Q Q", "q " CIRCULO TODO "Q", 200, 1},
        {"el mismo, con las dos reglas", "q " CIRCULO CIRCULO_PAR TODO "Q", "q " CIRCULO TODO "Q", 200, 1},
        {"el mismo, con las dos reglas y un trazo en medio", "q " CIRCULO PUNTO CIRCULO_PAR TODO "Q", "q " CIRCULO PUNTO TODO "Q", 200, 1},
        {"cuarenta casi iguales, en serie", capas, "q " CIRCULO "0.39 g " TODO "Q", 300, 40},
    };
    static const par_objeto objetos[] = {
        {"/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] "
         "/Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >>", NULL},
        {"/PatternType 2 /Shading 3 0 R", NULL},
        {"/Type /OCG /Name (Oculta)", NULL},
    };
    pares_catalogo = "/OCProperties << /OCGs [5 0 R] /D << /OFF [5 0 R] >> >>";
    pares_correr("recorte_hilos", "/Shading << /Tono 3 0 R >> /Pattern << /Trama 4 0 R >> /Properties << /Oculta 5 0 R >>", objetos, 3,
                 pares, (int)(sizeof(pares) / sizeof(pares[0])));
    ventanas();
    char *const juntas = peine(), *const altas = cajas_altas(), *const de_pie = cajas_de_pie();
    ventana_estrecha("siete púas", "q " PUAS "W n " TODO "Q", 50);
    ventana_estrecha("púas juntas y una caja lejos", juntas, 50);
    ventana_estrecha("cien cajas altas que no se ven", altas, 0);
    ventana_estrecha("cincuenta de pie, con guiones", de_pie, 0);
    free(de_pie);
    free(juntas);
    free(altas);
    free(largo);
    free(largo_sin);
    free(capas);
    return fallos != 0;
}
