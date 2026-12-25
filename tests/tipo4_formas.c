/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones tipo 4 escritas de formas equivalentes (Kripta Studios): un sombreado tipo 1 cuya función hace
 * VUELTAS vueltas de z -> z^2 + c con un «if» por vuelta y, desde la mitad, una trampa con senos sale idéntico byte a
 * byte escrito de varias formas exactas en IEEE: {A} if, {A} {} ifelse, c not {} {A} ifelse, procedimientos partidos
 * con «true {B} if», código muerto («false {pop} if»), x 1 mul, x 0 add (x nunca es -0 aquí), a b neg add por a b sub
 * y exch exch, mezcladas al azar vuelta a vuelta. Una de las formas lleva además en cada vuelta un if anidado que
 * nunca se cumple, para que no haya tramos y la evalúe el camino general. Con 1 y con 8 hilos. Y una órbita caótica de
 * vueltas todas distintas, que amplifica el último bit de las coordenadas, sale igual con 1, 2 y 8 hilos. Los números que
 * no caben en un entero se acotan igual en todas las máquinas, y un grupo ampliado mucho más allá de int se pinta. Sale
 * con 0 si va bien. */
#include "prueba.h"

enum { LADO = 128, VUELTAS = 300, FORMAS = 4, VUELTAS_CAOS = 1500 };

/* Una vuelta con la pila cx cy n x y: si x^2 + y^2 < 4, (x, y) pasa a (x^2 - y^2 + cx, 2xy + cy) y n a n + 1. */
static void vuelta(texto *f, int forma, uint32_t r) {
    static const char *cond[3] = {"2 copy dup mul exch dup mul add 4 lt",
                                  "2 copy dup mul exch dup mul exch exch add 4 ge not",
                                  "2 copy dup 1 mul mul exch dup mul add 0 add 4 lt"};
    static const char *a[3] = {"2 copy mul 2 mul 3 1 roll", "2 copy mul 1 mul 2 mul 3 1 roll",
                               "2 copy mul dup add 3 1 roll"};
    static const char *b[3] = {"dup mul exch dup mul exch sub 4 index add exch 3 index add 3 2 roll 1 add 3 1 roll",
                               "dup mul exch dup mul exch neg add 4 index add exch 3 index add 3 2 roll 1 0 add add 3 1 roll",
                               "dup mul exch dup mul exch sub 4 index exch add exch 3 index add dup pop 3 2 roll 1 add 3 1 roll"};
    const char *c = cond[forma == 0 ? 0 : r % 3], *pa = a[forma == 0 ? 0 : (r >> 2) % 3], *pb = b[forma == 0 ? 0 : (r >> 4) % 3];
    int como = forma == 0 ? 0 : (int)((r >> 6) % 4);
    const char *anid = forma == 3 ? "dup 1e300 gt { pop 1e300 } if " : "";
    switch (como) {
        case 0: poner(f, "%s { %s %s%s } if\n", c, pa, anid, pb); break;
        case 1: poner(f, "%s { %s %s%s } { } ifelse\n", c, pa, anid, pb); break;
        case 2: poner(f, "%s not { } { %s %s%s } ifelse\n", c, pa, anid, pb); break;
        default: poner(f, "%s { %s true { %s%s } if } if false { pop } if\n", c, pa, anid, pb); break;
    }
}

/* Trampa: si sin(37x) sin(41y) > 0.97, x pasa a 100 (sale en la vuelta siguiente). */
static void trampa(texto *f, int forma, uint32_t r) {
    if (forma == 0 || r % 3 == 0) poner(f, "2 copy 37 mul sin exch 41 mul sin mul 0.97 gt { exch pop 100 exch } if\n");
    else if (r % 3 == 1) poner(f, "2 copy 37 mul sin exch 41 mul sin mul 0.97 le not { exch pop 100 exch } { } ifelse\n");
    else poner(f, "2 copy 37 mul sin exch 41 1 mul mul sin mul 0.97 gt { exch pop 100 exch exch exch } if\n");
}

static pdf pdf_de_prueba(int forma) {
    texto f = {0};
    poner(&f, "{ exch %d div 3 mul 2 sub exch %d div 3 mul 1.5 sub 0 0 0\n", LADO, LADO);
    uint32_t s = 2024u + (uint32_t)forma;
    for (int i = 0; i < VUELTAS; i++) {
        s = s * 1103515245u + 12345u;
        vuelta(&f, forma, s >> 8);
        if (i >= VUELTAS / 2) trampa(&f, forma, s >> 20);
    }
    poner(&f, "pop pop 3 1 roll pop pop %d div dup dup mul 1 index sqrt }", VUELTAS);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Shading << /S1 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/S1 sh");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 %d 0 %d] /Function 6 0 R >>", LADO, LADO);
    pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [0 %d 0 %d] /Range [0 1 0 1 0 1]", LADO, LADO);
    pdf_acabar(&p);
    free(f.b);
    return p;
}

/* z -> z^2 + c junto al borde del conjunto de Mandelbrot, con cada vuelta escrita de una de 128 formas al azar: así no
 * hay tramos de vueltas iguales y la evalúa E1. */
static pdf pdf_caos(void) {
    static const char *doble[4] = {"2 mul", "dup add", "2 exch mul", "0 index add"};
    static const char *baja[2] = {"3 1 roll", "3 -2 roll"}, *sube[2] = {"3 2 roll", "3 -1 roll"};
    static const char *cuadrado[4] = {"dup mul", "0 index mul", "1 copy mul", "dup mul 2 1 roll exch"};
    static const char *resta[2] = {"exch dup mul exch sub", "exch dup mul sub neg"};
    texto f = {0};
    poner(&f, "{ 0 0 0\n");
    uint32_t s = 7u;
    for (int i = 0; i < VUELTAS_CAOS; i++) {
        s = s * 1103515245u + 12345u;
        uint32_t r = s >> 16;
        poner(&f, "2 copy abs 2 lt exch abs 2 lt and { 2 copy mul %s %s %s %s 4 index add exch 3 index add %s 1 add 3 1 roll"
                  " } if\n", doble[r & 3], baja[r >> 2 & 1], cuadrado[r >> 3 & 3], resta[r >> 5 & 1], sube[r >> 6 & 1]);
    }
    poner(&f, "pop pop 3 1 roll pop pop 37 mul dup sin abs exch dup 75 add sin abs exch 135 add sin abs }");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Shading << /S1 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/S1 sh");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-0.77 -0.74 0.09 0.12]"
                   " /Matrix [4266.6666667 0 0 -4266.6666667 3285.3333333 512] /Function 6 0 R >>");
    pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [-3 3 -3 3] /Range [0 1 0 1 0 1]");
    pdf_acabar(&p);
    free(f.b);
    return p;
}

/* Cada operación entera con un número que no cabe en int32 o int64: la comparación se cumple en toda la página. El número
 * va tal cual (se pliega al compilar), sumado a 0x (se calcula, igual en los cuatro carriles) o a x (uno por carril). */
static void enteros_desmesurados(void) {
    static const struct { int hondo; const char *f; } caso[] = { /* hondo: dónde está x con el número recién puesto */
        {1, "3000000000 %s cvi 3000000000 eq"}, {1, "3000000000 %s 1 and 1 eq"}, {1, "-3000000000 %s 1 and 0 eq"},
        {1, "3000000000 %s 0 or 2147483647 eq"}, {1, "-3000000000 %s 0 xor -2147483648 eq"},
        {1, "3000000000 %s not -2147483648 eq"}, {1, "3000000000 %s 1 bitshift -2 eq"}, {2, "1 -3000000000 %s bitshift 0 eq"},
        {2, "1 3000000000 %s bitshift 0 eq"}, {1, "10000000000000000000 %s 2 idiv 4611686018427387904 eq"},
        {1, "10000000000000000000 %s 2 mod 1 eq"}, {2, "7 3000000000 %s index 7 eq"}, {2, "7 -3000000000 %s index 7 eq"},
        {3, "7 5 3000000000 %s copy 5 eq exch 7 eq and"}, {3, "7 5 3000000000 %s 1 roll 5 eq exch 7 eq and"},
        {4, "7 5 2 3000000000 %s roll 7 eq exch 5 eq and"}, {4, "7 5 2 -3000000000 %s roll 5 eq exch 7 eq and"}};
    enum { L = 16 };
    uint8_t b[L * L * 4];
    for (int i = 0; i < (int)(sizeof(caso) / sizeof(*caso)); i++) {
        for (int modo = 0; modo < 3; modo++) {
            if (i == 0 && modo == 2) continue; /* cvi conserva la x sumada */
            char suma[32] = "";
            if (modo > 0) snprintf(suma, sizeof(suma), "%d index %s add", caso[i].hondo, modo == 1 ? "0 mul" : "cvi");
            texto f = {0};
            poner(&f, "{ pop ");
            poner(&f, caso[i].f, suma);
            poner(&f, " { 1 } { 0 } ifelse exch pop }");
            pdf p = {0};
            pdf_arbol(&p, 1, 3, 1);
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                           " /Resources << /Shading << /S1 5 0 R >> >> >>", L, L);
            pdf_contenido(&p, "/S1 sh");
            pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceGray /Domain [0 %d 0 %d] /Function 6 0 R >>", L, L);
            pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [0 %d 0 %d] /Range [0 1]", L, L);
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            memset(b, 0, sizeof(b));
            dibujar(d, 0, L, L, 1, b);
            int mal = 0;
            for (int j = 0; j < L * L; j++) mal += b[4 * j] != 255;
            COMPROBAR(mal == 0, "%s: %d píxeles mal", f.b, mal);
            bp_close(d);
            pdf_liberar(&p);
            free(f.b);
        }
    }
}

/* Un grupo rojo ampliado 1e8 veces cubre la página aunque su caja no quepa en int. Las primeras veces se dibuja directo
 * y no se mira aquí: el blanco de encima lo tapa. Las repeticiones de después van por su textura. */
static void grupo_desmesurado(void) {
    static const char dentro[] = "1 0 0 rg 0 0 100 100 re f";
    enum { L = 32 };
    uint8_t b[L * L * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /XObject << /G 5 0 R >> >> >>", L, L);
    texto c = {0};
    poner(&c, "100000000 0 0 100000000 -5000000000 -5000000000 cm");
    for (int i = 0; i < 300; i++) poner(&c, " /G Do");
    poner(&c, " 1 g 0 0 100 100 re f /G Do");
    pdf_contenido(&p, c.b);
    free(c.b);
    pdf_flujo(&p, dentro, sizeof(dentro) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    memset(b, 255, sizeof(b));
    dibujar(d, 0, L, L, 1, b);
    int mal = 0;
    for (int j = 0; j < L * L; j++) mal += b[4 * j] < 250 || b[4 * j + 1] > 5;
    COMPROBAR(mal == 0, "grupo ampliado 1e8 veces: %d píxeles mal (%d %d %d)", mal, b[0], b[1], b[2]);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    enteros_desmesurados();
    grupo_desmesurado();
    size_t tam = (size_t)LADO * LADO * 4;
    uint8_t *ref = (uint8_t *)malloc(tam), *b = (uint8_t *)malloc(tam);
    if (!ref || !b) return 1;
    for (int forma = 0; forma < FORMAS; forma++) {
        pdf p = pdf_de_prueba(forma);
        bp_doc *d = pdf_abrir(&p);
        for (int hilos = 1; hilos <= 8; hilos += 7) {
            uint8_t *dst = (forma == 0 && hilos == 1) ? ref : b;
            memset(dst, 0, tam);
            dibujar(d, 0, LADO, LADO, hilos, dst);
            if (dst == ref) {
                int distintos = 0;
                for (size_t i = 4; i < tam; i += 4) distintos += memcmp(ref + i, ref, 3) != 0;
                COMPROBAR(distintos > LADO * LADO / 4, "forma 0: casi de un solo color");
            } else {
                COMPROBAR(memcmp(ref, b, tam) == 0, "forma %d con %d hilos: distinta de la forma 0", forma, hilos);
            }
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    pdf p = pdf_caos();
    bp_doc *d = pdf_abrir(&p);
    memset(ref, 0, tam);
    dibujar(d, 0, LADO, LADO, 1, ref);
    for (int hilos = 2; hilos <= 8; hilos += 6) {
        memset(b, 0, tam);
        dibujar(d, 0, LADO, LADO, hilos, b);
        int distintos = 0;
        for (size_t i = 0; i < tam; i += 4) distintos += memcmp(ref + i, b + i, 4) != 0;
        COMPROBAR(distintos == 0, "órbita caótica con %d hilos: %d píxeles distintos de un hilo", hilos, distintos);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(ref);
    free(b);
    return resultado("tipo4_formas");
}
