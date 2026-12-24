/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte con su cobertura en la página (Kripta Studios; kripta_recorte_suave.inc). Lo que se pinta dentro de un
 * trayecto y lo cubre entero tiene que verse como el trayecto relleno (ISO 32000-1, 8.5.4), también en el borde: imágenes,
 * trazos, sombreados, patrones, formularios y texto. Se prueban además los recortes anidados, los que se apuntan y no se usan,
 * las pilas hondas de q, las capas ocultas, las piezas contiguas y las transparencias. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 200 };

#define GOTA "24 18 m 60 180 140 196 186 122 c 198 60 112 84 24 18 c h "
#define ESTRELLA "100 192 m 46 12 l 190 128 l 10 128 l 154 12 l h "
#define AZUL "0.1 0.3 0.8 rg "
#define TODO "0 0 200 200 re f "
#define IMAGEN "q 200 0 0 200 0 0 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI Q "
#define CAJA "30.3 40.3 121.1 90.9 re "
#define REDUCIDO "0.8 0 0 0.8 3 3 cm "
#define TRAZO "0.1 0.3 0.8 RG 400 w 0 100 m 200 100 l S "

static void dibujar_contenido(const char *contenido, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 5 0 R /T 6 0 R >>"
                   " /Pattern << /P << /PatternType 2 /Shading 5 0 R >> /M 9 0 R >> /XObject << /F 7 0 R /R 10 0 R /N 11 0 R /H 12 0 R >> /Properties << /C 8 0 R >>"
                   " /ExtGState << /A << /ca 0.5 /CA 0.5 >> /X << /BM /Multiply >> >> >> >>", LADO, LADO);
    pdf_flujo(&p, contenido, strlen(contenido), " ");
    static const char *const color[2] = {"0.1 0.3 0.8", "0.9 0.2 0.1"};
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 0] /Extend [true true]"
                       " /Function << /FunctionType 2 /Domain [0 1] /C0 [%s] /C1 [%s] /N 1 >> >>", color[i], color[i]);
    }
    static const char forma[] = AZUL TODO;
    pdf_flujo(&p, forma, sizeof forma - 1, "/Type /XObject /Subtype /Form /BBox [0 0 200 200]");
    pdf_objeto(&p, "<< /Type /OCG /Name (oculta) >>");
    static const char celda[] = AZUL "0 0 20 20 re f";
    pdf_flujo(&p, celda, sizeof celda - 1, "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>");
    /* Un rectángulo recortado con él mismo, el rectángulo solo y un sombreado recortado con él. */
    static const char *const recto[3] = {CAJA "W n " AZUL CAJA "f", AZUL CAJA "f", CAJA "W n /S sh"};
    for (int i = 0; i < 3; i++) {
        pdf_flujo(&p, recto[i], strlen(recto[i]), "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency >>"
                                                  " /Resources << /Shading << /S 5 0 R >> >>");
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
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

/* antes, q tantas veces y luego. */
static char *repetir(const char *antes, const char *q, int veces, const char *luego) {
    const size_t na = strlen(antes), nq = strlen(q), nl = strlen(luego);
    char *s = (char *)malloc(na + nq * (size_t)veces + nl + 1), *t = s;
    if (!s) abort();
    memcpy(t, antes, na);
    t += na;
    for (int i = 0; i < veces; i++, t += nq) memcpy(t, q, nq);
    memcpy(t, luego, nl + 1);
    return s;
}

int main(void) {
    static const struct { const char *que, *a, *b; } casos[] = {
        {"sombreado", "q " GOTA "W n /S sh Q", AZUL GOTA "f"},
        {"sombreado, par-impar", "q " ESTRELLA "W* n /S sh Q", AZUL ESTRELLA "f*"},
        {"imagen", "q " GOTA "W n " IMAGEN "Q", AZUL GOTA "f"},
        {"trazo", "q " GOTA "W n " TRAZO "Q", AZUL GOTA "f"},
        {"formulario", "q " GOTA "W n /F Do Q", AZUL GOTA "f"},
        {"patrón de sombreado", "/Pattern cs /P scn " GOTA "f", AZUL GOTA "f"},
        {"patrón de mosaico", "/Pattern cs /M scn " GOTA "f", AZUL GOTA "f"},
        {"patrón dentro de un recorte", "q " GOTA "W n /Pattern cs /P scn " TODO "Q", AZUL GOTA "f"},
        {"sin q", GOTA "W n /S sh", AZUL GOTA "f"},
        {"varios objetos", "q " GOTA "W n /T sh " TRAZO IMAGEN "/T sh /F Do Q", AZUL GOTA "f"},
        {"un relleno liso después de una imagen", "q " GOTA "W n /T sh " AZUL TODO "Q", AZUL GOTA "f"},
        {"el mismo recorte dos veces", "q " GOTA "W n /T sh Q q " GOTA "W n /S sh Q", AZUL GOTA "f"},
        {"el mismo recorte, anidado", "q " GOTA "W n q " GOTA "W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo que no quita nada, dentro", "q " GOTA "W n q 0 0 200 200 re W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo que no quita nada, fuera", "q 0 0 200 200 re W n q " GOTA "W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo, fuera y en el mismo nivel", "q 0 0 100 200 re W n " GOTA "W n /S sh Q", "q 0 0 100 200 re W n " AZUL GOTA "f Q"},
        {"un rectángulo, después", "q " GOTA "W n 0 0 100 200 re W n /S sh Q", "q 0 0 100 200 re W n " AZUL GOTA "f Q"},
        {"recorte sin usar", "q " GOTA "W n Q /S sh", AZUL TODO},
        {"recorte y nada dentro", "/T sh q " GOTA "W n q 0 0 1 1 re W n /S sh Q Q", "/T sh q 0 0 1 1 re W n " GOTA "W n Q"},
        {"lo de después de Q no se recorta", "q " GOTA "W n /T sh Q /S sh", AZUL TODO},
        {"recorte que se vacía", "/S sh q " GOTA "W n 500 500 10 10 re W n /T sh Q", "/S sh"},
        {"transparencia", "/T sh q /A gs " GOTA "W n /S sh Q", "/T sh /A gs " AZUL GOTA "f"},
        {"multiplicar", "/T sh q /X gs " GOTA "W n /S sh Q", "/T sh /X gs " AZUL GOTA "f"},
        {"capa oculta dentro", "q " GOTA "W n /OC /C BDC /T sh EMC /S sh Q", AZUL GOTA "f"},
        {"piezas contiguas", "q 0 0 m 63 0 l 117 200 l 0 200 l h W n " IMAGEN "Q q 63 0 m 200 0 l 200 200 l 117 200 l h W n /S sh Q", AZUL TODO},
        {"piezas contiguas sobre algo", "/T sh q 0 0 m 63 0 l 117 200 l 0 200 l h W n /S sh Q q 63 0 m 200 0 l 200 200 l 117 200 l h W n /F Do Q", AZUL TODO},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        int peor;
        const int n = comparar(casos[i].a, casos[i].b, 3, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d niveles", casos[i].que, n, peor);
    }
    /* En una textura, el borde de un rectángulo recortado con él mismo no cuenta dos veces, y un sombreado lleva el del recorte. */
    int doble, solo;
    comparar("q " REDUCIDO "/R Do Q", "q " REDUCIDO "/N Do Q", 3, &doble);
    comparar("q " REDUCIDO "/H Do Q", "q " REDUCIDO "/N Do Q", 3, &solo);
    COMPROBAR(doble <= 8 && solo <= 30, "en una textura: el rectángulo, por %d niveles, y el sombreado, por %d", doble, solo);
    /* Un recorte curvo dentro de otro: donde se cruzan sus bordes la cobertura es el producto, y no el área exacta. */
    int peor;
    int n = comparar("q " GOTA "W n q " ESTRELLA "W n /S sh Q Q", "q " GOTA "W n " AZUL ESTRELLA "f Q", 3, &peor);
    COMPROBAR(n < 120 && peor < 90, "dos curvos: %d píxeles distintos, el peor por %d", n, peor);
    /* Pilas de q que no caben, recortes que no se apuntan (el borde sale a escalones: medio píxel) y series largas. */
    static const struct { const char *que, *antes, *q, *luego; int veces, tope; } hondos[] = {
        {"q hondos antes", "", "q ", GOTA "W n /S sh", 300, 3},
        {"q hondos después", GOTA "W n ", "q ", "/S sh", 300, 3},
        {"q hondos con el recorte activo", GOTA "W n /T sh ", "q ", "/S sh", 300, 3},
        {"cuarenta recortes iguales", "", "q " GOTA "W n ", "/S sh", 40, 130},
        {"cuarenta recortes iguales sin q", "", GOTA "W n ", "/S sh", 40, 130},
        {"cuarenta recortes, con el primero activo", GOTA "W n /T sh ", "q " GOTA "W n ", "/S sh", 40, 130},
        {"trescientos recortes seguidos", "", "q " GOTA "W n /T sh Q ", "q " GOTA "W n /S sh Q", 300, 3},
    };
    for (size_t i = 0; i < sizeof hondos / sizeof hondos[0]; i++) {
        char *s = repetir(hondos[i].antes, hondos[i].q, hondos[i].veces, hondos[i].luego);
        n = comparar(s, AZUL GOTA "f", hondos[i].tope, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d", hondos[i].que, n, peor);
        free(s);
    }
    /* Q de más y sin cerrar. */
    n = comparar("Q Q q " GOTA "W n /S sh Q Q Q Q", AZUL GOTA "f", 3, &peor);
    COMPROBAR(n == 0, "Q de más: %d píxeles distintos, el peor por %d", n, peor);
    return resultado("recorte_suave");
}
