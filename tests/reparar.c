/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los ficheros con la tabla de referencias rota (Kripta Studios): kripta_reparar.inc la rehace buscando los
 * objetos, y también corrige la /Length que no lleva al final del flujo. Cada caso es una página de un solo color, y el
 * verde es siempre el bueno. Sale con 0 si todo va bien. */
#include <sys/resource.h>
#include <time.h>

#include "prueba.h"

enum { LADO = 40 };
static const uint8_t verde[3] = {0, 255, 0};
#define VERDE "0 1 0 rg 0 0 40 40 re f"
#define ROJO "1 0 0 rg 0 0 40 40 re f"
#define PAGINA "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R >>"
#define CABECERA "%PDF-1.5\n"
#define CATALOGO "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
#define PAGINAS "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n"
#define ARBOL CATALOGO PAGINAS "3 0 obj\n" PAGINA "\nendobj\n"
#define TRAILER "trailer\n<< /Root 1 0 R >>\n"
#define FINAL "startxref\n5\n%%EOF\n"

static void flujo(texto *t, int num, const char *dic, const char *datos, size_t n) {
    poner(t, "%d 0 obj\n<< %s /Length %zu >>\nstream\n", num, dic, n);
    anadir(t, datos, n);
    poner(t, "\nendstream\nendobj\n");
}

static void contenido(texto *t, const char *c) { flujo(t, 4, "", c, strlen(c)); }

/* Se abre, tiene una página y es verde. Libera t. */
static void sale_verde(const char *caso, texto *t) {
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)t->b, t->n, err, sizeof(err));
    COMPROBAR(d, "%s: no se abre: %s", caso, err);
    if (d) {
        static uint8_t px[LADO * LADO * 4];
        const int antes = fallos;
        COMPROBAR(bp_page_count(d) == 1, "%d páginas", bp_page_count(d));
        dibujar_igual(d, 0, LADO, px);
        comprobar_punto(px, LADO, 0, 20, 20, verde, 0);
        if (fallos != antes) fprintf(stderr, "  en el caso: %s\n", caso);
        bp_close(d);
    }
    free(t->b);
}

/* La primera tabla empieza en 1, con una entrada libre de generación 65535. Si el primer objeto en uso es el
 * 1, esa entrada era la del 0 y la numeración está corrida. Si es el 2, el 1 está retirado de veras. La última
 * revisión proporciona el árbol de páginas y la anterior, a través de /Prev, el flujo verde. */
static void primera_libre(bool corrida) {
    pdf p = {0};
    pdf_contenido(&p, corrida ? VERDE : ROJO);
    pdf_contenido(&p, corrida ? ROJO : VERDE);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 4 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [5 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 4 0 R /MediaBox [0 0 40 40] /Contents %d 0 R >>", corrida ? 1 : 2);
    size_t prev = p.t.n;
    poner(&p.t, "xref\n");
    if (!corrida) poner(&p.t, "0 1\n0000000000 65535 f \n");
    poner(&p.t, "1 %d\n0000000000 65535 f \n", corrida ? 6 : 5);
    for (int i = corrida ? 0 : 1; i < 5; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "trailer\n<< /Size 6 /Root 3 0 R >>\nstartxref\n%zu\n%%%%EOF\n", prev);
    size_t fin = p.t.n;
    poner(&p.t, "xref\n3 3\n");
    for (int i = 2; i < 5; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "trailer\n<< /Size 6 /Root 3 0 R /Prev %zu >>\nstartxref\n%zu\n%%%%EOF\n", prev, fin);
    sale_verde(corrida ? "subsección corrida" : "objeto 1 retirado", &p.t);
    free(p.pos);
}

/* La tabla está entera, pero la entrada del contenido (el objeto 4) no lleva a él: se busca en el fichero y vale su última
 * definición. Antes hay una más vieja, en rojo, y el objeto 5, también rojo, es adonde lleva la entrada cuando se equivoca. */
static void entrada_perdida(const char *caso, int adonde) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "%s", PAGINA);
    contenido(&p.t, ROJO);
    pdf_contenido(&p, VERDE);
    pdf_contenido(&p, ROJO);
    const size_t bueno = p.pos[3];
    p.pos[3] = adonde == 0 ? p.pos[4] : adonde == 1 ? bueno + 30 : adonde == 2 ? 999999 : bueno - 3;
    pdf_acabar(&p);
    sale_verde(caso, &p.t);
    free(p.pos);
}

/* La tabla lleva a otro sitio y al contenido, el objeto 4, le falta su entrada: con el catálogo perdido se rehace la tabla
 * entera, y no se busca solo el catálogo. */
static void tabla_corrida(bool todas) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "%s", PAGINA);
    pdf_contenido(&p, VERDE);
    const size_t xref = p.t.n;
    poner(&p.t, "xref\n0 4\n0000000000 65535 f \n");
    for (int i = 0; i < 3; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i] + (todas || i == 0 ? 5 : 0));
    poner(&p.t, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    sale_verde(todas ? "tabla corrida, sin el contenido" : "catálogo perdido, sin el contenido", &p.t);
    free(p.pos);
}

/* Una tabla bien puesta que, además, dice tener una barbaridad de objetos: en la cuenta de la sección, en /Size o con una entrada
 * suelta muy alta. Clásica o en un flujo sin comprimir. */
static void desmesurada(bool flujo_xref, int donde, long long cuanto) {
    texto t = {0};
    size_t pos[6] = {0};
    poner(&t, "%s", CABECERA);
    pos[1] = t.n; poner(&t, "%s", CATALOGO);
    pos[2] = t.n; poner(&t, "%s", PAGINAS);
    pos[3] = t.n; poner(&t, "3 0 obj\n%s\nendobj\n", PAGINA);
    pos[4] = t.n; contenido(&t, VERDE);
    pos[5] = t.n;
    const long long cuenta = donde == 0 ? cuanto : 6, size = donde == 1 ? cuanto : 6;
    if (flujo_xref) {
        char datos[7 * 4], suelta[48] = "";
        for (int i = 0; i < 7; i++) {
            const size_t o = i < 6 ? pos[i] : pos[4];
            const char e[4] = {i > 0, (char)(o >> 8), (char)o, 0};
            memcpy(datos + 4 * i, e, 4);
        }
        if (donde == 2) snprintf(suelta, sizeof(suelta), " %lld 1", cuanto);
        poner(&t, "5 0 obj\n<< /Type /XRef /Root 1 0 R /W [1 2 1] /Size %lld /Index [0 %lld%s] /Length %d >>\nstream\n", size, cuenta,
              suelta, donde == 2 ? 28 : 24);
        anadir(&t, datos, donde == 2 ? 28 : 24);
        poner(&t, "\nendstream\nendobj\n");
    } else {
        poner(&t, "xref\n0 %lld\n0000000000 65535 f \n", cuenta);
        for (int i = 1; i < 6; i++) poner(&t, "%010zu 00000 n \n", pos[i]);
        if (donde == 2) poner(&t, "%lld 1\n%010zu 00000 n \n", cuanto, pos[4]);
        poner(&t, "trailer\n<< /Root 1 0 R /Size %lld >>\n", size);
    }
    poner(&t, "startxref\n%zu\n%%%%EOF\n", pos[5]);
    char caso[96];
    snprintf(caso, sizeof(caso), "%s, %s %lld", flujo_xref ? "xref en un flujo" : "xref clásica",
             donde == 0 ? "cuenta" : donde == 1 ? "/Size" : "entrada", cuanto);
    sale_verde(caso, &t);
}

static void desmesuradas(void) {
    static const long long cuantos[] = {8388607, 8388608, 100000000, 1073741824, 2147483600, 2147483646, 2147483647};
    for (int i = 0; i < 6 * (int)(sizeof(cuantos) / sizeof(cuantos[0])); i++) desmesurada(i % 2, i / 2 % 3, cuantos[i / 6]);
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
    const double mb = (double)u.ru_maxrss / 1048576.0;
#else
    const double mb = (double)u.ru_maxrss / 1024.0;
#endif
    COMPROBAR(mb < 1500.0, "tablas desmesuradas: %.0f MB", mb); /* sin tope, 8 GB cada una */
}

/* Dos object streams con las entradas cambiadas en la tabla: el árbol se lee del que no es antes de rehacerla, y (flujo, índice) sigue
 * siendo la misma entrada en la tabla nueva. Con relleno, los objetos pasan de lo que guarda el documento para todas las arenas. */
static void flujos_cambiados(int relleno) {
    enum { CAT, FALSO, N };
    texto t = {0}, o[N] = {{0}}, aire = {0};
    size_t pos[7] = {0};
    for (int i = 0; i < relleno; i++) poner(&aire, " ");
    for (int q = 0; q < N; q++) {
        texto a = {0};
        poner(&a, q == CAT ? "<< /Type /Catalog /Pages 2 0 R %s>> " : "<< /A 1 %s>> ", aire.b ? aire.b : "");
        char cab[32];
        snprintf(cab, sizeof(cab), "%d 0 %d %zu ", q == CAT ? 1 : 7, q == CAT ? 2 : 8, a.n);
        poner(&o[q], "%-20s%s%s", cab, a.b, q == CAT ? "<< /Type /Pages /Count 1 /Kids [3 0 R] >>" : "<< /B 1 >>");
        free(a.b);
    }
    poner(&t, "%s", CABECERA);
    pos[5] = t.n; flujo(&t, 5, "/Type /ObjStm /N 2 /First 20", o[CAT].b, o[CAT].n);
    pos[6] = t.n; flujo(&t, 6, "/Type /ObjStm /N 2 /First 20", o[FALSO].b, o[FALSO].n);
    pos[3] = t.n; poner(&t, "3 0 obj\n%s\nendobj\n", PAGINA);
    pos[4] = t.n; contenido(&t, VERDE);
    const size_t xref = t.n;
    const int e[10][3] = {{0, 0, 0}, {2, 5, 0}, {2, 5, 1}, {1, (int)pos[3], 0}, {1, (int)pos[4], 0}, {1, (int)pos[6], 0},
                          {1, (int)pos[5], 0}, {2, 6, 0}, {2, 6, 1}, {1, (int)xref, 0}};
    char datos[50];
    for (int i = 0; i < 10; i++) {
        const char b[5] = {(char)e[i][0], (char)(e[i][1] >> 16), (char)(e[i][1] >> 8), (char)e[i][1], (char)e[i][2]};
        memcpy(datos + 5 * i, b, 5);
    }
    flujo(&t, 9, "/Type /XRef /Size 10 /W [1 3 1] /Root 1 0 R", datos, sizeof(datos));
    poner(&t, "startxref\n%zu\n%%%%EOF\n", xref);
    sale_verde(relleno ? "object streams grandes cambiados" : "object streams cambiados", &t);
    for (int q = 0; q < N; q++) free(o[q].b);
    free(aire.b);
}

int main(void) {
    flujos_cambiados(0);
    flujos_cambiados(40000);
    primera_libre(true);
    primera_libre(false);
    tabla_corrida(true);
    tabla_corrida(false);
    desmesuradas();

    texto t = {0};
    poner(&t, "%s", CABECERA ARBOL);
    contenido(&t, VERDE);
    poner(&t, "%s", TRAILER FINAL);
    sale_verde("startxref equivocado", &t);

    t = (texto){0};
    poner(&t, "%s", CABECERA ARBOL);
    contenido(&t, VERDE);
    sale_verde("sin tráiler ni startxref", &t);

    t = (texto){0};
    poner(&t, "%s", CABECERA ARBOL);
    contenido(&t, ROJO);
    contenido(&t, VERDE);
    poner(&t, "%s", TRAILER FINAL);
    sale_verde("manda la última definición", &t);

    t = (texto){0};
    poner(&t, "%s4 0 obj\n<< /Length 9 >>\nstream\n%s\nendstream\nendobj\n%s", CABECERA ARBOL, VERDE, TRAILER FINAL);
    sale_verde("/Length corta", &t);

    /* Con la tabla bien, tres /Length: corta, larga y la de un flujo sin endstream, que se deja. */
    static const char *const largos[3][3] = {{"0", VERDE, "endstream"}, {"99999", VERDE, "endstream"}, {"23", VERDE, ""}};
    for (int i = 0; i < 3; i++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "%s", PAGINA);
        pdf_objeto(&p, "<< /Length %s >>\nstream\n%s\n%s", largos[i][0], largos[i][1], largos[i][2]);
        pdf_contenido(&p, ROJO);
        pdf_acabar(&p);
        sale_verde("/Length con la tabla bien", &p.t);
        free(p.pos);
    }

    texto dentro = {0}; /* un PDF adjunto sin comprimir, detrás de los objetos que repite */
    poner(&dentro, "%s", CABECERA ARBOL);
    contenido(&dentro, ROJO);
    poner(&dentro, "%s", TRAILER FINAL);
    t = (texto){0};
    poner(&t, "%s", CABECERA ARBOL);
    contenido(&t, VERDE);
    flujo(&t, 5, "/Type /EmbeddedFile", dentro.b, dentro.n);
    poner(&t, "%s", TRAILER FINAL);
    sale_verde("un PDF adjunto no estorba", &t);
    free(dentro.b);

    /* La página va en un object stream; el objeto 4, en otro flujo y también suelto y más nuevo. */
    t = (texto){0};
    static const char objetos[] = "3 0 " PAGINA;
    poner(&t, "%s", CABECERA CATALOGO PAGINAS "3 0 obj\n<< /Type /Page /MediaBox [0 0 9 9] >>\nendobj\n");
    contenido(&t, ROJO);
    flujo(&t, 6, "/Type /ObjStm /N 1 /First 4", objetos, sizeof(objetos) - 1);
    flujo(&t, 7, "/Type /ObjStm /N 1 /First 4", "4 0 << >>", 9);
    contenido(&t, VERDE);
    poner(&t, "%s", "8 0 obj\n<< /Type /XRef /Root 1 0 R /Length 3 >>\nstream\nabc\nendstream\nendobj\n" FINAL);
    sale_verde("object streams", &t);

    entrada_perdida("la entrada lleva a otro objeto", 0);
    entrada_perdida("la entrada lleva a mitad de los datos", 1);
    entrada_perdida("la entrada se sale del fichero", 2);
    entrada_perdida("la entrada se queda corta", 3);

    /* Lo que no es un PDF sigue sin abrirse, y con el error de siempre. */
    t = (texto){0};
    poner(&t, "%s", CABECERA "nada de nada 1 0 obj\n");
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)t.b, t.n, err, sizeof(err));
    COMPROBAR(!d && strcmp(err, "startxref not found near EOF") == 0, "sin objetos: %s", d ? "se abre" : err);
    if (d) bp_close(d);
    free(t.b);

    /* 60 000 object streams que no se cierran: leer cada uno hasta el final del fichero tardaría minutos. */
    t = (texto){0};
    poner(&t, "%s", CABECERA ARBOL);
    contenido(&t, VERDE);
    for (int i = 0; i < 60000; i++) {
        poner(&t, "%d 0 obj\n<< /Type /ObjStm /N 1 /First 4 /X %s >>\nstream\n9 0 1\nendstream\n", 10 + i,
              i % 3 == 0 ? "<< " : i % 3 == 1 ? "( " : "[ ");
    }
    poner(&t, "%s", TRAILER FINAL);
    const clock_t t0 = clock();
    sale_verde("object streams sin cerrar", &t);
    const double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(s < 20.0, "object streams sin cerrar: %.1f s", s);
    return resultado("reparar");
}
