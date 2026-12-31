/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un fichero con decenas de miles de secciones xref encadenadas por /Prev (Kripta Studios; ISO 32000-1, 7.5.6): cada una ocupa unos
 * bytes, pero leerla cuesta como si llevara muchos más. Se abre enseguida y la página sale. Con las que puede tener un documento que se
 * ha guardado muchas veces, se leen todas. El contenido de la página solo está en la sección más vieja y lo demás también en la más
 * nueva: si no se llega a la vieja, el fichero no se da por bueno a medias. Sale con 0 si todo va bien. */
#include "coste.h"

enum { LADO = 100 };
static const uint8_t VERDE[3] = {0, 255, 0};
static const char *const OBJETOS[] = {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
                                      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>",
                                      "<< /Length 27 >>\nstream\n0 1 0 rg 0 0 100 100 re f  \nendstream"};

static void entrada(texto *t, size_t donde) {
    const uint8_t e[6] = {1, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, 0};
    anadir(t, e, sizeof(e));
}

/* La primera sección, la última que se lee, tiene todos los objetos; las n de detrás, nada que sirva. */
static void cadena(int n, bool flujos, double tope) {
    pdf p = {0};
    for (int i = 0; i < 4; i++) pdf_objeto(&p, "%s", OBJETOS[i]);
    texto e = {0};
    anadir(&e, "\0\0\0\0\0\0", 6);
    for (int i = 0; i < 4; i++) entrada(&e, p.pos[i]);
    size_t antes = p.t.n;
    if (flujos) {
        entrada(&e, antes);
        texto z = zlib_sin_comprimir(e.b, e.n);
        pdf_flujo(&p, z.b, z.n, "/Type /XRef /Size 6 /W [1 4 1] /Root 1 0 R /Filter /FlateDecode");
        free(z.b);
    } else {
        poner(&p.t, "xref\n0 5\n0000000000 65535 f \n");
        for (int i = 0; i < 4; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
        poner(&p.t, "trailer\n<< /Size 5 /Root 1 0 R >>\n");
    }
    for (int i = 0; i < n; i++) {
        const size_t x = p.t.n;
        if (flujos) {
            e.n = 0;
            entrada(&e, x);
            texto z = zlib_sin_comprimir(e.b, e.n);
            poner(&p.t, "5 0 obj\n<< /Type /XRef /Size 6 /W [1 4 1] /Index [5 1] /Root 1 0 R /Prev %zu /Filter /FlateDecode /Length %zu >>\nstream\n",
                  antes, z.n);
            anadir(&p.t, z.b, z.n);
            poner(&p.t, "\nendstream\nendobj\n");
            free(z.b);
        } else {
            poner(&p.t, "xref\n0 0\ntrailer\n<< /Size 5 /Root 1 0 R /Prev %zu >>\n", antes);
        }
        antes = x;
    }
    /* La última actualización: los tres primeros objetos otra vez, y no el contenido. */
    const size_t x = p.t.n;
    if (flujos) {
        e.n = 0;
        for (int i = 0; i < 3; i++) entrada(&e, p.pos[i]);
        texto z = zlib_sin_comprimir(e.b, e.n);
        poner(&p.t, "5 0 obj\n<< /Type /XRef /Size 6 /W [1 4 1] /Index [1 3] /Root 1 0 R /Prev %zu /Filter /FlateDecode /Length %zu >>\nstream\n",
              antes, z.n);
        anadir(&p.t, z.b, z.n);
        poner(&p.t, "\nendstream\nendobj\n");
        free(z.b);
    } else {
        poner(&p.t, "xref\n1 3\n");
        for (int i = 0; i < 3; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
        poner(&p.t, "trailer\n<< /Size 5 /Root 1 0 R /Prev %zu >>\n", antes);
    }
    antes = x;
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", antes);
    char caso[64];
    snprintf(caso, sizeof(caso), "%d secciones, %s", n, flujos ? "flujos" : "tablas");
    ver_coste(caso, &p, LADO, VERDE, tope);
    free(e.b);
    pdf_liberar(&p);
}

/* Pocas secciones que se inflan mucho: 200, cada una con 2 MB de ceros en 32 KB. La página solo está entera si se llega a la más vieja. */
static void pesadas(void) {
    enum { SECCIONES = 200, TRAMOS = 16384 };
    pdf p = {0};
    for (int i = 0; i < 4; i++) pdf_objeto(&p, "%s", OBJETOS[i]);
    size_t antes = p.t.n;
    poner(&p.t, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "trailer\n<< /Size 5 /Root 1 0 R >>\n");
    texto z = {0};
    for (int i = 0; i < TRAMOS; i++) anadir(&z, "\x81\0", 2); /* 128 ceros (7.4.5) */
    anadir(&z, "\x80", 1);
    for (int i = 0; i < SECCIONES; i++) {
        const size_t x = p.t.n;
        poner(&p.t, "5 0 obj\n<< /Type /XRef /Size 6 /W [1 4 1] /Index [5 1] /Root 1 0 R /Prev %zu /Filter /RunLengthDecode /Length %zu >>\nstream\n",
              antes, z.n);
        anadir(&p.t, z.b, z.n);
        poner(&p.t, "\nendstream\nendobj\n");
        antes = x;
    }
    /* La más nueva, con los tres primeros objetos y sin el contenido. */
    const size_t x = p.t.n;
    poner(&p.t, "xref\n1 3\n");
    for (int i = 0; i < 3; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "trailer\n<< /Size 5 /Root 1 0 R /Prev %zu >>\nstartxref\n%zu\n%%%%EOF\n", antes, x);
    ver_coste("200 secciones que se inflan", &p, LADO, VERDE, 1.0);
    free(z.b);
    pdf_liberar(&p);
}

int main(void) {
    for (int flujos = 0; flujos < 2; flujos++) {
        cadena(1000, flujos != 0, 1.0);
        cadena(20000, flujos != 0, 1.0);
        cadena(200000, flujos != 0, 1.0);
    }
    pesadas();
    return resultado("xref_cadena");
}
