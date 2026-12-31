/* SPDX-License-Identifier: AGPL-3.0-only */
/* DCTDecode secuencial al que le falta parte (Kripta Studios; ISO 32000-1, 7.4.8; ITU-T T.81): un JPEG de 64 × 64 que acaba,
 * con su marcador EOI, antes de traer todos los bloques. Lo que no llega se dibuja como un bloque sin coeficientes (128 en
 * cada componente, T.81 A.3.1) y sale igual todas las veces, haya lo que haya en la memoria que se reutiliza. */
#include "prueba.h"

enum { LADO = 64, VECES = 6 };

/* Reserva, llena de 0xA5 y libera bloques de los tamaños que pide una imagen de este lado, para que lo siguiente que se
 * reserve no venga a cero. */
static void ensuciar(void) {
    enum { N = 96 };
    void *p[N];
    for (int i = 0; i < N; i++) {
        const size_t n = i % 3 == 0 ? (size_t)LADO * LADO + 15u : (size_t)64 << (i % 12);
        p[i] = malloc(n);
        if (p[i]) memset(p[i], 0xa5, n);
    }
    for (int i = 0; i < N; i++) free(p[i]);
}

/* El JPEG: `comps` componentes sin submuestreo, intervalos de reinicio de una fila de MCU y un solo barrido, el del primer
 * componente, con `filas` filas de las ocho. Cada fila da el nivel 148: la diferencia DC del primer bloque es 20 («10» y
 * cinco bits) y las demás cero («0»), y cada bloque acaba con el fin de bloque («0»). */
static pdf documento(int comps, int filas) {
    texto j = {0};
    uint8_t cab[128];
    anadir(&j, "\xff\xd8\xff\xdb\x00\x43\x00", 7);
    for (int i = 0; i < 64; i++) anadir(&j, "\x08", 1);
    const uint8_t sof[10] = {0xff, 0xc0, 0, (uint8_t)(8 + 3 * comps), 8, 0, LADO, 0, LADO, (uint8_t)comps};
    anadir(&j, sof, sizeof(sof));
    for (int c = 1; c <= comps; c++) {
        const uint8_t comp[3] = {(uint8_t)c, 0x11, 0};
        anadir(&j, comp, sizeof(comp));
    }
    const size_t n = de_hex("ffc400150001010000000000000000000000000000" "0005"
                            "ffc40014100100000000000000000000000000000000"
                            "ffdd00040008" "ffda0008010100003f00", cab, sizeof(cab));
    anadir(&j, cab, n);
    for (int f = 0; f < filas; f++) {
        const uint8_t rst[2] = {0xff, (uint8_t)(0xd0 + (f + 7) % 8)};
        if (f > 0) anadir(&j, rst, sizeof(rst));
        anadir(&j, "\xa8\x00\x03", 3);
    }
    anadir(&j, "\xff\xd9", 2);

    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Resources << /XObject << /I 5 0 R >> >>"
                   " /Contents 4 0 R >>");
    pdf_contenido(&p, "64 0 0 64 0 0 cm /I Do");
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /%s /Width 64 /Height 64"
              " /BitsPerComponent 8 /Filter /DCTDecode", comps == 1 ? "DeviceGray" : "DeviceRGB");
    pdf_acabar(&p);
    free(j.b);
    return p;
}

/* Las filas de píxeles [0, corte) valen 148 y las demás `resto`; y el dibujo sale idéntico VECES veces, con uno y con ocho
 * hilos, abriendo el documento cada vez y, en las impares, con la memoria ensuciada antes. */
static void caso(const char *nombre, int comps, int filas, int corte, int resto) {
    pdf p = documento(comps, filas);
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int v = 0; v < VECES; v++) {
        if (v & 1) ensuciar();
        bp_doc *d = pdf_abrir(&p);
        uint8_t *q = v ? otra : px;
        memset(q, 0, sizeof(px));
        dibujar(d, 0, LADO, LADO, v & 2 ? 8 : 1, q);
        bp_close(d);
        if (v) COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "%s: el dibujo %d no es igual que el primero", nombre, v + 1);
    }
    int malos = 0, sale[3] = {0}, donde = 0;
    for (int y = 0; y < LADO; y++) {
        const int e = y < corte ? 148 : resto;
        for (int x = 0; x < LADO; x++) {
            const uint8_t *q = px + ((size_t)y * LADO + (size_t)x) * 4u;
            if (abs(q[0] - e) <= 1 && abs(q[1] - e) <= 1 && abs(q[2] - e) <= 1) continue;
            if (!malos++) { sale[0] = q[0]; sale[1] = q[1]; sale[2] = q[2]; donde = y; }
        }
    }
    COMPROBAR(malos == 0, "%s: %d píxeles mal; el primero, en la fila %d, vale (%d, %d, %d) y se esperaba %d", nombre, malos,
              donde, sale[0], sale[1], sale[2], donde < corte ? 148 : resto);
    pdf_liberar(&p);
}

int main(void) {
    caso("entero", 1, 8, LADO, 148);
    /* Faltan cinco de los ocho intervalos de reinicio: detrás del tercero viene EOI en vez de RST2. */
    caso("faltan filas", 1, 3, 24, 128);
    /* Tres componentes y solo el barrido del primero: los otros dos, los de color, se quedan en 128, que es no dar color. */
    caso("faltan componentes", 3, 8, LADO, 148);
    return resultado("jpeg_cortado");
}
