/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPXDecode en DeviceN tiene tantas componentes como tintas (Kripta Studios; ISO 32000-1, 7.4.9 y 8.6.6.5), también
 * dos o más de cuatro: cada página pinta una sola tinta, la que elige la función, y tiene que salir con su valor en la
 * mitad izquierda y con la mitad de él en la derecha. */
#include "prueba.h"

enum { LADO = 40, TINTAS = 5 };

/* 8 x 8, sin pérdida y sin transformada: una componente tras otra. */
static const char dos[] =
    "ff4fff51002c000000000008000000080000000000000000000000080000000800000000000000000002070101070101ff52"
    "000c00000001000004040001ff5c00044040ff90000a0000000000560001ff93cfb47c14004a78465fcfe88d200c06a5c018"
    "4849a49c302d1f6239b0fcd88425ff7fcfb48c1150549ef88418168fb1210e110605a3ec473621091d8f00c0829ed28f361f"
    "9b1084bfffd9";
static const char cinco[] =
    "ff4fff5100350000000000080000000800000000000000000000000800000008000000000000000000050701010701010701"
    "01070101070101ff52000c00000001000004040001ff5c00044040ff90000a0000000000b50001ff93cfb45814004a782a44"
    "56100000308eef376780347e8a70907fcfb47c14004a78465fcfe88d200c06a5c0184849a49c302d1f6239b0fcd88425ff7f"
    "c7d44026890cfc844b363ed00c1c229d1c0309094cf38060414f6948fe94f0c0b47d88cfb47c26890cf348b6c3117d600c06"
    "a5c018484bfd6f3c0060063c4a5cd87e6c4212cfb4901150549ef88418168fb127e7e3000017e272ea8dab4fd89425e3c420"
    "0017e272ea8dab4fffd9";

static void probar(const char *hex, int n, const int *valor) {
    for (int k = 0; k < n; k++) {
        uint8_t b[512];
        const size_t nb = de_hex(hex, b, sizeof(b));
        texto t = {0};
        for (int i = 0; i < n; i++) poner(&t, "/T%d ", i);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
        pdf_contenido(&p, "q 40 0 0 40 0 0 cm /I Do Q");
        pdf_flujo(&p, b, nb, "/Type /XObject /Subtype /Image /Width 8 /Height 8 /Filter /JPXDecode "
                  "/ColorSpace [/DeviceN [%s] /DeviceGray 6 0 R]", t.b);
        t.n = 0;
        for (int i = 0; i < n; i++) poner(&t, "0 1 ");
        texto f = {0};
        poner(&f, "{ %d index %d 1 roll ", n - 1 - k, n + 1);
        for (int i = 0; i < n; i++) poner(&f, "pop ");
        poner(&f, "}");
        pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [%s] /Range [0 1]", t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        static uint8_t px[LADO * LADO * 4];
        dibujar_igual(d, 0, LADO, px);
        for (int m = 0; m < 2; m++) {
            const uint8_t v = (uint8_t)(m ? valor[k] / 2 : valor[k]);
            comprobar_punto(px, LADO, 10 * n + k, m ? 34 : 5, 20, (const uint8_t[3]){v, v, v}, 1);
        }
        bp_close(d);
        pdf_liberar(&p);
        free(t.b);
        free(f.b);
    }
}

int main(void) {
    probar(dos, 2, (const int[]){200, 40});
    probar(cinco, TINTAS, (const int[]){250, 200, 150, 100, 50});
    return resultado("jpx_tintas");
}
