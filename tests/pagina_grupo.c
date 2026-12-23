/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la página como grupo (Kripta Studios; ISO 32000-1, 11.4.7): es siempre un grupo aislado, con /Group o sin él,
 * así que un modo de fusión no ve el papel: donde no había nada queda el color del objeto. Las páginas llevan distintos
 * /Group (el /K no cambia nada, como en los demás lectores) y todas el mismo contenido, en nueve columnas: Screen, Multiply
 * y Difference desde la página, desde un formulario sin /Group y desde uno con un grupo no aislado. En cada columna, de
 * abajo arriba: sobre un color, a la mitad sobre ese color, sobre el papel y a la mitad sobre el papel. La última página
 * no tiene fusión propia (está en un grupo aislado, que tampoco la ve). Cada una, igual con 1 y con 8 hilos, a dos tamaños
 * y con poca memoria (por bandas). Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 540, COLUMNAS = 9, ANCHO = LADO / COLUMNAS, ALTO = LADO / 4, NMODOS = 3, FORMULARIOS = 3, REPETIDOS = 2 };

static const char *const grupos[] = {
    "", "/Group << /S /Transparency /CS /DeviceRGB >>", "/Group << /S /Transparency /I true >>",
    "/Group << /S /Transparency /I false >>", "/Group << /S /Transparency /I true /K true >>",
};
enum { NGRUPOS = sizeof(grupos) / sizeof(grupos[0]), NPAG = NGRUPOS + 1 };

/* Por modo (Screen, Multiply y Difference), el objeto (204, 77, 26) sobre (51, 153, 230), entero y a la mitad; y sobre el papel, igual en los tres. */
static const uint8_t esperado[NMODOS][2][3] = {
    {{214, 184, 233}, {133, 168, 231}},
    {{41, 46, 23}, {46, 99, 126}},
    {{153, 77, 204}, {102, 115, 217}},
};
static const uint8_t papel[2][3] = {{204, 77, 26}, {230, 166, 140}};

#define RECURSOS "/ExtGState << /E0 << /BM /Screen >> /E1 << /BM /Multiply >> /E2 << /BM /Difference >>" \
                 " /M0 << /BM /Screen /ca 0.5 >> /M1 << /BM /Multiply /ca 0.5 >> /M2 << /BM /Difference /ca 0.5 >> >>"

static void columna(texto *c, int x, int modo) {
    for (int k = 0; k < 4; k++) {
        poner(c, "q /%c%d gs 0.8 0.3 0.1 rg %d %d %d %d re f Q ", k & 1 ? 'M' : 'E', modo, x, k * ALTO, ANCHO, ALTO);
    }
}

static pdf pdf_de_prueba(void) {
    pdf d = {0};
    pdf_arbol(&d, NPAG, 3, 1);
    const int contenido = 3 + NPAG, formularios = contenido + REPETIDOS;
    for (int i = 0; i < NPAG; i++) {
        const bool aislada = i == NGRUPOS;
        pdf_objeto(&d, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R %s /Resources <<"
                       " /XObject << /F %d 0 R /G %d 0 R /A %d 0 R >> %s >> >>",
                   LADO, LADO, contenido + aislada, aislada ? "" : grupos[i], formularios, formularios + 1, formularios + 2,
                   aislada ? "" : RECURSOS);
    }
    texto c = {0};
    poner(&c, "0.2 0.6 0.9 rg 0 0 %d %d re f ", LADO, 2 * ALTO);
    for (int m = 0; m < NMODOS; m++) columna(&c, m * ANCHO, m);
    poner(&c, "/F Do 1 0 0 1 %d 0 cm /G Do", NMODOS * ANCHO);
    pdf_contenido(&d, c.b);
    pdf_contenido(&d, "0.2 0.6 0.9 rg 0 0 540 270 re f /A Do");
    free(c.b);
    for (int f = 0; f < FORMULARIOS; f++) {
        texto t = {0};
        for (int m = 0; m < NMODOS; m++) columna(&t, (NMODOS + m) * ANCHO, m);
        pdf_flujo(&d, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << %s >> %s", LADO, LADO, RECURSOS,
                  f == 0 ? "" : f == 1 ? "/Group << /S /Transparency >>" : "/Group << /S /Transparency /I true >>");
        free(t.b);
    }
    pdf_acabar(&d);
    return d;
}

static void mirar(const uint8_t *px, int p) {
    const bool aislada = p == NGRUPOS;
    for (int x = 0; x < COLUMNAS; x++) {
        for (int k = 0; k < 4; k++) {
            const uint8_t *e = k < 2 ? esperado[x % NMODOS][k] : papel[k - 2];
            uint8_t mitad[3];
            if (aislada) {
                if (x / NMODOS != 1) continue;
                static const uint8_t fondo[3] = {51, 153, 230};
                for (int j = 0; j < 3; j++) mitad[j] = (uint8_t)((papel[0][j] + fondo[j] + 1) / 2);
                e = k == 0 ? papel[0] : k == 1 ? mitad : papel[k - 2];
            }
            comprobar_punto(px, LADO, p, x * ANCHO + ANCHO / 2, k * ALTO + ALTO / 2, e, 1);
        }
    }
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], chica[90 * 90 * 4];
    bp_doc *d = pdf_abrir(&doc);
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        mirar(a, p);
        dibujar_igual(d, p, 90, chica);
        for (int i = 0; i < 4 * 9; i++) { /* los mismos colores a otra escala */
            const int x = i % 9 * 10 + 5, y = i / 9 * 22 + 11;
            const uint8_t *u = chica + (y * 90 + x) * 4, *v = a + ((size_t)y * 6u * LADO + (size_t)x * 6u) * 4u;
            for (int j = 0; j < 3; j++) COMPROBAR(abs(u[j] - v[j]) <= 1, "página %d a 90 px: (%d, %d)", p + 1, x, y);
        }
    }
    bp_close(d);
    d = pdf_abrir(&doc);
    d->mem_budget_bytes = (size_t)32 << 20; /* la página se pinta por bandas */
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, LADO, LADO, 1, b);
        mirar(b, p);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("pagina_grupo");
}
