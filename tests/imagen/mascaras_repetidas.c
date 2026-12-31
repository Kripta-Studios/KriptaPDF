/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de muchos objetos seguidos bajo las mismas máscaras suaves (Kripta Studios; ISO 32000-1, 11.6.5.3): dan lo mismo
 * que cada uno con la suya recién puesta, y el tiempo no es el de calcular la máscara en cada uno. Muchas máscaras que
 * llevan otra dentro salen todas, y las que caben en el tope de la página no dependen de los hilos. */
#include <time.h>

#include "../../src/bp_internal.h"
#include "pares.h"

#define CPU_MAX SEGUN_SANEADOR(120.0, 400.0, 400.0)
#define OBJETOS SEGUN_SANEADOR(5000, 1000, 500) /* con saneador, menos: calculando la máscara en cada uno, siguen pasando del tope */
#define CUPOS SEGUN_SANEADOR(2, 1, 0) /* cupo_con_hilos tarda 15 minutos con TSan */

#define GRUPO "/Type /XObject /Subtype /Form /Group << /S /Transparency /CS /DeviceGray >> /BBox "
#define MASCARA(g, resto) "/SMask << /Type /Mask /S /Luminosity /G " g " 0 R " resto " >>"
#define RELLENO "10 10 30 30 re f "
#define TRAZO "8 w 15 60 m 50 90 l 85 60 l S "
#define FINO "0 w 5 5 m 95 95 l S [3 2] 0 d 2 w 5 95 m 95 5 l S [] 0 d "
#define REMATES "10 w 1 J 50 50 m 50 50 l S 2 J 80 20 m 90 20 l S 0 J "
#define FORMULARIO "/F Do "
#define IMAGEN "q 40 10 -5 30 30 30 cm /I Do Q "
#define SOMBREADO "q 20 15 m 90 30 l 40 80 l h W n 100 0 0 100 0 0 cm /S sh Q "
#define TRIANGULO "0 0 m 100 20 l 60 95 l h W n "
#define RECORTE "50 0 50 100 re W n "

#define CELDA "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>"

/* n veces f, corrida cada vez a otro sitio. */
static char *muchas(const char *antes, const char *f, int n) {
    texto o = {0};
    poner(&o, "%s\n", antes);
    for (int i = 0; i < n; i++) poner(&o, "q 1 0 0 1 %d %d cm %s Q\n", i * 7 % 97, i * 13 % 97, f);
    return o.b;
}

/* Una máscara con otras 120 dentro en dos rellenos, y entre los dos, cuatro formularios con la suya. Con un hilo, las de los formularios echan a la
 * primera, que se calcula y se cobra otra vez y pasa del tope. Con varios van a la lista de dibujo, que no las guardaba: la primera seguía ahí. Igual si
 * no pintan nada (/E). Y los cien puntitos del final, con la que ya está guardada, no suben el tope: cuestan un píxel. */
static void cupo_con_hilos(const char *formulario) {
    enum { LADO = 1500, DENTRO = 120 };
    const size_t bytes = (size_t)LADO * LADO * 4;
    uint8_t *a = (uint8_t *)malloc(bytes), *b = (uint8_t *)malloc(bytes);
    if (!a || !b) exit(2);
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << /XObject << /F 5 0 R /E 8 0 R >> /ExtGState << /R << "
               MASCARA("6", "") " >> /X0 << " MASCARA("8", "/BC [1]") " >> /X1 << " MASCARA("8", "/BC [1]") " >> /X2 << " MASCARA("8", "/BC [1]")
               " >> /X3 << " MASCARA("8", "/BC [1]") " >> >> >> >>");
    for (int i = 0; i < 300; i++) poner(&t, "/E Do\n"); /* los que no caben en la caché van por textura, y a la lista, tras 256 repeticiones */
    poner(&t, "q /R gs .2 .8 .3 rg 0 0 200 200 re f Q\n");
    for (int i = 0; i < 4; i++) poner(&t, "q /X%d gs /%s Do Q\n", i, formulario);
    poner(&t, "q /R gs .3 .7 .3 rg 0 0 200 200 re f Q\n");
    for (int i = 0; i < 100; i++) poner(&t, "q /R gs 0 0 .1 .1 re f Q\n");
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    pdf_flujo(&p, "0 0 200 200 re f .9 .2 .1 rg 20 20 30 90 re f", 45, GRUPO "[0 0 200 200]");
    for (int i = 0; i < DENTRO; i++) poner(&t, "q 1 0 0 1 %d %d cm /D gs 1 g 0 0 9 9 re f Q\n", i % 20 * 10, i / 20 * 20);
    pdf_flujo(&p, t.b, strlen(t.b), GRUPO "[0 0 200 200] /Resources << /ExtGState << /D << " MASCARA("7", "") " >> >> >>");
    free(t.b);
    pdf_flujo(&p, ".4 g -200 -200 600 600 re f", 27, GRUPO "[0 0 200 200]");
    pdf_flujo(&p, "q Q", 3, GRUPO "[0 0 200 200]");
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos += 3) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, hilos, hilos == 1 ? a : b);
        bp_close(d);
        COMPROBAR(hilos == 1 || memcmp(a, b, bytes) == 0, "el tope de las anidadas, con /%s y %d hilos: sale distinta que con uno", formulario, hilos);
        /* el de la página, 2^28, y 16 superficies por cada una de las seis que se calculan */
        const long long tope = (long long)bp_cupo.smask_tope, debe = (1LL << 28) + 6LL * 16 * LADO * LADO;
        COMPROBAR(tope == debe, "el tope de las anidadas, con /%s y %d hilos: %lld, y debe ser %lld", formulario, hilos, tope, debe);
    }
    pdf_liberar(&p);
    free(a);
    free(b);
}

int main(void) {
    for (int i = 0; i < CUPOS; i++) cupo_con_hilos(i ? "F" : "E");
    static const char recursos[] = "/XObject << /F 5 0 R /I 17 0 R >> /ExtGState << /M << " MASCARA("3", "") " >> /N << " MASCARA("4", "/BC [1]")
                                   " >> /P << " MASCARA("18", "") " >> /A 6 0 R /Z << /SMask /None >> >> /Pattern << /T 19 0 R /U 20 0 R >>"
        " /Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >>";
    static const par_objeto objetos[] = {
        {GRUPO "[0 0 100 100]", "0.2 g 0 0 50 100 re f 0.9 g 50 0 50 100 re f"}, /* 3 */
        {GRUPO "[10 5 90 95] /Matrix [0.9 0.1 0 1 0 0]", "0.5 g 20 20 60 60 re f"}, /* 4 */
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>", "0 0.5 0 rg 20 40 60 20 re f"}, /* 5 */
        /* 6 a 18: cada máscara usa diez veces la siguiente */
        {MASCARA("7", ""), NULL},
#define ANIDADA(n) {GRUPO "[0 0 100 100] /Resources << /ExtGState << /A << " MASCARA(n, "") " >> /B << " MASCARA(n, "") \
                    " >> /C << " MASCARA(n, "") " >> /D << " MASCARA(n, "") " >> /E << " MASCARA(n, "") " >> >> >>", \
                    "0.9 g /A gs 0 0 100 100 re f /B gs 0 0 100 100 re f /C gs 0 0 100 100 re f /D gs 0 0 100 100 re f /E gs 0 0 100 100 re f"}
        ANIDADA("8"), ANIDADA("9"), ANIDADA("10"), ANIDADA("11"), ANIDADA("12"), ANIDADA("13"), ANIDADA("14"), ANIDADA("15"), ANIDADA("16"),
        {GRUPO "[0 0 100 100]", "0.9 g 0 0 100 100 re f"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray", "\001Zz!"}, /* 17 */
        {GRUPO "[-200 0 200 100] /Resources << /ExtGState << /M << " MASCARA("3", "") " >> >> >>",
         "/M gs 0.7 g -200 0 400 100 re f"}, /* 18 */
        {CELDA, "0 0.5 0 rg 0 0 20 20 re f"}, /* 19 */
        {CELDA, "[3 1] 0 d 0 0.5 0 rg 0 0 20 20 re f 0 0.5 0 RG 5 5 m 15 5 l S"}, /* 20 */
    };
    static const par pares[] = {
        {"rellenos", "/M gs " RELLENO "1 0 0 1 40 40 cm " RELLENO RELLENO, "q /M gs " RELLENO "Q /M gs 1 0 0 1 40 40 cm " RELLENO RELLENO, 300, 0},
        {"mosaico", "/M gs 0 0.5 0 rg 5 5 80 70 re f", "/M gs /Pattern cs /T scn 5 5 80 70 re f", 200, 1},
        {"mosaico que pinta el intérprete", "/M gs 0 0.5 0 rg 5 5 80 70 re f", "/M gs /Pattern cs /U scn 5 5 80 70 re f", 200, 1},
        {"cada uno con la suya", "/M gs " RELLENO TRAZO FINO REMATES FORMULARIO,
         "q /M gs " RELLENO "Q q /M gs " TRAZO "Q q /M gs " FINO "Q q /M gs " REMATES "Q q /M gs " FORMULARIO "Q", 300, 0},
        {"con fondo y matriz", "/N gs " RELLENO TRAZO FINO REMATES FORMULARIO,
         "q /N gs " RELLENO "Q q /N gs " TRAZO "Q q /N gs " FINO "Q q /N gs " REMATES "Q q /N gs " FORMULARIO "Q", 300, 0},
        {"alternas", "/M gs " RELLENO "/N gs " TRAZO "/M gs " FINO "/N gs " REMATES "/M gs " FORMULARIO,
         "q /M gs " RELLENO "Q q /N gs " TRAZO "Q q /M gs " FINO "Q q /N gs " REMATES "Q /M gs " FORMULARIO, 300, 0},
        {"escrita en su sitio", "0.8 g 0.8 G 0 0 50 100 re f 0.1 g 50 0 50 100 re f", "/M gs 0 0 100 100 re f", 200, 1},
        {"con otra matriz", "q 0.5 0 0 0.5 0 0 cm /M gs " RELLENO "Q q 1 0 0 1 20 0 cm /M gs " RELLENO TRAZO "Q",
         "q 0.5 0 0 0.5 0 0 cm /M gs " RELLENO "Q q 1 0 0 1 20 0 cm /M gs " RELLENO "Q q 1 0 0 1 20 0 cm /M gs " TRAZO "Q", 300, 0},
        {"con recorte", "q " RECORTE "/M gs " RELLENO TRAZO FORMULARIO "Q", "q " RECORTE "/M gs " RELLENO "Q q " RECORTE "/M gs " TRAZO "Q q " RECORTE "/M gs " FORMULARIO "Q", 300, 0},
        {"imágenes y sombreados", "/M gs " IMAGEN SOMBREADO IMAGEN SOMBREADO, "q /M gs " IMAGEN "Q q /M gs " SOMBREADO "Q q /M gs " IMAGEN "Q q /M gs " SOMBREADO "Q", 300, 0},
        {"imagen y sombreado con recorte", "q " TRIANGULO "/M gs " IMAGEN SOMBREADO "Q", "q /M gs " TRIANGULO IMAGEN "Q q /M gs " TRIANGULO SOMBREADO "Q", 300, 0},
        {"quitada", "/M gs " RELLENO "/Z gs " TRAZO, "q /M gs " RELLENO "Q " TRAZO, 300, 0},
    };
    pares_correr("mascaras_repetidas", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares,
                 (int)(sizeof(pares) / sizeof(pares[0])));

    /* 200 máscaras distintas (cada una en su sitio) con otra dentro: la última, tapado lo demás, sale como si estuviera
     * sola. */
    static const char ultima[] = "1 g 0 0 100 100 re f q /P gs 0 g 10 10 80 80 re f Q";
    texto varias = {0};
    for (int i = 0; i < SEGUN_SANEADOR(200, 200, 50); i++) poner(&varias, "q 1 0 0 1 0.%d 0 cm /P gs 0 0 9 9 re f Q\n", 100 + i);
    poner(&varias, "%s", ultima);
    const par dentro[] = {{"con otra dentro", varias.b, ultima, 1000, 0}};
    pares_correr("mascaras_repetidas, con otra dentro", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])),
                 dentro, 1);
    free(varias.b);

    /* La máscara de una página de un megapíxel, pedida hasta 10.000 veces por dibujo: calcularla cada vez serían 10 gigapíxeles. */
    enum { NOBJ = sizeof(objetos) / sizeof(objetos[0]), CON_LADO = 100, ANIDADAS = 400 };
    static const char *const antes[] = {"/M gs", TRIANGULO "/N gs"}, *const sin[] = {"", TRIANGULO},
                      *const cosas[] = {"1 1 2 2 re f 0 0 m 3 1 l S", "3 0 0 3 0 0 cm /I Do 0 0 1 1 re W n /S sh"};
    static uint8_t una[ANIDADAS * ANIDADAS * 4], otra[ANIDADAS * ANIDADAS * 4];
    char *a = muchas(antes[0], cosas[0], OBJETOS), *b = muchas(antes[1], cosas[1], OBJETOS);
    const par muchos[] = {{"muchos", a, a, 1000, 0}, {"imágenes y sombreados", b, b, 1000, 0}};
    clock_t t0 = clock();
    pares_correr("mascaras_repetidas, hostil", recursos, objetos, NOBJ, muchos, 2);
    double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    fprintf(stderr, "hostil: %.2f s de CPU en ocho dibujos\n", t);
    COMPROBAR(t < CPU_MAX, "%.1f s de CPU en ocho dibujos", t);
    for (int i = 0; i < 2; i++) { /* y la máscara se nota */
        char *s = muchas(sin[i], cosas[i], OBJETOS);
        const par p = {"", muchos[i].a, s, CON_LADO, 0};
        pdf doc = pares_pdf(recursos, objetos, NOBJ, &p, 1);
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, 0, CON_LADO, CON_LADO, 1, una);
        dibujar(d, 1, CON_LADO, CON_LADO, 1, otra);
        COMPROBAR(memcmp(una, otra, CON_LADO * CON_LADO * 4) != 0, "%s: igual sin la máscara", muchos[i].nombre);
        bp_close(d);
        pdf_liberar(&doc);
        free(s);
    }
    free(a);
    free(b);

#if SEGUN_SANEADOR(1, 1, 0) /* con TSan serían casi 2.000 s con la máquina cargada */
    const char *const c = "/A gs 0 0 100 100 re f 0 g 0 0 9 9 re f /Z gs 0 0 9 9 re f";
    const par anidadas = {"anidadas", c, c, ANIDADAS, 0};
    pdf doc = pares_pdf(recursos, objetos, NOBJ, &anidadas, 1);
    bp_doc *d = pdf_abrir(&doc);
    t0 = clock();
    dibujar(d, 0, ANIDADAS, ANIDADAS, 1, una);
    dibujar(d, 0, ANIDADAS, ANIDADAS, 8, otra);
    t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    fprintf(stderr, "anidadas: %.2f s de CPU en dos dibujos\n", t);
    COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "anidadas: distinta con 1 y con %d hilos", 8);
    COMPROBAR(una[(ANIDADAS - 1) * ANIDADAS * 4] < 128, "anidadas: falta el cuadro de la esquina, %d", una[(ANIDADAS - 1) * ANIDADAS * 4]);
    COMPROBAR(t < CPU_MAX, "anidadas: %.1f s de CPU en dos dibujos", t);
    bp_close(d);
    pdf_liberar(&doc);
#endif
    return fallos != 0;
}
