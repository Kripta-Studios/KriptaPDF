/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una capa oculta dentro de un formulario, según lo que ocupe (Kripta Studios; ISO 32000-1, 8.11.3.2 y tabla 99). Desde 4 MB
 * comprimidos y con 4 hilos se lee en paralelo, y ese camino no sabe ocultar. Lo que oculta está en los recursos del formulario,
 * no en los de la página, y cada vez se abre el documento de nuevo: con un dibujo hecho ya se sabe que hay algo oculto. */
#include "prueba.h"

enum { LADO = 100 };
static const size_t bytes[] = {0, 2300000, 4600000}; /* lo que ocupa el formulario, como poco */

typedef struct estado {
    const char *nombre, *pertenencia, *d; /* el objeto que nombra el BDC y la configuración */
    bool se_ve;
} estado;

/* El formulario pinta verde, luego rojo dentro de la secuencia, y la página acaba con azul. Con `activa`, antes de la secuencia
 * hay otro formulario con los mismos recursos, y la secuencia se queda sin cerrar. */
static pdf hacer(const estado *e, size_t ocupa, bool activa) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [6 0 R 7 0 R] /D << %s >> >> >>", e->d);
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/F Do 0 0 1 rg 10 10 80 20 re f");
    texto c = {0};
    poner(&c, "0 1 0 rg 10 50 30 40 re f\n");
    while (c.n < ocupa) poner(&c, "1 1 m 2 2 l 3 1 l n\n");
    poner(&c, "%s/OC /X BDC 1 0 0 rg 60 50 30 40 re f%s\n", activa ? "/G Do " : "", activa ? "" : " EMC");
    texto z = zlib_sin_comprimir(c.b, c.n);
    pdf_flujo(&p, z.b, z.n,
              "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Filter /FlateDecode"
              " /Resources << /Properties << /X 8 0 R >> /XObject << /G 9 0 R >> >>");
    free(c.b);
    free(z.b);
    pdf_objeto(&p, "<< /Type /OCG /Name (a) >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (b) >>");
    pdf_objeto(&p, "%s", e->pertenencia);
    static const char g[] = "0 1 0 rg 10 50 1 1 re f";
    pdf_flujo(&p, g, sizeof(g) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Properties << /X 8 0 R >> >>");
    pdf_acabar(&p);
    return p;
}

static void probar(const estado *e, size_t ocupa, bool activa) {
    static const uint8_t blanco[3] = {255, 255, 255}, rojo[3] = {255, 0, 0}, verde[3] = {0, 255, 0}, azul[3] = {0, 0, 255};
    static uint8_t una[4 * LADO * LADO], px[4 * LADO * LADO];
    pdf p = hacer(e, ocupa, activa);
    const int antes = fallos;
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        for (int vez = 0; vez < 2; vez++) {
            dibujar(d, 0, LADO, LADO, hilos, px);
            comprobar_punto(px, LADO, 0, 25, 70, verde, 0);
            comprobar_punto(px, LADO, 0, 75, 70, e->se_ve ? rojo : blanco, 0);
            comprobar_punto(px, LADO, 0, 50, 20, azul, 0);
            if (hilos == 1 && vez == 0) memcpy(una, px, sizeof(px));
            COMPROBAR(memcmp(una, px, sizeof(px)) == 0, "con %d hilos, vez %d, otra página", hilos, vez + 1);
        }
        bp_close(d);
    }
    if (fallos != antes) fprintf(stderr, "  en %s, %zu bytes%s\n", e->nombre, ocupa, activa ? ", sin cerrar" : "");
    pdf_liberar(&p);
}

int main(void) {
    static const estado todos[] = {
        {"AllOff", "<< /Type /OCMD /OCGs [6 0 R 7 0 R] /P /AllOff >>", "", false},
        {"AnyOff", "<< /Type /OCMD /OCGs [6 0 R 7 0 R] /P /AnyOff >>", "", false},
        {"AllOn", "<< /Type /OCMD /OCGs [6 0 R 7 0 R] /P /AllOn >>", "", true},
        {"AllOn con una apagada", "<< /Type /OCMD /OCGs [6 0 R 7 0 R] /P /AllOn >>", "/OFF [7 0 R]", false},
        {"VE que oculta", "<< /Type /OCMD /VE [/Not 6 0 R] >>", "", false},
        {"VE que no oculta", "<< /Type /OCMD /VE [/Or 6 0 R [/Not 7 0 R]] >>", "", true},
        {"una capa apagada", "<< /Type /OCMD /OCGs 6 0 R >>", "/OFF [6 0 R]", false},
        {"una capa encendida", "<< /Type /OCMD /OCGs 6 0 R >>", "", true},
    };
    for (size_t i = 0; i < sizeof(todos) / sizeof(todos[0]); i++)
        for (int k = 0; k < 6; k++) probar(&todos[i], bytes[k % 3], k >= 3);
    return resultado("capas_formulario");
}
