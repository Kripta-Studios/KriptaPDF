/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte con texto (modos 4 a 7) cuando los glifos se solapan (Kripta Studios; ISO 32000-1, 9.3.6). Los
 * contornos de un objeto de texto forman un solo trayecto con la regla no nula. El glifo es una caja de 500 x 1000, en
 * una TrueType que la recorre en sentido horario y en otra que la recorre al revés:
 *   - incrustadas, el sentido es el de cada programa: con el mismo, el solape queda dentro; con sentidos opuestos, fuera
 *     (nota 2 de ISO 32000-2, 9.3.6);
 *   - sin incrustar, el PDF no dice en qué sentido giran sus glifos: se solapen como se solapen, no se quitan nada. Las
 *     caras son las dos de antes, en una carpeta propia, y las de reserva del motor.
 * En los modos 7 y 5, en una cadena y en varias del mismo BT/ET, con 1 y con 8 hilos.
 * Un texto de menos de medio píxel, que no deja tinta, también recorta: de lo que sigue a su ET no queda más que él. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

/* Una TrueType con un solo glifo aparte de .notdef: la caja, de nombre «greater». */
static texto truetype(bool horaria) {
    static const char *const nombres[] = {"glyf", "head", "hhea", "hmtx", "loca", "maxp", "post"};
    enum { N = sizeof(nombres) / sizeof(nombres[0]) };
    static const int dx[2][4] = {{0, 500, 0, -500}, {0, 0, 500, 0}}, dy[2][4] = {{0, 0, 1000, 0}, {0, 1000, 0, -1000}};
    static const unsigned caja[] = {1, 0, 0, 500, 1000, 3, 0};
    texto tabla[N] = {{0}};
    texto *glyf = &tabla[0], *head = &tabla[1], *hhea = &tabla[2], *hmtx = &tabla[3], *loca = &tabla[4];
    texto *maxp = &tabla[5], *post = &tabla[6];
    for (int i = 0; i < 7; i++) be(glyf, caja[i], 2);
    be(glyf, 0x01010101u, 4); /* cuatro puntos de la curva: x e y con dos bytes */
    for (int i = 0; i < 4; i++) be(glyf, (unsigned)dx[horaria][i] & 0xFFFFu, 2);
    for (int i = 0; i < 4; i++) be(glyf, (unsigned)dy[horaria][i] & 0xFFFFu, 2);
    be(glyf, 0, 2);
    be(loca, 0, 4);
    be(loca, 0, 4);
    be(loca, (unsigned)glyf->n, 4);
    be(head, 0x00010000u, 4);
    be(head, 0, 4);
    be(head, 0, 4);
    be(head, 0x5F0F3CF5u, 4);
    be(head, 0, 2);
    be(head, 1000, 2);
    for (int i = 0; i < 17; i++) be(head, i == 15, 2); /* indexToLocFormat: loca de 32 bits */
    be(hhea, 0x00010000u, 4);
    for (int i = 0; i < 15; i++) be(hhea, 0, 2);
    be(hhea, 2, 2);
    for (int i = 0; i < 2; i++) be(hmtx, 500u << 16, 4);
    be(maxp, 0x00010000u, 4);
    be(maxp, 2, 2);
    for (int i = 0; i < 13; i++) be(maxp, 0, 2);
    be(post, 0x00020000u, 4);
    for (int i = 0; i < 7; i++) be(post, 0, 4);
    static const unsigned indices[] = {2, 0, 33}; /* dos glifos: .notdef y greater */
    for (int i = 0; i < 3; i++) be(post, indices[i], 2);

    texto t = {0};
    be(&t, 0x00010000u, 4);
    be(&t, N, 2);
    be(&t, 0, 4);
    be(&t, 0, 2);
    unsigned pos = 12 + 16 * N;
    for (int i = 0; i < N; i++) {
        anadir(&t, nombres[i], 4);
        be(&t, 0, 4);
        be(&t, pos, 4);
        be(&t, (unsigned)tabla[i].n, 4);
        pos += ((unsigned)tabla[i].n + 3u) & ~3u;
    }
    for (int i = 0; i < N; i++) {
        anadir(&t, tabla[i].b, tabla[i].n);
        while (t.n & 3u) be(&t, 0, 1);
        free(tabla[i].b);
    }
    return t;
}

/* Las caras de la carpeta de trabajo, con los nombres que se buscan en cada sistema. */
static const struct {
    const char *fichero;
    bool horaria;
} caras[] = {
    {"Arial.ttf", true}, {"LiberationSans-Regular.ttf", true},
    {"Times New Roman.ttf", false}, {"times.ttf", false}, {"LiberationSerif-Regular.ttf", false},
};
enum { NCARAS = sizeof(caras) / sizeof(caras[0]) };

/* Las fuentes: /H y /A, incrustadas, horaria y antihoraria; /SH y /SA, sin incrustar, con esas mismas cajas; /Z y /S,
 * ZapfDingbats y Symbol. Las cajas de los casos van de x = 10 a 60 y de x = 40 a 90, y de y = 10 a 90 más o menos. */
#define UNO " 100 Tf 1 0 0 1 10 5 Tm (>) Tj "
#define DOS " 100 Tf 1 0 0 1 40 -5 Tm (>) Tj "
static const struct {
    const char *nombre, *a, *b; /* los dos glifos; b vacío: los dos en a */
    bool dentro;                /* ¿queda el solape? */
} casos[] = {
    {"incrustadas, el mismo sentido", "/H" UNO, "/H" DOS, true},
    {"incrustadas, el mismo sentido (antihorario)", "/A" UNO, "/A" DOS, true},
    {"incrustadas, en una cadena", "/H 100 Tf -20 Tc 1 0 0 1 10 0 Tm (>>) Tj 0 Tc ", "", true},
    {"incrustadas, en un TJ", "/A 100 Tf 1 0 0 1 10 0 Tm [(>) 200 (>)] TJ ", "", true},
    {"incrustadas, sentidos opuestos", "/H" UNO, "/A" DOS, false},
    {"sustitutas, el mismo sentido", "/SH" UNO, "/SH" DOS, true},
    {"sustitutas, el mismo sentido (antihorario)", "/SA" UNO, "/SA" DOS, true},
    {"sustitutas, en una cadena", "/SA 100 Tf -20 Tc 1 0 0 1 10 0 Tm (>>) Tj 0 Tc ", "", true},
    {"sustitutas, sentidos opuestos", "/SH" UNO, "/SA" DOS, true},
    {"sustitutas, sentidos opuestos, al revés", "/SA" UNO, "/SH" DOS, true},
    {"sustitutas, en espejo las dos", "/SH 100 Tf -1 0 0 1 60 5 Tm (>) Tj ", "/SA 100 Tf -1 0 0 1 90 -5 Tm (>) Tj ", true},
    {"sustitutas, con Tz negativo las dos", "-100 Tz /SH 100 Tf 1 0 0 1 60 5 Tm (>) Tj ",
     "-100 Tz /SA 100 Tf 1 0 0 1 90 -5 Tm (>) Tj ", true},
    {"las de reserva", "/S 120 Tf 1 0 0 1 10 10 Tm (S) Tj ", "/Z 100 Tf 1 0 0 1 15 15 Tm (n) Tj ", true},
};
enum { NC = sizeof(casos) / sizeof(casos[0]), MODOS = 2, NPAG = 3 * MODOS * NC };

static pdf pdf_de_prueba(const texto t[2]) {
    static const char *const base[] = {"/BaseFont /Arial", "/BaseFont /TimesNewRoman"};
    enum { F = 3 + 2 * NPAG };
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) { /* de cada caso y modo: los dos glifos, el primero y el segundo */
        const char *a = casos[i / (3 * MODOS)].a, *b = casos[i / (3 * MODOS)].b;
        texto c = {0};
        poner(&c, "0.5 w 0 0 1 RG BT %d Tr %s%s ET 0 0 1 rg 0 0 100 100 re f", i / 3 % MODOS ? 5 : 7, i % 3 == 2 ? "" : a,
              i % 3 == 1 ? "" : b);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font <<"
                       " /H %d 0 R /A %d 0 R /SH %d 0 R /SA %d 0 R /S << /Type /Font /Subtype /Type1 /BaseFont /Symbol >>"
                       " /Z << /Type /Font /Subtype /Type1 /BaseFont /ZapfDingbats >> >> >> >>",
                   4 + 2 * i, F, F + 1, F + 2, F + 3);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont /Caja%d /FirstChar 62 /LastChar 62 /Widths [500]"
                       " /Encoding /WinAnsiEncoding /FontDescriptor %d 0 R >>", k, F + 4 + k);
    }
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType %s /FirstChar 62 /LastChar 62 /Widths [500]"
                       " /Encoding /WinAnsiEncoding >>", base[k]);
    }
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja%d /Flags 32 /FontFile2 %d 0 R >>", k, F + 6 + k);
    }
    for (int k = 0; k < 2; k++) pdf_flujo(&p, t[k].b, t[k].n, "/Length1 %zu", t[k].n);
    pdf_acabar(&p);
    return p;
}

static void pagina(bp_doc *d, int i, uint8_t px[LADO * LADO * 4]) {
    static uint8_t ocho[LADO * LADO * 4];
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.font_dir = ".";
    o.num_threads = 1;
    COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, px) == 0, "bp_render_page de la página %d", i);
    o.num_threads = 8;
    COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, ocho) == 0, "bp_render_page de la página %d", i);
    COMPROBAR(memcmp(px, ocho, sizeof(ocho)) == 0, "página %d: distinta con 1 y con 8 hilos", i);
}

static bool azul(const uint8_t *p) { return p[0] == 0 && p[1] == 0 && p[2] == 255; }

static void diminuto(void) {
    static const char *const textos[] = {"BT /S 0.4 Tf 7 Tr 50 50 Td (S) Tj ET", "BT 7 Tr /S 0.4 Tf 1 0 0 1 50 50 Tm (S) Tj ET",
                                         "BT /S 40 Tf 7 Tr 0.01 0 0 0.01 50 50 Tm [(S) 10 (S)] TJ ET",
                                         "BT /S 0.1 Tf 7 Tr 50 50 Td (S) Tj ET", "BT /S 0 Tf 7 Tr 50 50 Td (S) Tj ET"};
    enum { N = sizeof(textos) / sizeof(textos[0]) };
    pdf p = {0};
    pdf_arbol(&p, N, 3, 2);
    for (int i = 0; i < N; i++) {
        char c[160];
        snprintf(c, sizeof(c), "%s 0 0 1 rg 0 0 100 100 re f", textos[i]);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font <<"
                       " /S << /Type /Font /Subtype /Type1 /BaseFont /Symbol >> >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, c);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        static uint8_t px[LADO * LADO * 4];
        pagina(d, i, px);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[4 * k] < 128;
        COMPROBAR(tinta <= 1, "%s: no recorta, quedan %d píxeles", textos[i], tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t px[3][LADO * LADO * 4];
    texto t[2] = {truetype(true), truetype(false)};
    for (int i = 0; i < NCARAS; i++) {
        const texto *c = &t[!caras[i].horaria];
        FILE *f = fopen(caras[i].fichero, "wb");
        COMPROBAR(f && fwrite(c->b, 1, c->n, f) == c->n, "no se puede escribir %s", caras[i].fichero);
        if (f) fclose(f);
    }
    pdf p = pdf_de_prueba(t);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NC * MODOS; i++) {
        const char *nombre = casos[i / MODOS].nombre;
        const bool cadena = !*casos[i / MODOS].b;
        for (int k = 0; k < 3; k++) pagina(d, 3 * i + k, px[k]);
        int solape = 0, quedan = 0, de_mas = 0;
        for (int j = 0; j < LADO * LADO; j++) {
            const int x = j % LADO, y = j / LADO;
            /* en una cadena no se dibujan por separado: las cajas van de 10 a 60 y de 40 a 90 */
            const bool a = cadena ? x > 11 && x < 58 && y > 1 && y < 98 : azul(&px[1][4 * j]);
            const bool b = cadena ? x > 41 && x < 88 && y > 1 && y < 98 : azul(&px[2][4 * j]);
            const bool dentro = azul(&px[0][4 * j]);
            solape += a && b;
            quedan += a && b && dentro;
            de_mas += (a != b) && !dentro;
        }
        COMPROBAR(solape > 200, "%s (Tr %d): los glifos solo se solapan en %d píxeles", nombre, i % MODOS ? 5 : 7, solape);
        /* con sentidos opuestos queda lo que pinta el trazo del modo 5 */
        COMPROBAR(casos[i / MODOS].dentro ? quedan == solape : quedan < solape / 4,
                  "%s (Tr %d): del solape, %d píxeles, quedan %d", nombre, i % MODOS ? 5 : 7, solape, quedan);
        COMPROBAR(de_mas == 0, "%s (Tr %d): faltan %d píxeles de un solo glifo", nombre, i % MODOS ? 5 : 7, de_mas);
    }
    bp_close(d);
    pdf_liberar(&p);
    for (int i = 0; i < NCARAS; i++) remove(caras[i].fichero);
    for (int k = 0; k < 2; k++) free(t[k].b);
    diminuto();
    return resultado("recorte_texto");
}
