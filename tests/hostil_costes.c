/* SPDX-License-Identifier: AGPL-3.0-only */
/* Ficheros pequeños que piden un trabajo sin medida (Kripta Studios): se dibujan enseguida, y bien donde hay algo que ver.
 *  - un JPEG progresivo grande con cientos de barridos sin datos;
 *  - miles de contenidos sin endstream: con una /Length que pasa del final del fichero, sin /Length, y sin endobj siquiera.
 * Y un flujo mal acabado que lleva dentro lo que parecen otros objetos. Sale con 0 si todo va bien. */
#include <time.h>

#include "prueba.h"

enum { LADO = 600 };
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
enum { LENTO = 10 };
#else
enum { LENTO = 1 };
#endif
static uint8_t px[LADO * LADO * 4];

/* Dibuja la página en menos de `tope` segundos de CPU; en (x, y), si color no es NULL, tiene que haber ese color (±2). */
static void ver(const char *caso, const void *datos, size_t n, int x, int y, const int *color, double tope) {
    char err[256] = {0};
    const clock_t t0 = clock();
    bp_doc *d = bp_open_memory(datos, n, err, sizeof(err));
    COMPROBAR(d, "%s: no se abre: %s", caso, err);
    if (!d) return;
    dibujar(d, 0, LADO, LADO, 4, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    const uint8_t *c = px + 4 * (y * LADO + x);
    for (int k = 0; color && k < 3; k++) {
        COMPROBAR(abs(c[k] - color[k]) <= 2, "%s: en (%d, %d) hay %d,%d,%d", caso, x, y, c[0], c[1], c[2]);
    }
    COMPROBAR(t <= LENTO * tope, "%s: %.2f s de CPU", caso, t);
    bp_close(d);
}

static void ver_pdf(const char *caso, pdf *p, int x, int y, const int *color, double tope) {
    pdf_acabar(p);
    ver(caso, p->t.b, p->t.n, x, y, color, tope);
    pdf_liberar(p);
}

static void pagina(pdf *p, const char *recursos, const texto *c) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << %s >> >>", recursos);
    pdf_flujo(p, c->b, c->n, "%s", "");
}

static void jpeg_barridos(void) {
    enum { W = 6000, BARRIDOS = 900 };
    texto j = {0};
    uint8_t dqt[7 + 64] = {0xff, 0xd8, 0xff, 0xdb, 0, 67, 0};
    memset(dqt + 7, 16, 64);
    anadir(&j, dqt, sizeof(dqt));
    const uint8_t sof2[19] = {0xff, 0xc2, 0, 17, 8, W >> 8, W & 255, W >> 8, W & 255, 3, 1, 0x11, 0, 2, 0x11, 0, 3, 0x11, 0};
    anadir(&j, sof2, sizeof(sof2));
    const uint8_t dht[22] = {0xff, 0xc4, 0, 20, 0, 1};
    anadir(&j, dht, sizeof(dht));
    for (int i = 0; i < BARRIDOS; i++) {
        const uint8_t sos[14] = {0xff, 0xda, 0, 12, 3, 1, 0, 2, 0, 3, 0, 0, 0, i ? 0x10 : 0};
        anadir(&j, sos, sizeof(sos));
        anadir(&j, "\0\0\0\0\0\0\0\0", 8);
    }
    anadir(&j, "\xff\xd9", 2);
    pdf p = {0};
    texto c = {0};
    poner(&c, "600 0 0 600 0 0 cm /I Do");
    pagina(&p, "/XObject << /I 5 0 R >>", &c);
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB"
              " /Filter /DCTDecode /DecodeParms << /ColorTransform 0 >>", W, W);
    free(c.b);
    free(j.b);
    const int gris[3] = {128, 128, 128};
    ver_pdf("JPEG de cientos de barridos", &p, LADO / 2, LADO / 2, gris, 2.0);
}

/* n contenidos escritos con `dic` y acabados en `fin`; el último pinta el centro de rojo. */
static void sin_final(const char *caso, int n, const char *dic, const char *fin) {
    texto t = {0};
    poner(&t, "%%PDF-1.7\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
              "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents [");
    for (int i = 0; i < n; i++) poner(&t, "%d 0 R ", 10 + i);
    poner(&t, "] >>\nendobj\n");
    for (int i = 0; i < n; i++) {
        poner(&t, "%d 0 obj\n<< %s >>\nstream\n%s\n%s", 10 + i, dic, i == n - 1 ? "1 0 0 rg 200 200 200 200 re f" : "0 0 9 9 re f", fin);
    }
    poner(&t, "\n%%%%EOF\n");
    const int rojo[3] = {255, 0, 0};
    ver(caso, t.b, t.n, LADO / 2, LADO / 2, rojo, 15.0);
    free(t.b);
}

/* Un flujo que lleva dentro lo que parecen finales y principios de otros objetos, pocos o muchos (pdfTeX los pone como
 * comentarios en sus object streams), se lee entero aunque a su /Length no la siga un endstream como es debido o no la tenga:
 * la tabla de referencias no lleva a ninguno de ellos. */
static void objetos_dentro(void) {
    static const char *const finales[] = {"endstreamendobj\n", "                        \nendstream\nendobj\n", "\nendobj\n"};
    for (int caso = 0; caso < 10; caso++) {
        const int k = caso % 5 % 3, largo = caso % 5 < 3, veces = caso < 5 ? 1 : 40; /* sin /Length hace falta algún endstream */
        texto t = {0}, d = {0};
        size_t pos[5] = {0};
        poner(&d, "0 0 1 rg\n");
        for (int i = 0; i < veces; i++) poner(&d, "%% %d 0 obj\n%%\nendobj\n%d 0 obj\n", i + 1, i + 1);
        poner(&d, "200 200 200 200 re f\n");
        poner(&t, "%%PDF-1.7\n");
        pos[1] = t.n;
        poner(&t, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
        pos[2] = t.n;
        poner(&t, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
        pos[3] = t.n;
        poner(&t, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R >>\nendobj\n");
        pos[4] = t.n;
        poner(&t, "4 0 obj\n<< ");
        if (largo) poner(&t, "/Length %d ", (int)d.n);
        poner(&t, ">>\nstream\n%s%s", d.b, finales[k]);
        const size_t xref = t.n;
        poner(&t, "xref\n0 5\n0000000000 65535 f \n");
        for (int i = 1; i < 5; i++) poner(&t, "%010d 00000 n \n", (int)pos[i]);
        poner(&t, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", (int)xref);
        const int azul[3] = {0, 0, 255};
        ver("objetos dentro de un flujo", t.b, t.n, LADO / 2, LADO / 2, azul, 5.0);
        free(t.b);
        free(d.b);
    }
}

/* El último contenido escrito en el fichero, sin final, llega hasta el %%EOF; el que lo sigue en la página se dibuja igual. */
static void sin_final_y_otro(void) {
    texto t = {0};
    size_t pos[6] = {0};
    static const char *const objetos[] = {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                                          "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents [5 0 R 4 0 R] >>",
                                          "<< /Length 36 >>\nstream\n1 0 0 rg 200 200 200 200 re f       \nendstream",
                                          "<< >>\nstream\n0 0 1 rg 0 0 100 100 re f"};
    poner(&t, "%%PDF-1.7\n");
    for (int i = 0; i < 5; i++) {
        pos[i + 1] = t.n;
        poner(&t, "%d 0 obj\n%s\nendobj\n", i + 1, objetos[i]);
    }
    const size_t xref = t.n;
    poner(&t, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 1; i < 6; i++) poner(&t, "%010d 00000 n \n", (int)pos[i]);
    poner(&t, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", (int)xref);
    const int rojo[3] = {255, 0, 0};
    ver("contenido sin final y otro detrás", t.b, t.n, LADO / 2, LADO / 2, rojo, 5.0);
    free(t.b);
}

int main(void) {
    jpeg_barridos();
    sin_final("/Length que pasa del final", 30000, "/Length 999999999", "endobj\n");
    sin_final("sin /Length", 30000, "", "endobj\n");
    sin_final("sin /Length ni endobj", 30000, "", "");
    objetos_dentro();
    sin_final_y_otro();
    return resultado("hostil_costes");
}
