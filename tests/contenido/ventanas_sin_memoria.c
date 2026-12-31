/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que una ventana guarda para las siguientes no se queda a medias si falta memoria (Kripta Studios; kripta_ventana_releido.inc y
 * kripta_patron_arbol_ventana.inc): contenidos, formularios sin nada dentro, mallas con función en una máscara, finales de imágenes en
 * línea y árboles de mosaicos. Se pide tres veces la misma ventana y en ellas falla una reserva distinta cada vez, sola o con todas las
 * que siguen; después, ya con memoria, esa y las vecinas tienen que salir como en un documento recién abierto. */
#include "kripta_profile.h"
#include "bp_internal.h"
#include "prueba.h"
#include "falla_memoria.h"

#if FALLA_MEMORIA
enum { LADO = 160, N = 4, W = LADO / N, BYTES = W * W * 4 };

static void comprimido(pdf *p, const texto *t, const char *dic) {
    texto z = zlib_sin_comprimir(t->b, t->n);
    pdf_flujo(p, z.b, z.n, "%s /Filter /FlateDecode", dic);
    free(z.b);
}

/* Parches de Coons, o triángulos sueltos: coordenadas de 8 bits, y uno para la función. */
static texto malla(int tipo, int cuantos, unsigned azar) {
    texto t = {0};
    for (int k = 0; k < cuantos * (tipo == 6 ? 1 : 3); k++) {
        const unsigned char bandera = 0;
        anadir(&t, &bandera, 1);
        for (int i = 0; i < (tipo == 6 ? 24 + 4 : 3); i++) {
            azar = azar * 1103515245u + 12345u;
            const unsigned char b = (unsigned char)(azar >> 16);
            anadir(&t, &b, 1);
        }
    }
    return t;
}

static void documento(pdf *p) {
    texto c = {0}, m;
    memset(p, 0, sizeof *p);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 256 256] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >>"
                  " /Pattern << /P 6 0 R >> /ExtGState << /M << /SMask << /S /Luminosity /G 7 0 R >> >> /N << /SMask /None >> >> >> >>");
    for (int k = 0; k < 6; k++) {
        static const char imagen[] = "78DA158AC10D00301082188CC16E44B7B2D60F846839B249C692F327981AEAA2A7D9ADF8002991165E";
        uint8_t z[80];
        const size_t n = de_hex(imagen, z, sizeof z);
        poner(&c, "q 1 0 0 1 %d %d cm /A Do Q q /M gs .%d .4 .2 rg %d 20 200 200 re f Q ", k * 53 % 230 - 30, k * 97 % 240 - 20, k + 1, k * 9);
        poner(&c, "q 40 0 0 30 %d %d cm BI /W 12 /H 4 /CS /G /BPC 8 /F /Fl ID ", 60 + k * 20, 70 + k * 15);
        anadir(&c, z, n);
        poner(&c, "%s", " EI Q ");
    }
    poner(&c, "%s", "/Pattern cs /P scn 70 70 90 90 re f");
    comprimido(p, &c, "");
    c.n = 0;
    poner(&c, "%s", ".9 .3 .2 rg 3 3 m 50 9 l 28 55 l f 0 .3 .8 RG 2 w 5 50 m 55 8 l S");
    comprimido(p, &c, "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << >>");
    c.n = 0;
    poner(&c, "%s", ".2 .5 .9 rg 4 4 m 9 30 25 33 34 6 c h f 1 .3 .1 RG 1.5 w 2 2 9 7 re S /A Do");
    comprimido(p, &c, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 40 40] /XStep 40.3 /YStep 41.7"
                      " /Resources << /XObject << /A 5 0 R >> >>");
    c.n = 0;
    poner(&c, "%s", "/S sh /T sh");
    comprimido(p, &c, "/Type /XObject /Subtype /Form /BBox [0 0 256 256] /Group << /S /Transparency /CS /DeviceGray >>"
                      " /Resources << /Shading << /S 8 0 R /T 9 0 R >> >>");
#define MALLA(tipo, f) "/ShadingType " tipo " /ColorSpace /DeviceGray /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8" \
                       " /Decode [0 256 0 256 0 1] /Function " f
    m = malla(6, 8, 7);
    comprimido(p, &m, MALLA("6", "<< /FunctionType 2 /Domain [0 1] /N 1.7 /C0 [.1] /C1 [1] >>"));
    free(m.b);
    m = malla(4, 24, 11);
    comprimido(p, &m, MALLA("4", "10 0 R"));
    free(m.b);
    c.n = 0;
    anadir(&c, "\x10\xF0\x40\xC0\x80\xFF\x20\x90", 8);
    comprimido(p, &c, "/FunctionType 0 /Domain [0 1] /Range [0 1] /Size [8] /BitsPerSample 8");
    free(c.b);
    pdf_acabar(p);
}

static int pintar(bp_doc *d, int v, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = 1;
    o.use_viewport = 1;
    o.vx0 = (double)(v % N) / N, o.vx1 = (double)(v % N + 1) / N;
    o.vy0 = (double)(v / N) / N, o.vy1 = (double)(v / N + 1) / N;
    memset(px, 0, BYTES);
    return bp_render_page(d, 0, W, W, &o, px);
}

int main(void) {
    static const int ven[] = {5, 6, 9, 10};
    enum { VEN = sizeof ven / sizeof ven[0] };
    static uint8_t buena[VEN][BYTES], px[BYTES];
    pdf p;
    documento(&p);
    menor = 1; /* la función de una malla pide 24 bytes */
    for (int i = 0; i < VEN; i++) {
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(pintar(d, ven[i], buena[i]) == 0, "la ventana %d", ven[i]);
        bp_close(d);
    }
    int hechas = 0, mal = 0;
    for (seguidas = 0; seguidas < 2; seguidas++) {
        for (cual = cuenta = 0; cuenta >= cual; cual++) { /* hasta que esa petición ya no se hace */
            bp_doc *d = pdf_abrir(&p);
            cuenta = 0;
            activo = 1;
            for (int k = 0; k < 3; k++) (void)pintar(d, ven[0], px);
            activo = 0;
            int otras = 0;
            for (int i = 0; i < VEN; i++) otras += pintar(d, ven[i], px) != 0 || memcmp(px, buena[i], BYTES) != 0;
            bp_close(d);
            hechas++;
            mal += otras > 0;
            if (otras && mal < 12) printf("  falla la reserva %d%s: %d ventanas distintas después\n", cual, seguidas ? " y las siguientes" : "", otras);
        }
    }
    pdf_liberar(&p);
    COMPROBAR(hechas > 200 && !mal, "%d fallos de memoria: %d dejan el documento mal", hechas, mal);
    printf("%d fallos de memoria\n", hechas);
    return resultado("ventanas_sin_memoria");
}
#else
int main(void) {
    printf("ventanas_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
