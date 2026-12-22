/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones tipo 4 escritas de formas equivalentes (Kripta Studios): un sombreado tipo 1 cuya función hace
 * VUELTAS vueltas de z -> z^2 + c con un «if» por vuelta y, desde la mitad, una trampa con senos sale idéntico byte a
 * byte escrito de varias formas exactas en IEEE: {A} if, {A} {} ifelse, c not {} {A} ifelse, procedimientos partidos
 * con «true {B} if», código muerto («false {pop} if»), x 1 mul, x 0 add (x nunca es -0 aquí), a b neg add por a b sub
 * y exch exch, mezcladas al azar vuelta a vuelta. Una de las formas lleva además en cada vuelta un if anidado que
 * nunca se cumple, para que no haya tramos y la evalúe el camino general. Con 1 y con 8 hilos. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 128, VUELTAS = 300, FORMAS = 4 };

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

int main(void) {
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
    free(ref);
    free(b);
    return resultado("tipo4_formas");
}
