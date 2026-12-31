/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte de un sombreado dentro de la textura de un formulario (Kripta Studios; kripta_recorte_cobertura.inc).
 * `trayecto W n /S sh` con un sombreado de un solo color tiene que verse como `trayecto f` con ese color (ISO 32000-1, 8.5.4):
 * también en el borde, que antes salía a escalones. La hoja se coloca girada y varias veces en un grupo con fusiones, para que
 * se dibuje en su textura. Se prueban las dos reglas de relleno, un recorte que cambia entre un sombreado y otro, y un recorte
 * dentro de otro, que sigue con la máscara. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 256 };

#define ESTRELLA "500 960 m 230 60 l 950 640 l 50 640 l 770 60 l h "
#define GOTA "120 90 m 300 900 700 980 930 610 c 990 300 560 420 120 90 c h "

/* La hoja, dibujada tres veces dentro de un grupo que ocupa la página. Con varias piezas tiene que ser grupo ella también: si no,
 * cada pieza se multiplica por su cuenta con lo de debajo. */
static pdf hacer(const char *hoja, bool grupo_propio) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /XObject << /G 5 0 R >> >> >>", LADO, LADO);
    char c[64];
    snprintf(c, sizeof c, "%g 0 0 %g 0 0 cm /G Do", LADO / 1000.0, LADO / 1000.0);
    pdf_contenido(&p, c);
    static const char grupo[] = "q /M gs 0.42 0.05 -0.05 0.42 60 40 cm /H Do Q q /M gs 0.4 -0.11 0.11 0.4 480 130 cm /H Do Q"
                                " q /M gs 0.45 0.2 -0.2 0.45 390 380 cm /H Do Q";
    pdf_flujo(&p, grupo, sizeof grupo - 1, "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000]"
              " /Group << /S /Transparency /I true /CS /DeviceRGB >>"
              " /Resources << /XObject << /H 6 0 R >> /ExtGState << /M << /BM /Multiply >> >> >>");
    char dic[256];
    snprintf(dic, sizeof dic, "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000]%s"
              " /Resources << /Shading << /S 7 0 R /T 8 0 R >> /ExtGState << /E 9 0 R >> >>",
             grupo_propio ? " /Group << /S /Transparency /I true /CS /DeviceRGB >>" : "");
    pdf_flujo(&p, hoja, strlen(hoja), "%s", dic);
    static const char *const color[2] = {"0.1 0.3 0.8", "0.9 0.2 0.1"};
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1000 0] /Extend [true true]"
                       " /Function << /FunctionType 2 /Domain [0 1] /C0 [%s] /C1 [%s] /N 1 >> >>", color[i], color[i]);
    }
    /* La máscara suave recorta y sombrea por su cuenta mientras se pinta el sombreado de la hoja. */
    pdf_objeto(&p, "<< /SMask << /S /Luminosity /G 10 0 R >> >>");
    static const char mascara[] = "q 150 90 m 880 160 l 930 900 l 60 820 l h W n /S sh Q q 300 300 400 400 re W n /T sh Q";
    pdf_flujo(&p, mascara, sizeof mascara - 1, "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000]"
              " /Group << /S /Transparency /I true /CS /DeviceRGB >> /Resources << /Shading << /S 7 0 R /T 8 0 R >> >>");
    pdf_acabar(&p);
    return p;
}

static void dibujar_hoja(const char *hoja, bool grupo_propio, uint8_t *px) {
    pdf p = hacer(hoja, grupo_propio);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* La mayor diferencia entre las dos hojas y cuántos píxeles pasan de 2 niveles. */
static int comparar(const char *a, const char *b, bool grupo_propio, int *peor) {
    static uint8_t A[LADO * LADO * 4], B[LADO * LADO * 4];
    dibujar_hoja(a, grupo_propio, A);
    dibujar_hoja(b, grupo_propio, B);
    int n = 0;
    *peor = 0;
    for (int i = 0; i < LADO * LADO; i++) {
        int m = 0;
        for (int c = 0; c < 3; c++) {
            const int d = abs(A[4 * i + c] - B[4 * i + c]);
            if (d > m) m = d;
        }
        if (m > *peor) *peor = m;
        n += m > 2;
    }
    return n;
}

int main(void) {
    static const struct { const char *que, *sombra, *relleno; bool grupo_propio; } casos[] = {
        {"regla no nula", ESTRELLA "W n /S sh", "0.1 0.3 0.8 rg " ESTRELLA "f", false},
        {"regla par-impar", ESTRELLA "W* n /S sh", "0.1 0.3 0.8 rg " ESTRELLA "f*", false},
        {"curvas", GOTA "W n /S sh", "0.1 0.3 0.8 rg " GOTA "f", false},
        {"dos recortes seguidos", "q " GOTA "W n /S sh Q q " ESTRELLA "W n /T sh Q",
         "0.1 0.3 0.8 rg " GOTA "f 0.9 0.2 0.1 rg " ESTRELLA "f", false},
        {"el mismo trayecto dos veces", "q " GOTA "W n /T sh Q q " GOTA "W n /S sh Q", "0.1 0.3 0.8 rg " GOTA "f",
         true},
        {"dos sombreados con el mismo recorte", GOTA "W n /T sh /S sh /T sh /S sh", "0.1 0.3 0.8 rg " GOTA "f", true},
        {"el estado cambia entre el recorte y el sombreado", "q " GOTA "W n q 0.5 0 0 0.5 10 10 cm /S sh Q Q",
         "0.1 0.3 0.8 rg " GOTA "f", false},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        int peor;
        const int n = comparar(casos[i].sombra, casos[i].relleno, casos[i].grupo_propio, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d niveles", casos[i].que, n, peor);
    }
    /* Piezas contiguas: juntas llenan la hoja, sin que se vea el fondo por donde se tocan. */
    static const struct { const char *que, *piezas; } partidas[] = {
        {"tiras contiguas", "q 0 0 333.3 1000 re W n /S sh Q q 333.3 0 401.4 1000 re W n /S sh Q"
                            " q 734.7 0 265.3 1000 re W n /S sh Q"},
        {"cortes oblicuos", "q 0 0 m 310 0 l 577 1000 l 0 1000 l h W n /S sh Q"
                            " q 310 0 m 1000 0 l 1000 390 l 456.85 550 l h W n /S sh Q"
                            " q 456.85 550 m 1000 390 l 1000 1000 l 577 1000 l h W n /S sh Q"},
    };
    /* Debajo: nada, un relleno, o un sombreado recortado, que llena la hoja él solo. */
    static const struct { const char *que, *pintar; } fondos[] = {
        {"", ""},
        {" sobre un relleno", "0.9 0.9 0.2 rg 0 0 1000 1000 re f "},
        {" sobre otro sombreado", "q 0 0 1000 1000 re W n /T sh Q "},
        {" sobre otro sombreado en dos piezas", "q 0 0 1000 471.3 re W n /T sh Q q 0 471.3 1000 528.7 re W n /T sh Q "},
    };
    for (size_t i = 0; i < sizeof partidas / sizeof partidas[0]; i++) {
        for (size_t f = 0; f < sizeof fondos / sizeof fondos[0]; f++) {
            char hoja[512];
            snprintf(hoja, sizeof hoja, "%s%s", fondos[f].pintar, partidas[i].piezas);
            int mayor;
            const int d = comparar(hoja, "0.1 0.3 0.8 rg 0 0 1000 1000 re f", true, &mayor);
            COMPROBAR(d == 0, "%s%s: %d píxeles distintos, el peor por %d niveles", partidas[i].que, fondos[f].que, d, mayor);
        }
    }
    /* La máscara suave recorta y sombrea por su cuenta, con el recorte de la hoja pendiente: el borde queda a escalones. */
    int peor_sm;
    const int n_sm = comparar("/E gs " GOTA "W n /S sh", "/E gs 0.1 0.3 0.8 rg " GOTA "f", true, &peor_sm);
    COMPROBAR(n_sm < LADO * LADO / 100 && peor_sm < 16, "con máscara suave: %d píxeles distintos, el peor por %d", n_sm, peor_sm);
    /* Dos piezas de colores distintos comparten un píxel según lo que cubre cada una: el orden no lo cambia. */
    for (int i = 0; i < 2; i++) {
#define IZQUIERDA "q 0 0 m 421.7 0 l 566.1 1000 l 0 1000 l h W n /S sh Q "
#define DERECHA "q 421.7 0 m 1000 0 l 1000 1000 l 566.1 1000 l h W n /T sh Q "
        int m;
        const int d = comparar(i ? "0.9 0.9 0.2 rg 0 0 1000 1000 re f " IZQUIERDA DERECHA : IZQUIERDA DERECHA,
                               i ? "0.9 0.9 0.2 rg 0 0 1000 1000 re f " DERECHA IZQUIERDA : DERECHA IZQUIERDA, true, &m);
        COMPROBAR(d == 0, "dos colores%s: el orden cambia %d píxeles, el peor por %d niveles", i ? " sobre un relleno" : "", d, m);
    }
    int peor_col;
    const int n_col = comparar(DERECHA IZQUIERDA, "0.9 0.2 0.1 rg 0 0 1000 1000 re f"
                               " 0.1 0.3 0.8 rg 0 0 m 421.7 0 l 566.1 1000 l 0 1000 l h f", true, &peor_col);
    COMPROBAR(n_col == 0, "dos colores: %d píxeles distintos del relleno, el peor por %d niveles", n_col, peor_col);
    /* Un trayecto con un punto lejísimos no deja restos para el recorte siguiente. */
#define LEJOS "q 10000000000000000000000 9000000000000000000000000000 m 167.4 684.6 l 1140.7 -65.4 l h W n /S sh Q "
#define TRIANGULO "700 700 m 900 720 l 800 900 l h "
    int peor_lejos;
    const int n_lejos = comparar(LEJOS "q " TRIANGULO "W n /T sh Q", LEJOS "0.9 0.2 0.1 rg " TRIANGULO "f", true, &peor_lejos);
    COMPROBAR(n_lejos == 0, "tras un punto lejano: %d píxeles distintos, el peor por %d", n_lejos, peor_lejos);
    /* Un recorte dentro de otro: el segundo quita lo que el primero deja, y nada reaparece. */
    int peor;
    const int n = comparar(ESTRELLA "W n 0 0 500 1000 re W n /S sh", "0.1 0.3 0.8 rg 0 0 500 1000 re W n " ESTRELLA "f", false, &peor);
    COMPROBAR(n < LADO * LADO / 20 && peor < 160, "recorte dentro de otro: %d píxeles distintos, el peor por %d", n, peor);
    return resultado("recorte_sombreado");
}
