/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de lo que una página deja a las siguientes (Kripta Studios). Lo que una no llega a hacer porque ha gastado lo suyo no se
 * recuerda como si fuera así:
 *  1. Una página con 60 letras muy caras, que no le caben todas: la última se queda sin construir. La página 2, con esa letra
 *     sola, tiene que salir como en un documento recién abierto; y la 1, igual cada vez que se dibuja, aunque la letra que le
 *     faltaba ya esté guardada. La 3 es como la 1, con las otras 59 en un formulario que se guarda dibujado.
 *  2. Una capa oculta sigue oculta aunque otra página haya gastado los pasos que tiene para decidir cuáles se ven.
 *  3. Un texto que recorta y no acaba (sin ET) no recorta la página siguiente, tampoco la de otro documento, ni lo que va detrás
 *     del formulario que lo lleva.
 *  4. Una expresión de capas con muchos niveles da lo mismo se pregunte antes o después por una de las de dentro.
 *  5. Un documento que lleva mucho tiempo abierto sigue diciendo cuánto miden sus páginas. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 100, CARAS = 60, GLIFOS = CARAS + 1 }; /* 0, .notdef; las demás, cajas, y todas caras */

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}
static void operando(texto *t, unsigned v) {
    be(t, 29, 1);
    be(t, v, 4);
}
/* Un INDEX de n elementos: los que hay en t, que acaban en fin[i]. */
static void indice(texto *a, const texto *t, const size_t *fin, int n) {
    be(a, (unsigned)n, 2);
    be(a, 2, 1);
    be(a, 1, 2);
    for (int i = 0; i < n; i++) be(a, (unsigned)fin[i] + 1u, 2);
    anadir(a, t->b, t->n);
}

/* Un CFF con la codificación y el charset predefinidos (el código 32 + g - 1 es el glifo g). Las letras caras llaman a cuatro
 * subrutinas metidas una en otra, 33 veces cada una: 3,7 millones de pasos, casi los que puede dar una letra. */
static texto fuente(void) {
    enum { SUBRUTINAS = 5, VECES = 33 };
    texto s = {0}, g = {0}, si = {0}, gi = {0}, t = {0};
    size_t sf[SUBRUTINAS], gf[GLIFOS];
    for (int i = 0; i < SUBRUTINAS; i++) {
        for (int k = 0; i + 1 < SUBRUTINAS && k < VECES; k++) {
            be(&s, 32u + (unsigned)(i + 1), 1); /* la subrutina i + 1, menos 107 */
            be(&s, 29, 1);                      /* callgsubr */
        }
        be(&s, 11, 1); /* return */
        sf[i] = s.n;
    }
    for (int i = 0; i < GLIFOS; i++) {
        if (i > 0) { /* 0 0 rmoveto 1000 1000 -1000 hlineto */
            be(&g, 0x8B8B15u, 3);
            be(&g, 0x1C03E8u, 3);
            be(&g, 0x1C03E8u, 3);
            be(&g, 0x1CFC1806u, 4);
            be(&g, 32u << 8 | 29u, 2);
        }
        be(&g, 14, 1); /* endchar */
        gf[i] = g.n;
    }
    indice(&si, &s, sf, SUBRUTINAS);
    indice(&gi, &g, gf, GLIFOS);
    const unsigned glifos = 4 + 6 + 5 + 17 + 2 + (unsigned)si.n;
    be(&t, 0x01000401u, 4); /* versión 1.0, cabecera de 4 bytes */
    be(&t, 0x00010101u, 4); /* nombres: uno, «P» */
    be(&t, 0x0250u, 2);
    be(&t, 0x00010101u, 4); /* Top DICT: uno, de 17 bytes */
    be(&t, 18, 1);
    operando(&t, glifos);
    be(&t, 17, 1); /* CharStrings */
    operando(&t, 4);
    operando(&t, glifos + (unsigned)gi.n);
    be(&t, 18, 1); /* Private */
    be(&t, 0, 2);  /* sin cadenas */
    anadir(&t, si.b, si.n);
    COMPROBAR(t.n == glifos, "los glifos están en %zu y no en %u", t.n, glifos);
    anadir(&t, gi.b, gi.n);
    be(&t, 0x1C03E814u, 4); /* defaultWidthX 1000 */
    free(s.b);
    free(g.b);
    free(si.b);
    free(gi.b);
    return t;
}

static pdf pdf_de_letras(void) {
    pdf p = {0};
    texto anchos = {0}, c = {0}, f = fuente();
    pdf_arbol(&p, 3, 3, 1);
    for (int i = 0; i < 3; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font << /F 6 0 R >> "
                       "/XObject << /X 12 0 R >> /ExtGState << /A << /ca .5 >> >> >> >>",
                   9 + i);
    for (int i = 0; i < GLIFOS - 1; i++) poner(&anchos, "1000 ");
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /P /FirstChar 32 /LastChar %d /Widths [%s] /FontDescriptor 7 0 R >>",
               32 + GLIFOS - 2, anchos.b);
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /P /Flags 4 /FontBBox [0 0 1000 1000] /ItalicAngle 0 /Ascent 1000 "
                   "/Descent 0 /CapHeight 1000 /StemV 80 /FontFile3 8 0 R >>");
    pdf_flujo(&p, f.b, f.n, "/Subtype /Type1C");
    poner(&c, "0 0 1 rg 0 0 20 20 re f BT /F 1 Tf 1 90 Td <");
    for (int i = 1; i < CARAS; i++) poner(&c, "%02X", 31 + i);
    poner(&c, "> Tj ET BT /F 50 Tf 30 30 Td <%02X> Tj ET", 31 + CARAS);
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "BT /F 50 Tf 30 30 Td <%02X> Tj ET", 31 + CARAS);
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "q /A gs .99 .05 -.05 .99 2 2 cm /X Do Q q /A gs .99 .05 -.05 .99 2 82 cm /X Do Q BT /F 50 Tf 30 30 Td <%02X> Tj ET", 31 + CARAS);
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "BT /F 1 Tf 1 1 Td <");
    for (int i = 1; i < CARAS; i++) poner(&c, "%02X", 31 + i);
    poner(&c, "> Tj ET");
    pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 90 9] /Group << /S /Transparency /I true >> /Resources << /Font << /F 6 0 R >> >>");
    free(anchos.b);
    free(c.b);
    free(f.b);
    pdf_acabar(&p);
    return p;
}

static void probar_letras(void) {
    static uint8_t sola[LADO * LADO * 4], cara[LADO * LADO * 4], forma[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const uint8_t negro[3] = {0, 0, 0}, blanco[3] = {255, 255, 255};
    pdf doc = pdf_de_letras();
    bp_doc *d = pdf_abrir(&doc);
    dibujar(d, 1, LADO, LADO, 1, sola);
    comprobar_punto(sola, LADO, 1, 50, 50, negro, 0);
    bp_close(d);
    d = pdf_abrir(&doc);
    dibujar(d, 0, LADO, LADO, 1, cara);
    comprobar_punto(cara, LADO, 0, 50, 50, blanco, 0); /* si no, las caras no agotan nada y la prueba no prueba */
    dibujar(d, 1, LADO, LADO, 1, otra);
    COMPROBAR(memcmp(sola, otra, sizeof(sola)) == 0, "la página 2 depende de haber dibujado antes la 1");
    for (int i = 0; i < 2; i++) {
        dibujar(d, 0, LADO, LADO, 1 + 3 * i, otra);
        COMPROBAR(memcmp(cara, otra, sizeof(cara)) == 0, "la página 1 cambia al volver a dibujarla, con %d hilos", 1 + 3 * i);
    }
    bp_close(d);
    d = pdf_abrir(&doc);
    dibujar(d, 2, LADO, LADO, 1, forma);
    comprobar_punto(forma, LADO, 2, 50, 50, blanco, 0);
    dibujar(d, 2, LADO, LADO, 1, otra);
    COMPROBAR(memcmp(forma, otra, sizeof(forma)) == 0, "la página 3 cambia al volver a dibujarla");
    dibujar(d, 0, LADO, LADO, 1, otra);
    COMPROBAR(memcmp(cara, otra, sizeof(cara)) == 0, "la página 1 cambia tras dibujar la 3");
    bp_close(d);
    pdf_liberar(&doc);
}

static void probar_capas(void) {
    static uint8_t antes[LADO * LADO * 4], luego[LADO * LADO * 4];
    static const uint8_t blanco[3] = {255, 255, 255};
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [5 0 R] /D << /OFF [5 0 R] >> >> >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Properties << /O 5 0 R >> >> >>");
    pdf_contenido(&p, "/OC /O BDC 1 0 0 rg 0 0 100 100 re f EMC 0 0 1 rg 0 0 20 20 re f");
    pdf_objeto(&p, "<< /Type /OCG /Name (oculta) >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, antes);
    comprobar_punto(antes, LADO, 0, 50, 50, blanco, 0);
    d->cuenta.pasos_capas = d->cuenta.dec_capas = INT64_MAX / 4; /* como tras decidir muchísimas */
    dibujar(d, 0, LADO, LADO, 1, luego);
    COMPROBAR(memcmp(antes, luego, sizeof(antes)) == 0, "sin pasos, se ve una capa oculta");
    bp_close(d);
    pdf_liberar(&p);
}

static void probar_recorte(void) {
    static uint8_t antes[LADO * LADO * 4], luego[LADO * LADO * 4];
    static const uint8_t azul[3] = {0, 0, 255};
#define SIN_ET "BT /F 40 Tf 7 Tr 10 10 Td (A) Tj "
#define LLENA "0 0 1 rg 0 0 100 100 re f "
    pdf p = {0};
    pdf_arbol(&p, 3, 3, 1);
    for (int i = 0; i < 3; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font << /F 6 0 R >> "
                       "/XObject << /X 10 0 R >> >> >>", 7 + i);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_contenido(&p, SIN_ET);
    pdf_contenido(&p, "BT ET " LLENA);
    pdf_contenido(&p, "/X Do BT ET " LLENA);
    pdf_flujo(&p, SIN_ET, sizeof(SIN_ET) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Font << /F 6 0 R >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p), *e = pdf_abrir(&p);
    dibujar(d, 1, LADO, LADO, 1, antes);
    comprobar_punto(antes, LADO, 1, 90, 90, azul, 0);
    dibujar(d, 0, LADO, LADO, 1, luego);
    dibujar(d, 1, LADO, LADO, 1, luego);
    COMPROBAR(memcmp(antes, luego, sizeof(antes)) == 0, "el recorte de la página 1 sigue en la 2");
    dibujar(d, 0, LADO, LADO, 1, luego);
    dibujar(e, 1, LADO, LADO, 1, luego);
    COMPROBAR(memcmp(antes, luego, sizeof(antes)) == 0, "el recorte de un documento sigue en otro");
    dibujar(d, 2, LADO, LADO, 1, luego);
    COMPROBAR(memcmp(antes, luego, sizeof(antes)) == 0, "el recorte de un formulario sigue en la página");
    bp_close(d);
    bp_close(e);
    pdf_liberar(&p);
}

/* Unas expresiones, cada una la contraria de la siguiente, y la última, de un grupo apagado. La página 1 pregunta por la primera
 * y la 2 por la que está diez más adentro. */
static void probar_expresiones(const int niveles) {
    enum { PRIMERA = 5, DENTRO = 10 };
    const int grupo = PRIMERA + niveles;
    static uint8_t sola[2][LADO * LADO * 4], luego[LADO * LADO * 4];
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [%d 0 R] /D << /OFF [%d 0 R] >> >> >>", grupo, grupo);
    pdf_objeto(&p, "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>");
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Properties << /O %d 0 R >> >> >>",
                   grupo + 1, grupo + 2 + i);
    for (int i = 0; i < niveles; i++) pdf_objeto(&p, "[/Not %d 0 R]", PRIMERA + i + 1);
    pdf_objeto(&p, "<< /Type /OCG /Name (apagado) >>");
    pdf_contenido(&p, "/OC /O BDC 1 0 0 rg 0 0 100 100 re f EMC 0 0 1 rg 0 0 20 20 re f");
    pdf_objeto(&p, "<< /Type /OCMD /VE %d 0 R >>", PRIMERA);
    pdf_objeto(&p, "<< /Type /OCMD /VE %d 0 R >>", PRIMERA + DENTRO);
    pdf_acabar(&p);
    for (int i = 0; i < 2; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, LADO, LADO, 1, sola[i]);
        bp_close(d);
    }
    static const uint8_t rojo[3] = {255, 0, 0}, blanco[3] = {255, 255, 255};
    comprobar_punto(sola[0], LADO, 0, 50, 50, niveles % 2 ? rojo : blanco, 0);
    comprobar_punto(sola[1], LADO, 1, 50, 50, (niveles - DENTRO) % 2 ? rojo : blanco, 0);
    for (int i = 0; i < 2; i++) {
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 4; k++) {
            const int pag = (i + k) & 1;
            dibujar(d, pag, LADO, LADO, 1, luego);
            COMPROBAR(memcmp(sola[pag], luego, sizeof(luego)) == 0, "la página %d cambia tras dibujar la otra", pag + 1);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

static void probar_consultas(void) {
    pdf doc = pdf_de_letras();
    bp_doc *d = pdf_abrir(&doc);
    d->cuenta.dec_pagina = INT64_MAX / 4; /* como tras descodificar mucho entre todas las llamadas */
    bp_page_box b;
    bp_annot *a;
    bp_outline_item *m;
    int n;
    bp_cuenta antes = d->cuenta;
    COMPROBAR(bp_page_info(d, 1, &b) == 0 && b.x1 == 100.0, "ya no se sabe cuánto mide la página");
    COMPROBAR(bp_get_annotations(d, 1, &a, &n) == 0 && bp_get_outlines(d, &m, &n, 10) == 0, "anotaciones o marcadores");
    COMPROBAR(memcmp(&antes, &d->cuenta, sizeof(antes)) == 0 && !bp_cuenta_hilo, "las consultas gastan de la cuenta del documento");
    bp_close(d);
    pdf_liberar(&doc);
}

int main(void) {
    probar_letras();
    probar_capas();
    probar_recorte();
    static const int niveles[] = {16, 17, 20, 21, 5000, 5001}; /* sin tope de niveles: acierta siempre */
    for (int i = 0; i < 6; i++) probar_expresiones(niveles[i]);
    probar_consultas();
    return resultado("cuentas_pagina");
}
