/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del /Contents grande (Kripta Studios), el que se descomprime y tokeniza por trozos en varios hilos: el
 * dibujo es el mismo con 1, 4 y 8 hilos, en un flujo y en tres. Los flujos son Deflate sin compresión, para pasar del
 * umbral (4 MiB) y saber qué cae en cada corte (un trozo es 1 MiB de contenido): entre Tj y ET, dentro de ET, en un
 * blanco largo entre los dos, entre h y f de un polígono de menos de un píxel y dentro de un diccionario de
 * propiedades. El resto es, en todas sus escrituras:
 *  - texto de 0.2 px seguido de ET, que no se dibuja: la mitad izquierda de la página queda blanca;
 *  - cajas escritas con m, l y h, en los dos sentidos, trazadas a rayas o rellenas unas sobre otras;
 *  - contenido marcado con diccionarios de propiedades, con delimitadores en cadenas y comentarios.
 * Además, un flujo único cortado a la mitad o con un bloque dañado, que se dibuja hasta el daño y una sola vez (la
 * caja roja translúcida del principio lo dice), y uno con cierres sueltos. Y una página que se dibuja muchas veces
 * seguidas: lo gastado en sus formularios no se arrastra de un dibujo a otro. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, TROZO = 1 << 20 };

typedef enum dano { ENTERO, CORTADO, BLOQUE_ROTO, CIERRES } dano;

/* Comentario hasta que falten `antes` bytes para el siguiente múltiplo de TROZO. */
static void rellenar(texto *d, size_t antes) {
    size_t fin = (d->n / TROZO + 1) * TROZO - antes;
    hacer_sitio(d, fin - d->n);
    d->b[d->n++] = '%';
    while (d->n < fin - 1) d->b[d->n++] = '.';
    d->b[d->n++] = '\n';
}

/* Pone `a` justo antes del corte y `b` justo después. */
static void en_el_corte(texto *d, const char *a, const char *b) {
    rellenar(d, strlen(a));
    poner(d, "%s", a);
    poner(d, "%s", b);
}

static void cortes(texto *d, int k) {
    static const char texto[] = "BT /F 0.2 Tf 10 20 Td (MMMMMMMMMMMMMMMM) Tj";
    char blanco[256];
    switch (k % 6) {
    case 0: en_el_corte(d, texto, "\nET\n"); break;
    case 1: en_el_corte(d, "BT /F 0.2 Tf 10 30 Td [(MMMMMMMM) 5 (MMMMMMMM)] TJ ", "ET\n"); break;
    case 2: en_el_corte(d, "BT /F 0.2 Tf 10 40 Td <4D4D4D4D4D4D4D4D> Tj E", "T\n"); break;
    case 3:
        memset(blanco, ' ', 200);
        blanco[200] = '\0';
        rellenar(d, strlen(texto) + 100);
        poner(d, "%s", texto);
        poner(d, "%s", blanco);
        poner(d, "ET\n");
        break;
    case 4: en_el_corte(d, "0 0 1 rg 120.2 20.2 m 120.9 20.3 l 120.4 20.8 l h", "\nf\n"); break;
    case 5: en_el_corte(d, "/Span << /A [1 << /B (>>\\)) >>] /C <3E3E> % >>\n", "/D 1 >> BDC EMC\n"); break;
    }
}

static void figuras(texto *d, int k) {
    static const char *const letra[] = {"(MM\\115M) Tj", "<4D4D4D4D> Tj", "[(MM) -20 (MM)] TJ", "(MMMM) Tj", "[ (MMMM) ]TJ"};
    int x = 5 + k * 7 % 80, y = 5 + k * 13 % 190, u = 105 + k * 11 % 60, v = 5 + k * 17 % 130;
    poner(d, "BT /F 0.2 Tf 1 0 0 1 %d %d Tm %s\nET\n", x, y, letra[k % 5]);
    if (k % 60 == 30) {
        static const char *const marca[] = {"/Span <</Lang(es)>> BDC EMC\n", "/P << /A << /B (>> \\) f) >> % >> f\n>>BDC\nEMC\n",
                                            "/F<</Alt<3E3E>/N[1 null(>)]>>DP\n"};
        poner(d, "%s", marca[k / 60 % 3]);
    }
    if (k % 40 == 0) { /* la caja va detrás de un triángulo: no puede ir al lote de rectángulos */
        poner(d, "[5 3] 0 d %d %d m %d %d l %d %d l h %d %d m %d %d l %d %d l %d %d l h S [] 0 d\n",
              u, v, u + 4, v, u, v + 4, u + 20, v + 9, u + 20, v + 2, u + 6, v + 2, u + 6, v + 9);
    }
    if (k % 40 == 20) { /* dos cajas que se pisan, en sentidos opuestos: el hueco común no se rellena */
        poner(d, "0 0.6 0 rg %d %d m %d %d l %d %d l %d %d l h %d %d m %d %d l %d %d l %d %d l h f\n",
              u, v, u + 8, v, u + 8, v + 8, u, v + 8, u + 4, v + 4, u + 4, v + 12, u + 12, v + 12, u + 12, v + 4);
    }
}

static texto contenido(size_t n, int flujo, dano que) {
    texto d = {0};
    if (flujo == 0) poner(&d, "/G gs 1 0 0 rg 150 150 40 40 re f /N gs 0 g\n");
    for (int k = 0; d.n < n; k++) {
        if (TROZO - d.n % TROZO < 1024) cortes(&d, (int)(d.n / TROZO) + flujo);
        figuras(&d, k + 1000 * flujo);
        if (que == CIERRES && k % 5000 == 0) poner(&d, ") } ] > {\n");
    }
    return d;
}

static pdf pdf_de_prueba(int flujos, dano que) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /Font << /F << /Type /Font"
                   " /Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /G << /ca 0.5 >> /N << /ca 1 >> >> >>"
                   " /Contents %s >>", LADO, LADO, flujos == 1 ? "4 0 R" : "[4 0 R 5 0 R 6 0 R]");
    for (int f = 0; f < flujos; f++) {
        texto c = contenido((size_t)(flujos == 1 ? 25 : 9) * TROZO / 4, f, que);
        texto z = zlib_sin_comprimir(c.b, c.n);
        /* el complemento de la longitud del bloque de en medio */
        if (que == BLOQUE_ROTO) z.b[2 + c.n / 2 / BLOQUE_ZLIB * (BLOQUE_ZLIB + 5) + 3] ^= 0x10;
        pdf_flujo(&p, z.b, que == CORTADO ? z.n * 4 / 5 : z.n, "/Filter /FlateDecode");
        free(c.b);
        free(z.b);
    }
    pdf_acabar(&p);
    return p;
}

static void probar(const pdf *p, const char *caso) {
    static uint8_t px[3][LADO * LADO * 4];
    static const int hilos[3] = {1, 4, 8};
    bp_doc *d = pdf_abrir(p);
    for (int h = 0; h < 3; h++) {
        dibujar(d, 0, LADO, LADO, hilos[h], px[h]);
        int distintos = 0;
        for (size_t i = 0; i < LADO * LADO; i++) distintos += memcmp(px[h] + i * 4, px[0] + i * 4, 4) != 0;
        COMPROBAR(distintos == 0, "%s: %d píxeles distintos con 1 y con %d hilos", caso, distintos, hilos[h]);
    }
    int pintados = 0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO / 2; x++) pintados += px[0][(y * LADO + x) * 4 + 1] != 255;
    }
    COMPROBAR(pintados == 0, "%s: %d píxeles pintados por texto de 0.2 px", caso, pintados);
    const uint8_t *c = px[2] + ((LADO - 185) * LADO + 185) * 4;
    COMPROBAR(c[0] == 255 && abs((int)c[1] - 128) <= 2 && abs((int)c[2] - 128) <= 2,
              "%s: la caja del principio es (%d, %d, %d), se esperaba (255, 128, 128)", caso, c[0], c[1], c[2]);
    bp_close(d);
}

/* Un formulario que hereda el color, llamado con muchos distintos, y el mismo contenido una y otra vez. */
static void probar_seguidas(void) {
    static uint8_t ref[LADO * LADO * 4], px[LADO * LADO * 4];
    texto c = {0};
    for (int k = 0; k < 400; k++) {
        poner(&c, "%.3f %.3f %.3f rg q 1 0 0 1 %d 0 cm /F Do Q\n", (k * 7 % 400) / 400.0, 0.5, k / 400.0, k % 3);
    }
    poner(&c, "1 0 0 rg /F Do\n");
    for (int k = 0; k < 5; k++) rellenar(&c, 0);
    texto z = zlib_sin_comprimir(c.b, c.n);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /XObject << /F 5 0 R >> >>"
                   " /Contents 4 0 R >>", LADO, LADO);
    pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
    static const char forma[] = "5 5 190 190 re f";
    pdf_flujo(&p, forma, sizeof(forma) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, ref);
    const uint8_t *m = ref + (LADO / 2 * LADO + LADO / 2) * 4;
    COMPROBAR(m[0] == 255 && m[1] == 0 && m[2] == 0, "seguidas: el centro es (%d, %d, %d)", m[0], m[1], m[2]);
    for (int i = 0; i < 24; i++) {
        dibujar(d, 0, LADO, LADO, 8, px);
        const bool igual = memcmp(px, ref, sizeof(ref)) == 0;
        COMPROBAR(igual, "seguidas: el dibujo %d con 8 hilos no es el de 1", i + 1);
        if (!igual) break;
    }
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
    free(z.b);
}

int main(void) {
    static const struct { const char *nombre; int flujos; dano que; } casos[] = {
        {"un flujo", 1, ENTERO}, {"tres flujos", 3, ENTERO}, {"un flujo cortado", 1, CORTADO},
        {"un flujo con un bloque roto", 1, BLOQUE_ROTO}, {"un flujo con cierres sueltos", 1, CIERRES},
    };
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        pdf p = pdf_de_prueba(casos[i].flujos, casos[i].que);
        probar(&p, casos[i].nombre);
        pdf_liberar(&p);
    }
    probar_seguidas();
    return resultado("contenido_grande");
}
