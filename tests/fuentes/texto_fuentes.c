/* SPDX-License-Identifier: AGPL-3.0-only */
/* bp_extract_text y bp_search_text (Kripta Studios; ISO 32000-1, 9.10): las letras salen de /ToUnicode, de /Encoding o de la colección de
 * la fuente, y las cajas, de sus anchos. Con tablas hostiles, no pasa del trabajo de una página, y leer no cambia lo que se dibuja. Sale
 * con 0 si va bien. */
#include <math.h>
#include <time.h>
#include "prueba.h"

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define CON_ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer) || __has_feature(memory_sanitizer)
#define CON_ANALIZADOR 1
#endif
#endif
#ifndef CON_ANALIZADOR
#define CON_ANALIZADOR 0
#endif

#define CMAP(x) "/CIDInit /ProcSet findresource begin 12 dict begin begincmap 1 begincodespacerange <0000> <FFFF> endcodespacerange " x " endcmap"
/* Los códigos van 29 por debajo del ASCII, como en las TrueType que escribe Word */
#define CORRIDA CMAP("1 beginbfrange <0003> <005F> <0020> endbfrange")
#define TIPO0 "/Type /Font /Subtype /Type0 /BaseFont /Rara /Encoding /Identity-H /ToUnicode 5 0 R /DescendantFonts [<< /Type /Font /Subtype" \
              " /CIDFontType2 /BaseFont /Rara /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /DW 500 /W [36 [1000] 40 50 250] >>]"
/* Códigos de cuatro octetos, con el mismo flujo de /Encoding y de /ToUnicode. En 00000001, un texto largo; un rango enorme, partido por otro, da
 * valores con el bit alto */
#define CMAP4(x) "begincmap 1 begincodespacerange <00000000> <FFFFFFFF> endcodespacerange 1 begincidrange <00000000> <FFFFFFFF> 0 endcidrange " x " endcmap"
#define PARTIDO "2 beginbfrange <00000000> <FFFFFFFF> <0000> <80000000> <80000000> <0041> endbfrange "
#define TEXTO_LARGO "1 beginbfchar <00000001> <DBFFDFFFDBFFDFFFDBFFDFFFDBFFDFFFDBFFDFFFDBFFDFFFDBFFDFFFDBFFDFFF> endbfchar "
#define CUATRO(tounicode) "/Type /Font /Subtype /Type0 /BaseFont /Rara /Encoding 5 0 R /ToUnicode " tounicode " /DescendantFonts [<< /Type /Font /Subtype" \
                          " /CIDFontType2 /BaseFont /Rara /DW 500 >>]"
#define NADA "\xEF\xBF\xBD"
#define SIMPLE "/Type /Font /Subtype /Type1 /BaseFont /Rara /FirstChar 0 /LastChar 255 "

static const struct caso {
    const char *nombre, *fuente, *tounicode, *contenido, *sale; /* sale: los trozos, con | entre ellos */
} casos[] = {
    {"Identity-H con los códigos 29 por debajo", TIPO0, CORRIDA, "<002B00520 04F0044> Tj", "Hola"},
    {"los mismos bytes en un TJ con un hueco", TIPO0, CORRIDA, "[<002B00520 04F0044> -300 <0010>] TJ", "Hola -"},
    {"un hueco tras un espacio no añade otro", TIPO0, CORRIDA, "[<002B0003> -300 <002B>] TJ", "H H"},
    {"una ligadura con sus tres letras", TIPO0, CMAP("2 beginbfchar <0001> <006600660069> <0002> <0061> endbfchar"), "<000200010002> Tj", "affia"},
    {"un par subrogado", TIPO0, CMAP("1 beginbfchar <0001> <D835DC00> endbfchar"), "<0001> Tj", "\xF0\x9D\x90\x80"},
    {"destinos uno a uno y por nombre", TIPO0, CMAP("1 beginbfrange <0001> <0003> [<0078> /eacute <0079007A>] endbfrange"), "<000100020003> Tj", "x\xC3\xA9yz"},
    {"un rango de destinos de dos letras", TIPO0, CMAP("1 beginbfrange <0001> <0003> <00780061> endbfrange"), "<000100020003> Tj", "xaxbxc"},
    {"rangos al revés y destinos vacíos: no se sabe", TIPO0, CMAP("2 beginbfrange <0009> <0001> <0061> <0001> <0002> <> endbfrange"), "<0001> Tj", "\xEF\xBF\xBD"},
    {"códigos de un octeto escritos con dos", SIMPLE, CMAP("1 beginbfchar <0041> <00F1> endbfchar"), "(AB) Tj", "\xC3\xB1" "B"},
    {"/Differences con nombres de la AGL, uni y compuestos", SIMPLE "/Encoding << /Differences [1 /eacute /uni0416 /f_i /fl /nada] >>", "", "<0102030405> Tj",
     "\xC3\xA9\xD0\x96" "fifl\xEF\xBF\xBD"},
    {"WinAnsi", SIMPLE "/Encoding /WinAnsiEncoding", "", "<80F1> Tj", "\xE2\x82\xAC\xC3\xB1"},
    {"MacRoman", SIMPLE "/Encoding /MacRomanEncoding", "", "<96> Tj", "\xC3\xB1"},
    {"japonés sin /ToUnicode, por su colección", "/Type /Font /Subtype /Type0 /BaseFont /Rara /Encoding /90ms-RKSJ-H /DescendantFonts [<< /Type /Font /Subtype /CIDFontType0"
     " /BaseFont /Rara /CIDSystemInfo << /Registry (Adobe) /Ordering (Japan1) /Supplement 2 >> >>]", "", "<93FA967B41> Tj", "\xE6\x97\xA5\xE6\x9C\xAC" "A"},
    {"/ToUnicode /Identity-H con códigos que no son Unicode", CUATRO("/Identity-H"), CMAP4(""), "<00000041800000418000000180000000> Tj", "A" NADA NADA NADA},
    {"un rango partido, sin textos guardados", CUATRO("5 0 R"), CMAP4(PARTIDO), "<000000418000000080000001> Tj", "AA" NADA},
    {"un rango partido y un texto guardado", CUATRO("5 0 R"), CMAP4(PARTIDO TEXTO_LARGO), "<80000001800000028000002080000021800003FF> Tj", NADA NADA NADA NADA NADA},
    {"sin fuente conocida, los bytes", NULL, "", "(Hola) Tj", "Hola"},
};

/* Página i: objeto 3 + 4 i, y detrás su contenido, su /ToUnicode y su fuente. Los «5 0 R» de los casos son el suyo. */
static bp_doc *abrir_casos(pdf *o) {
    enum { N = sizeof(casos) / sizeof(casos[0]) };
    pdf_arbol(o, N, 3, 4);
    for (int i = 0; i < N; i++) {
        const int p = 3 + 4 * i;
        texto f = {0};
        const char *s = casos[i].fuente ? casos[i].fuente : "/Type /Nada";
        const bool suyo = strstr(s, "5 0 R") != NULL;
        for (const char *q; (q = strstr(s, "5 0 R")); s = q + 1) poner(&f, "%.*s%d", (int)(q - s), s, p + 2);
        poner(&f, "%s", s);
        if (!suyo && casos[i].tounicode[0]) poner(&f, " /ToUnicode %d 0 R", p + 2);
        pdf_objeto(o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents %d 0 R /Resources << /Font << /%s %d 0 R >> >> >>", p + 1,
                   casos[i].fuente ? "F" : "Otra", p + 3);
        texto c = {0};
        poner(&c, "BT /F 10 Tf 20 50 Td %s ET", casos[i].contenido);
        pdf_contenido(o, c.b);
        pdf_contenido(o, casos[i].tounicode);
        pdf_objeto(o, "<< %s >>", f.b);
        free(c.b);
        free(f.b);
    }
    pdf_acabar(o);
    return pdf_abrir(o);
}

static texto leer(bp_doc *d, int pagina) {
    bp_text_span *s = NULL;
    int n = 0;
    texto t = {0};
    poner(&t, "%s", "");
    COMPROBAR(bp_extract_text(d, pagina, &s, &n) == 0, "la página %d no se lee", pagina);
    for (int i = 0; i < n; i++) poner(&t, "%s%s", i ? "|" : "", s[i].text);
    bp_free_text_spans(s, n);
    return t;
}

static void cajas(void) {
    /* A mide 1000; los CID 40 a 50, 250; los demás, 500. Tc, Tw (no cuenta en códigos de dos octetos) y Tz */
    static const struct { const char *antes, *cadena; double ancho; } c[] = {
        {"", "<00240025>", 15.0}, {"", "<0028002C>", 5.0}, {"2 Tc", "<00240025>", 19.0}, {"9 Tw", "<00030025>", 10.0}, {"50 Tz 2 Tc", "<00240025>", 9.5},
    };
    enum { N = sizeof(c) / sizeof(c[0]) };
    pdf o = {0};
    pdf_arbol(&o, N, 5, 2);
    pdf_objeto(&o, "<< /Type /Font /Subtype /Type0 /BaseFont /Rara /Encoding /Identity-H /ToUnicode 4 0 R /DescendantFonts [<< /Type /Font /Subtype /CIDFontType2"
                   " /BaseFont /Rara /DW 500 /W [36 [1000] 40 50 250] >>] >>");
    pdf_contenido(&o, CORRIDA);
    for (int i = 0; i < N; i++) {
        texto t = {0};
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents %d 0 R /Resources << /Font << /F 3 0 R >> >> >>", 6 + 2 * i);
        poner(&t, "BT /F 10 Tf %s 20 50 Td %s Tj <0024> Tj ET", c[i].antes, c[i].cadena);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    for (int i = 0; i < N; i++) {
        bp_text_span *s = NULL;
        int n = 0;
        COMPROBAR(bp_extract_text(d, i, &s, &n) == 0 && n == 2, "cajas %d: %d trozos", i, n);
        if (n == 2) {
            COMPROBAR(fabs(s[0].x0 * 200.0 - 20.0) < 0.01 && fabs((s[0].x1 - s[0].x0) * 200.0 - c[i].ancho) < 0.01, "cajas %d: de %.2f a %.2f", i,
                      s[0].x0 * 200.0, s[0].x1 * 200.0);
            COMPROBAR(fabs(s[1].x0 - s[0].x1) < 1e-4, "cajas %d: el segundo empieza en %.2f", i, s[1].x0 * 200.0);
        }
        bp_free_text_spans(s, n);
    }
    bp_close(d);
    pdf_liberar(&o);
}

/* 4032 letras y, con el sitio justo para una más, un código cuyo valor tiene el bit alto y apunta dentro del texto guardado */
static void al_borde(void) {
    enum { ANTES = 4032 };
    pdf o = {0};
    pdf_arbol(&o, 1, 3, 1);
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 4 0 R /Resources << /Font << /F << %s >> >> >> >>", CUATRO("5 0 R"));
    texto t = {0};
    poner(&t, "BT /F 1 Tf 1 1 Td <");
    for (int i = 0; i < ANTES; i++) poner(&t, "80000000");
    poner(&t, "80000001> Tj ET");
    pdf_contenido(&o, t.b);
    pdf_contenido(&o, CMAP4(PARTIDO TEXTO_LARGO));
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    texto r = leer(d, 0);
    COMPROBAR(r.n == ANTES + 3 && strspn(r.b, "A") == ANTES && strcmp(r.b + ANTES, NADA) == 0, "al borde: %zu octetos", r.n);
    bp_close(d);
    pdf_liberar(&o);
    free(r.b);
    free(t.b);
}

static double segundos(clock_t desde) { return (double)(clock() - desde) / CLOCKS_PER_SEC; }

/* Una cadena más larga que un trozo sale entera; tablas enormes, compartidas por miles de fuentes o con códigos disparatados no cuestan
 * más que el trabajo de una página. */
static void hostiles(void) {
    enum { FUENTES = 3000, POCAS = 30, LARGO = 20000 }; /* con POCAS ya se gasta el trabajo de la página */
    texto grande = {0}, vacia = {0}, disparates = {0}, cont = {0}, fuentes = {0}, w = {0}, cadena = {0};
    poner(&grande, "300000 beginbfrange ");
    for (int i = 0; i < 300000; i++) poner(&grande, "<%04X><%04X><00660066%04X>", i & 0xFFFF, (i + 255) & 0xFFFF, i & 0xFFFF);
    for (int i = 0; i < 800000; i++) anadir(&vacia, "<41>\n", 5); /* sin beginbf: se lee entera para nada */
    poner(&disparates, "1 beginbfrange <00000000> <FFFFFFFF> <FFFF> <00> <FF> <D800> <0000> <FFFF> <10FFFFFF> endbfrange 1 beginbfchar <41> <> <42> <%0*d>"
                       " <4344454647> <0041> /x <43> endbfchar beginbfrange <00> <FF> [ <41> [ (", 9000, 7);
    size_t pc = 0, pf = 0;
    for (int i = 0; i < FUENTES; i++) {
        if (i == POCAS) pc = cont.n, pf = fuentes.n;
        poner(&cont, "/F%d 5 Tf %s", i, i % 8 == 7 ? "<01410141> Tj " : ""); /* el trabajo se acaba en un Tf, sin letras detrás */
        poner(&fuentes, "/F%d << /Type /Font /Subtype /Type0 /Encoding /Identity-H /ToUnicode 4 0 R /N %d /DescendantFonts [<< >>] >> ", i, i);
    }
    for (int i = 0; i < 100000; i++) poner(&w, "%d %d %d ", i % 7 ? i : -i, i + i % 5 - 2, i);
    for (int i = 0; i < LARGO; i++) poner(&cadena, "%c", 'a' + i % 26);
    pdf o = {0};
    pdf_arbol(&o, 4, 6, 2);
    pdf_objeto(&o, "<< /Type /Font /Subtype /Type1 /BaseFont /Rara /Encoding /WinAnsiEncoding >>");
    pdf_contenido(&o, vacia.b);
    pdf_objeto(&o, "[9223372036854775807 [1 2] 9223372036854775806 [1 2 3] 4294967295 [5 6] %s 1 [%s]]", w.b, w.b);
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 7 0 R /Resources << /Font << /F 3 0 R >> >> >>");
    texto t = {0};
    poner(&t, "BT /F 1 Tf 1 1 Td (%s) Tj ET", cadena.b);
    pdf_contenido(&o, t.b);
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 9 0 R /Resources << /Font << %s >> >> >>", fuentes.b);
    t.n = 0;
    poner(&t, "BT %s %s ET", cont.b, cont.b);
    pdf_contenido(&o, t.b);
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 11 0 R /Resources << /Font << /F 14 0 R /G 15 0 R >> >> >>");
    pdf_contenido(&o, "BT /F 5 Tf <4142434445> Tj /G 5 Tf <41424344> Tj /G -5 Tf 1e300 Tc <4142> Tj 0 Tc 1e300 Tz <41> Tj ET");
    pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 13 0 R /Resources << /Font << %.*s >> >> >>", (int)pf, fuentes.b);
    t.n = 0;
    poner(&t, "BT %.*s ET", (int)pc, cont.b);
    pdf_contenido(&o, t.b);
    pdf_objeto(&o, "<< /Type /Font /Subtype /Type1 /ToUnicode 16 0 R /FirstChar -9223372036854775808 /Widths [1e300 (x) null] >>");
    pdf_objeto(&o, "<< /Type /Font /Subtype /Type0 /Encoding 16 0 R /ToUnicode 17 0 R /DescendantFonts 15 0 R /W 5 0 R /DW2 [1 1e99] >>");
    pdf_contenido(&o, disparates.b);
    pdf_contenido(&o, grande.b);
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    bp_text_span *s = NULL;
    int n = 0;
    texto r = {0};
    COMPROBAR(bp_extract_text(d, 0, &s, &n) == 0, "la cadena larga no se lee");
    for (int i = 0; i < n; i++) poner(&r, "%s", s[i].text);
    COMPROBAR(r.n == LARGO && memcmp(r.b, cadena.b, LARGO) == 0, "la cadena larga: %zu letras de %d, en %d trozos", r.n, LARGO, n);
    bp_free_text_spans(s, n);
    clock_t c0 = clock();
    texto z = leer(d, 3);
    const double pocas = segundos(c0);
    c0 = clock();
    texto x = leer(d, 1);
    const double caras = segundos(c0);
    c0 = clock();
    texto y = leer(d, 2);
    COMPROBAR(CON_ANALIZADOR || caras < 8.0 * pocas + 0.4, "%d fuentes con una tabla enorme: %.2f s de procesador, y %d, %.2f", FUENTES, caras, POCAS, pocas);
    const double raras = segundos(c0);
    COMPROBAR(CON_ANALIZADOR || raras < 8.0 * pocas + 0.4, "tabla con disparates: %.2f s de procesador", raras);
    COMPROBAR(!strpbrk(x.b, "\001A") && !strpbrk(z.b, "\001A"), "sin trabajo para más fuentes, salen los octetos de las cadenas");
    if (getenv("PRUEBA_VER")) printf("una tabla enorme en %d fuentes, %.2f s; en %d, %.2f; disparates, %.2f\n", FUENTES, caras, POCAS, pocas, raras);
    bp_close(d);
    pdf_liberar(&o);
    free(x.b), free(y.b), free(z.b), free(r.b), free(t.b), free(grande.b), free(vacia.b), free(disparates.b), free(cont.b), free(fuentes.b), free(w.b), free(cadena.b);
}

/* Un /ToUnicode de bloques de Flate vacíos, en miles de fuentes: mucho que leer y nada que sale. También cuenta como trabajo. */
static void vacios(void) {
    enum { FUENTES = 1000, POCAS = 20, BLOQUES = 1500000 };
    texto z = {0};
    anadir(&z, "\x78\x01", 2);
    for (int i = 0; i < BLOQUES; i++) anadir(&z, "\0\0\0\xFF\xFF", 5);
    anadir(&z, "\1\0\0\xFF\xFF\0\0\0\1", 9);
    pdf o = {0};
    pdf_arbol(&o, 2, 3, 2);
    for (int p = 0; p < 2; p++) {
        texto f = {0}, c = {0};
        for (int i = 0; i < (p ? FUENTES : POCAS); i++) {
            poner(&f, "/F%d << /Type /Font /Subtype /Type0 /Encoding /Identity-H /ToUnicode 7 0 R /N %d /DescendantFonts [<< >>] >> ", i, i);
            poner(&c, "/F%d 5 Tf <00010041> Tj ", i);
        }
        texto t = {0};
        poner(&t, "BT %s ET", c.b);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents %d 0 R /Resources << /Font << %s >> >> >>", 4 + 2 * p, f.b);
        pdf_contenido(&o, t.b);
        free(f.b), free(c.b), free(t.b);
    }
    pdf_flujo(&o, z.b, z.n, "/Filter /FlateDecode");
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    double s[2];
    for (int p = 0; p < 2; p++) {
        const clock_t c0 = clock();
        texto t = leer(d, p);
        s[p] = segundos(c0);
        free(t.b);
    }
    COMPROBAR(CON_ANALIZADOR || s[1] < 8.0 * s[0] + 0.4, "%d fuentes con bloques vacíos: %.2f s de procesador, y %d, %.2f", FUENTES, s[1], POCAS, s[0]);
    if (getenv("PRUEBA_VER")) printf("bloques vacíos en %d fuentes, %.2f s; en %d, %.2f\n", FUENTES, s[1], POCAS, s[0]);
    bp_close(d);
    pdf_liberar(&o);
    free(z.b);
}

/* Buscar guarda las fuentes de una página para las siguientes, pero no la que se ha quedado a medias. En la primera, las tablas de otras
 * fuentes gastan el trabajo: con la primera cantidad de ellas que no deja leer F, F tiene su /ToUnicode, y no su /Encoding. */
static void a_medias(void) {
    enum { RELLENO = 800000, MAXIMO = 40 };
    texto nada = {0}, suya = {0};
    for (int i = 0; i < RELLENO; i++) anadir(&nada, "<41>\n", 5);
    poner(&suya, "%s 1 beginbfrange <00> <FF> <0000> endbfrange", nada.b);
    bool cortada = false;
    for (int otras = 1; otras <= MAXIMO && !cortada; otras++) {
        texto f = {0}, c = {0};
        for (int i = 0; i < otras; i++) {
            poner(&f, "/G%d << /Type /Font /Subtype /Type0 /Encoding /Identity-H /ToUnicode 9 0 R /N %d /DescendantFonts [<< >>] >> ", i, i);
            poner(&c, "/G%d 5 Tf ", i);
        }
        pdf o = {0};
        pdf_arbol(&o, 3, 3, 2);
        for (int p = 0; p < 3; p++) {
            texto t = {0};
            poner(&t, "BT 20 50 Td %s /F 10 Tf (Hola) Tj ET", p ? "" : c.b);
            pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents %d 0 R /Resources << /Font << /F 10 0 R %s >> >> >>", 4 + 2 * p, p ? "" : f.b);
            pdf_contenido(&o, t.b);
            free(t.b);
        }
        pdf_contenido(&o, nada.b);
        pdf_objeto(&o, "<< /Type /Font /Subtype /Type0 /BaseFont /Rara /Encoding 12 0 R /ToUnicode 11 0 R /DescendantFonts [<< /Type /Font /Subtype"
                       " /CIDFontType2 /BaseFont /Rara /DW 500 >>] >>");
        pdf_contenido(&o, suya.b);
        pdf_contenido(&o, "begincmap 1 begincodespacerange <00> <FF> endcodespacerange 1 begincidrange <00> <FF> 0 endcidrange endcmap");
        pdf_acabar(&o);
        bp_doc *d = pdf_abrir(&o);
        texto a = leer(d, 0);
        cortada = a.n == 0;
        const int salen = cortada ? 2 : 3;
        bp_search_hit *h = NULL;
        int n = 0;
        COMPROBAR(bp_search_text(d, "hola", &h, &n, 9) == 0 && n == salen && h[n - 1].page_idx == 2, "a medias, con %d fuentes: se encuentra en %d páginas, y no en %d", otras, n, salen);
        bp_free_search_hits(h);
        bp_close(d);
        pdf_liberar(&o);
        free(f.b), free(c.b), free(a.b);
    }
    COMPROBAR(cortada, "a medias: %d fuentes no gastan el trabajo", MAXIMO);
    free(nada.b), free(suya.b);
}

int main(void) {
    pdf o = {0};
    bp_doc *d = abrir_casos(&o), *otro = pdf_abrir(&o);
    static uint8_t a[200 * 100 * 4], b[200 * 100 * 4];
    for (int i = 0; i < (int)(sizeof(casos) / sizeof(casos[0])); i++) {
        texto t = leer(d, i);
        COMPROBAR(strcmp(t.b, casos[i].sale) == 0, "%s: «%s» y no «%s»", casos[i].nombre, t.b, casos[i].sale);
        free(t.b);
        dibujar(d, i, 200, 100, 1, a);
        dibujar(otro, i, 200, 100, 1, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%s: leer cambia lo que se dibuja", casos[i].nombre);
    }
    bp_search_hit *h = NULL;
    int n = 0;
    COMPROBAR(bp_search_text(d, "hola", &h, &n, 10) == 0 && n == 3 && h[0].page_idx == 0 && h[1].page_idx == 1, "buscar «hola»: %d", n);
    bp_free_search_hits(h);
    bp_close(d);
    bp_close(otro);
    pdf_liberar(&o);
    cajas();
    al_borde();
    vacios();
    hostiles();
    a_medias();
    return resultado("texto_fuentes");
}
