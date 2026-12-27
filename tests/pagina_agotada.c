/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de una página que descodifica más de lo que puede (Kripta Studios). La página 1 infla más de 2 GB y después usa lo mismo que las
 * otras, que solo se puede leer inflando algo más: sale incompleta, pero las demás tienen que salir como en un documento recién
 * abierto, y sus propias capas ocultas siguen ocultas. Y una a la que le falta poco para agotarse sale igual con cualquier número de
 * hilos, aunque se infle por adelantado un object stream enorme que no usa. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 200, BLANCOS = 300 << 20, OTRAS = 7 };

/* El texto antes (o NULL) y n blancos en formato zlib, con un solo bloque: uno y, detrás, copias de 258 del anterior. */
static texto zlib_blancos_tras(const char *antes, size_t n) {
    texto z = {0};
    uint64_t bits = 0;
    int hay = 0;
    anadir(&z, "\x78\x01", 2);
#define PON(v, k) do { bits |= (uint64_t)(v) << hay; hay += (k); while (hay >= 8) { anadir(&z, &(uint8_t){(uint8_t)bits}, 1); bits >>= 8; hay -= 8; } } while (0)
    PON(3, 3);     /* el último bloque, con los códigos fijos */
    for (const char *c = antes; c && *c; c++) { /* sus códigos fijos, de 8 bits y al revés */
        int v = 0x30 + *c, reves = 0;
        for (int i = 0; i < 8; i++, v >>= 1) reves = reves << 1 | (v & 1);
        PON(reves, 8);
    }
    PON(0x0A, 8);  /* un blanco */
    size_t i = 1;
    for (; i + 258 <= n; i += 258) PON(0xA3, 13); /* 258 bytes a distancia 1 */
    for (; i < n; i++) PON(0x0A, 8);
    PON(0, 7);     /* el final */
    PON(0, 7);
#undef PON
    const uint64_t m = 65521, k = n % (2 * m);
    uint64_t a = 1, b = 0;
    for (const char *c = antes; c && *c; c++) a = (a + (uint8_t)*c) % m, b = (b + a) % m;
    b = (b + a * (n % m) + 32 * ((k * (k + 1) / 2) % m)) % m;
    a = (a + 32 * (n % m)) % m;
    const uint8_t adler[4] = {(uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&z, adler, sizeof(adler));
    return z;
}

static texto zlib_blancos(size_t n) { return zlib_blancos_tras(NULL, n); }

/* Cuatro formularios de 300 MB, que casi llegan al tope, y uno que se ve. En sus recursos hay otro, sin usar, en un object stream de 300. */
static void casi_agotada(void) {
    enum { BLANCOS_F = 5, SE_VE, STM, DENTRO_STM, TABLA };
    static uint8_t uno[LADO * LADO * 4], varios[LADO * LADO * 4];
    static const uint8_t rojo[3] = {255, 0, 0};
    pdf p = {0};
    texto z = zlib_blancos(BLANCOS), s = zlib_blancos_tras("8 0 << /A 1 >>", BLANCOS), c = {0}, x = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 200 200] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 4 0 R /Resources << /XObject << /B %d 0 R /V %d 0 R >> /Properties << /U %d 0 R >> >> >>",
               BLANCOS_F, SE_VE, DENTRO_STM);
    for (int i = 1; i <= 4; i++) poner(&c, "q .9 0 0 .%d 0 0 cm /B Do Q ", i);
    poner(&c, "/V Do");
    pdf_contenido(&p, c.b);
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << >> /Filter /FlateDecode");
    pdf_flujo(&p, "1 0 0 rg 20 20 100 100 re f", 27, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << >>");
    pdf_flujo(&p, s.b, s.n, "/Type /ObjStm /N 1 /First 4 /Filter /FlateDecode");
    const size_t aqui = p.t.n;
    for (int i = 0; i <= TABLA; i++) {
        const size_t v = i == 0 ? 0u : i <= STM ? p.pos[i - 1] : i == TABLA ? aqui : (size_t)STM;
        const uint8_t e[6] = {i == 0 ? 0 : i == DENTRO_STM ? 2 : 1, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, 0};
        anadir(&x, e, sizeof(e));
    }
    poner(&p.t, "%d 0 obj\n<< /Type /XRef /Size %d /W [1 4 1] /Root 1 0 R /Length %zu >>\nstream\n", TABLA, TABLA + 1, x.n);
    anadir(&p.t, x.b, x.n);
    poner(&p.t, "\nendstream\nendobj\nstartxref\n%zu\n%%%%EOF\n", aqui);
    for (int hilos = 1; hilos <= 4; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, hilos, hilos == 1 ? uno : varios);
        bp_close(d);
        if (hilos == 1) comprobar_punto(uno, LADO, 1, 70, 70, rojo, 0);
        else COMPROBAR(memcmp(uno, varios, sizeof(uno)) == 0, "casi agotada: con %d hilos sale otra cosa", hilos);
    }
    free(x.b);
    free(c.b);
    free(s.b);
    free(z.b);
    pdf_liberar(&p);
}

/* Lo que pinta la página i, contando desde 2; la 1 lo pinta todo. */
static const char *const pintan[OTRAS] = {
    "0 0 1 rg BT /F 60 Tf 10 60 Td (ABA) Tj ET ",                          /* una fuente con su /Encoding en un object stream */
    "/GS gs 0 0 1 rg q .9 .1 -.1 .9 100 60 cm /Z Do Q ",                    /* un formulario que hereda el color y se lo da a otro */
    "/OC /O BDC 1 0 0 rg 20 20 100 100 re f EMC 0 1 0 rg 0 0 20 20 re f ", /* una capa oculta, en el object stream */
    "/OC /P BDC 1 0 0 rg 20 20 100 100 re f EMC 0 1 0 rg 0 0 20 20 re f ", /* otra, fuera */
    "/GS gs q .99 .05 -.05 .99 5 20 cm /T Do Q ",                           /* una textura con una letra de esa fuente */
    "/CS cs .2 .7 .3 sc 20 20 100 100 re f ",                               /* un color en un object stream */
    "q .96 .28 -.28 .96 40 -20 cm /H Do Q ",                                /* una hoja girada: va directa, sin textura */
};

enum { FUENTE = 4 + OTRAS, CONTENIDOS, BOMBA = CONTENIDOS + OTRAS + 1, DENTRO, FUERA, TEXTURA, HOJA, OCULTA, MUCHAS, GASTA, OCMD, COMPRIMIDO,
       ENCODING, CAPA, COLOR, XREF };

/* Sin gastar es el mismo dibujo, y la página 1 no se agota. */
static pdf documento(bool gastar) {
    pdf p = {0};
    texto c = {0}, z = zlib_blancos(BLANCOS);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [%d 0 R] /D << /OFF [%d 0 R] >> >> >>", OCULTA, OCULTA);
    for (int i = 0; i <= OTRAS; i++) poner(&c, "%d 0 R ", 3 + i);
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s] /MediaBox [0 0 200 200] >>", OTRAS + 1, c.b);
    for (int i = 0; i <= OTRAS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R /Resources << /Font << /F %d 0 R >> /ExtGState << /GS << /ca .5 >> >> "
                       "/XObject << /B %d 0 R /Z %d 0 R /T %d 0 R /H %d 0 R >> /ColorSpace << /CS %d 0 R >> "
                       "/Properties << /O %d 0 R /P %d 0 R /G %d 0 R >> >> >>",
                   CONTENIDOS + i, FUENTE, BOMBA, FUERA, TEXTURA, HOJA, COLOR, CAPA, OCMD, GASTA);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding %d 0 R /FirstChar 65 /LastChar 66 /Widths [700 700] >>", ENCODING);
    c.n = 0;
    /* de proporciones distintas: con las mismas, la segunda copia usaría la textura de la primera */
    for (int i = 1; gastar && i <= 9; i++) poner(&c, "q .9 0 0 .%d 0 0 cm /B Do Q ", i);
    for (int i = 0; i < 1200; i++) poner(&c, "/OC /G BDC 0 0 1 rg 190 190 5 5 re f EMC ");
    for (int i = 0; i < OTRAS; i++) poner(&c, "q %sQ ", pintan[i]);
    pdf_contenido(&p, c.b);
    for (int i = 0; i < OTRAS; i++) pdf_contenido(&p, pintan[i]);
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << >> /Filter /FlateDecode");
    c.n = 0;
    poner(&c, "5 5 90 90 re f%60000s", " ");
    pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_flujo(&p, "q /Y Do Q", 9, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /Y %d 0 R >> >>", DENTRO);
    c.n = 0;
    poner(&c, "0 0 1 rg 0 0 90 10 re f BT /F 60 Tf 10 20 Td (AB) Tj ET");
    pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 150 100] /Group << /S /Transparency /I true >> "
                            "/Resources << /Font << /F %d 0 R >> >>", FUENTE);
    c.n = 0;
    poner(&c, "0 0 1 RG .5 w 10 10 m 60 170 l 120 40 l 170 180 l S%20000s", " ");
    pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 190 190] /Resources << >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (oculta) >>");
    c.n = 0;
    for (int i = 0; i < 60000; i++) poner(&c, "%d 0 R ", OCULTA);
    pdf_objeto(&p, "[%s]", c.b);
    pdf_objeto(&p, "<< /Type /OCMD /P /AllOff /OCGs %d 0 R >>", MUCHAS);
    pdf_objeto(&p, "<< /Type /OCMD /OCGs [%d 0 R] >>", OCULTA);
    /* los objetos comprimidos */
    const char *const dentro[COLOR - ENCODING + 1] = {"<< /Type /Encoding /Differences [65 /B /A] >>", NULL,
                                                      "[/CalRGB << /WhitePoint [.95 1 1.09] /Gamma [2 2 2] >>]"};
    texto cab = {0}, obj = {0};
    for (int i = 0; i <= COLOR - ENCODING; i++) {
        poner(&cab, "%d %zu ", ENCODING + i, obj.n);
        if (dentro[i]) poner(&obj, "%s ", dentro[i]);
        else poner(&obj, "<< /Type /OCMD /OCGs [%d 0 R] >> ", OCULTA);
    }
    const size_t primero = cab.n;
    anadir(&cab, obj.b, obj.n);
    pdf_flujo(&p, cab.b, cab.n, "/Type /ObjStm /N %d /First %zu", COLOR - ENCODING + 1, primero);
    COMPROBAR(p.n == COMPRIMIDO, "el object stream es el objeto %d y no el %d", p.n, COMPRIMIDO);
    /* la tabla xref, también en un flujo */
    texto x = {0};
    const size_t aqui = p.t.n;
    for (int i = 0; i <= XREF; i++) {
        const size_t v = i == 0 ? 0u : i <= COMPRIMIDO ? p.pos[i - 1] : i == XREF ? aqui : (size_t)COMPRIMIDO;
        const int d = i > COMPRIMIDO && i < XREF ? i - ENCODING : 0;
        const uint8_t e[6] = {i == 0 ? 0 : i > COMPRIMIDO && i < XREF ? 2 : 1, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)d};
        anadir(&x, e, sizeof(e));
    }
    poner(&p.t, "%d 0 obj\n<< /Type /XRef /Size %d /W [1 4 1] /Root 1 0 R /Length %zu >>\nstream\n", XREF, XREF + 1, x.n);
    anadir(&p.t, x.b, x.n);
    poner(&p.t, "\nendstream\nendobj\nstartxref\n%zu\n%%%%EOF\n", aqui);
    free(x.b);
    free(cab.b);
    free(obj.b);
    free(c.b);
    free(z.b);
    return p;
}

int main(void) {
    casi_agotada();
    static uint8_t sola[OTRAS][LADO * LADO * 4], px[LADO * LADO * 4];
    static const uint8_t blanco[3] = {255, 255, 255};
    pdf p = documento(true);
    for (int i = 0; i < OTRAS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 1 + i, LADO, LADO, 1, sola[i]);
        bool algo = false;
        for (size_t k = 0; k < sizeof(px); k += 4) algo = algo || memcmp(sola[i] + k, blanco, 3) != 0;
        COMPROBAR(algo, "la página %d sale en blanco", 2 + i);
        bp_close(d);
    }
    comprobar_punto(sola[2], LADO, 3, 70, 70, blanco, 0);
    comprobar_punto(sola[3], LADO, 4, 70, 70, blanco, 0);
    static uint8_t entera[LADO * LADO * 4];
    pdf sin = documento(false);
    bp_doc *d = pdf_abrir(&sin);
    dibujar(d, 0, LADO, LADO, 1, entera);
    bp_close(d);
    pdf_liberar(&sin);
    d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    COMPROBAR(memcmp(entera, px, sizeof(px)) != 0, "la página 1 no se agota: así no se comprueba nada");
    for (int i = 0; i < OTRAS; i++) {
        dibujar(d, 1 + i, LADO, LADO, 1, px);
        COMPROBAR(memcmp(sola[i], px, sizeof(px)) == 0, "la página %d cambia tras dibujar la que se agota", 2 + i);
    }
    bp_page_box b;
    COMPROBAR(bp_page_info(d, 1, &b) == 0 && b.x1 == 200.0, "ya no se sabe cuánto mide la página");
    bp_close(d);
    pdf_liberar(&p);
    return resultado("pagina_agotada");
}
