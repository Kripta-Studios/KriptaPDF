/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los perfiles de cuatro tintas grandes (Kripta Studios; src/color/kripta_icc.inc, icc_principio): solo se infla hasta la última de
 * las tablas que se usan. Cada perfil, tal cual y con un /DecodeParms que no cambia nada y hace que se infle entero, tiene que dar los
 * mismos bytes: con las tablas delante o detrás del todo, con lo de detrás dañado o cortado, con una tabla que se sale, que no cabe en
 * lo que dice medir o que falta, y con etiquetas de más; comprimidos, sin comprimir y a medias. Los que valen no salen como DeviceCMYK;
 * los rotos, sí. Y los colores sueltos, que piden cada uno sus nodos, salen igual antes y después de que una imagen los pida todos, y con
 * varias páginas a la vez. Tampoco se queda fuera uno que cabe por poco, ni uno con una cola detrás que no es suya. */
#include "prueba.h"
#include <pthread.h>
#include <zlib.h>

enum { LADO = 120, RELLENO = 90000, NADA = -1 };

static uint32_t semilla = 5122026u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static void be(texto *t, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        const char c = (char)(uint8_t)(v >> (8 * i));
        anadir(t, &c, 1);
    }
}
static void en(texto *t, size_t de, uint32_t v) {
    for (int i = 0; i < 4; i++) t->b[de + (size_t)i] = (char)(uint8_t)(v >> (24 - 8 * i));
}

/* Una tabla lut16 de ni a no, de lado nodos, con la claridad que baja de la primera entrada a la última; lisa, sin azar, comprime mucho.
 * Las curvas de salida, de `curva` valores en línea recta. */
static texto tabla(int ni, int no, int lado, bool lisa, int curva) {
    texto t = {0};
    anadir(&t, "mft2", 4);
    be(&t, 0, 4); be(&t, (uint32_t)ni, 1); be(&t, (uint32_t)no, 1); be(&t, (uint32_t)lado, 1); be(&t, 0, 1);
    for (int i = 0; i < 9; i++) be(&t, i % 4 == 0 ? 65536u : 0u, 4);
    be(&t, 2, 2); be(&t, (uint32_t)curva, 2);
    for (int i = 0; i < ni; i++) be(&t, 0x0000FFFFu, 4);
    int nodos = 1;
    for (int i = 0; i < ni; i++) nodos *= lado;
    for (int i = 0; i < nodos; i++)
        for (int q = 0; q < no; q++)
            be(&t, ni == 3 ? 40000u + (lisa ? 0 : azar(20000)) : q == 0 ? 0xFF00u - ((uint32_t)((int64_t)0xA000 * i / nodos) & (lisa ? 0xFF00u : 0xFFFFu)) : 0x7000u + (lisa ? 0 : azar(0x2000)), 2);
    for (int i = 0; i < no; i++)
        for (int v = 0; v < curva; v++) be(&t, (uint32_t)(65535 * (int64_t)v / (curva - 1)), 2);
    return t;
}

typedef struct {
    const char *que;
    bool detras;       /* las tablas, al final */
    int corta;         /* del flujo, si no es NADA, lo que se deja: por mil */
    int rompe;         /* el bloque de deflate que se rompe */
    int fuera;         /* la etiqueta (A2B1, A2B0, B2A0) que se sale del perfil */
    int quita;         /* la que no está */
    int dice;          /* lo que dice medir, por mil */
    int mas;           /* etiquetas de más, delante */
    bool vale;         /* no sale como DeviceCMYK */
    enum { SUELTO, COMPRIMIDO, A_MEDIAS } como; /* a medias: comprimido hasta la mitad de la última tabla, y desde ahí en bloques sin comprimir */
    int lado;          /* de la A2B1, si no es 0, y entonces todas lisas */
    int curva;         /* valores de las curvas de salida, si no es 0 */
    int cola;          /* ceros detrás del perfil, que no están en lo que dice medir */
} caso;

/* Los n bytes de c, comprimidos hasta mitad y lo demás sin comprimir. */
static texto comprimir(const char *c, size_t n, size_t mitad) {
    texto z = {0};
    z_stream s;
    memset(&s, 0, sizeof(s));
    hacer_sitio(&z, n + n / 100u + 4096u);
    if (deflateInit(&s, 6) != Z_OK) exit(2);
    s.next_in = (Bytef *)(uintptr_t)c;
    s.avail_in = (uInt)mitad;
    s.next_out = (Bytef *)z.b;
    s.avail_out = (uInt)(n + n / 100u + 4096u);
    if (deflate(&s, mitad < n ? Z_FULL_FLUSH : Z_NO_FLUSH) != Z_OK || (mitad < n && deflateParams(&s, 0, Z_DEFAULT_STRATEGY) != Z_OK)) exit(2);
    s.avail_in = (uInt)(n - mitad);
    if (deflate(&s, Z_FINISH) != Z_STREAM_END) exit(2);
    z.n = s.total_out;
    deflateEnd(&s);
    return z;
}

static texto perfil(const caso *c) {
    static const char firmas[3][5] = {"A2B1", "A2B0", "B2A0"};
    const bool lisa = c->lado != 0;
    const int curva = c->curva ? c->curva : 2;
    texto t[3] = {tabla(4, 3, lisa ? c->lado : 8, lisa, curva), tabla(4, 3, 7, lisa, curva), tabla(3, 4, 14, lisa, 2)}, p = {0};
    int n = c->mas;
    for (int i = 0; i < 3; i++) n += i != c->quita;
    for (int i = 0; i < 128; i++) be(&p, 0, 1);
    memcpy(p.b + 12, "prtrCMYKLab ", 12);
    memcpy(p.b + 36, "acsp", 4);
    be(&p, (uint32_t)n, 4);
    for (int i = 0; i < c->mas; i++) { anadir(&p, "desc", 4); be(&p, 128, 4); be(&p, 4, 4); }
    const size_t suyas = p.n;
    for (int i = 0; i < 3; i++)
        if (i != c->quita) { anadir(&p, firmas[i], 4); be(&p, 0, 4); be(&p, 0, 4); }
    if (c->detras) for (int i = 0; i < RELLENO; i++) be(&p, azar(256), 1);
    size_t e = suyas, mitad = 0;
    for (int i = 0; i < 3; i++) {
        if (i != c->quita) {
            mitad = p.n + t[i].n / 2u;
            en(&p, e + 4, (uint32_t)p.n);
            en(&p, e + 8, (uint32_t)t[i].n + (i == c->fuera ? 1u << 20 : 0u));
            anadir(&p, t[i].b, t[i].n);
            e += 12;
        }
        free(t[i].b);
    }
    if (!c->detras) for (int i = 0; i < RELLENO; i++) be(&p, azar(256), 1);
    en(&p, 0, (uint32_t)(p.n * (size_t)c->dice / 1000u));
    for (int i = 0; i < c->cola; i++) be(&p, 0, 1);
    texto z = c->como == SUELTO ? zlib_sin_comprimir(p.b, p.n) : comprimir(p.b, p.n, c->como == A_MEDIAS ? mitad : p.n);
    free(p.b);
    if (c->corta != NADA) z.n = z.n * (size_t)c->corta / 1000u;
    if (c->rompe != NADA) { /* los bloques sin comprimir son todos del mismo largo menos el último: se salta de uno en uno */
        size_t b = 2;
        for (int i = 0; i < c->rompe; i++) b += 5u + (size_t)((uint8_t)z.b[b + 1] | (uint8_t)z.b[b + 2] << 8);
        COMPROBAR(b + 4 < z.n, "%s: no hay bloque %d", c->que, c->rompe);
        if (b + 4 < z.n) z.b[b + 3] = (char)(z.b[b + 3] ^ 0x55);
    }
    return z;
}

/* La página 0 lleva colores y una imagen; la 1, los colores. */
static bp_doc *documento(pdf *const p, const texto *z, const char *extra, bool dispositivo) {
    texto t = {0};
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 2 /Kids [3 0 R 7 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ColorSpace << /C %s >> /XObject << /I 6 0 R >> >> >>",
               LADO, LADO, dispositivo ? "/DeviceCMYK" : "[/ICCBased 5 0 R]");
    poner(&t, "/C cs ");
    for (int i = 0; i < 64; i++)
        poner(&t, "%.3f %.3f %.3f %.3f scn %d %d 10 10 re f\n", (i % 4) / 3.0, (i / 4 % 4) / 3.0, (i / 16) / 3.0, (i % 5) / 4.0, 10 * (i % 10) + 5, 10 * (i / 10) + 5);
    poner(&t, "q 100 0 0 30 10 80 cm /I Do Q");
    pdf_contenido(p, t.b);
    pdf_flujo(p, z->b, z->n, "/N 4 /Alternate /DeviceCMYK %s", extra);
    pdf_flujo(p, "\x00\x40\x80\xF0\xFF\x00\x20\x00\x30\xC0\x10\x60\x00\x00\x00\xFF", 16,
              "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace %s", dispositivo ? "/DeviceCMYK" : "[/ICCBased 5 0 R]");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 8 0 R /Resources << /ColorSpace << /C %s >> >> >>",
               LADO, LADO, dispositivo ? "/DeviceCMYK" : "[/ICCBased 5 0 R]");
    *strstr(t.b, "q 100") = 0;
    pdf_contenido(p, t.b);
    pdf_acabar(p);
    free(t.b);
    bp_doc *d = pdf_abrir(p);
    if (!d) exit(2);
    return d;
}

static void pagina(const texto *z, const char *extra, bool dispositivo, int hilos, uint8_t *px) {
    pdf p = {0};
    bp_doc *d = documento(&p, z, extra, dispositivo);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

typedef struct { bp_doc *d; int pagina; uint8_t px[LADO * LADO * 4]; } a_la_vez;
static void *hilo(void *v) {
    a_la_vez *a = v;
    dibujar(a->d, a->pagina, LADO, LADO, 2, a->px);
    return NULL;
}

/* Los colores, sin imagen que prepare la rejilla, con ella ya preparada, y mientras otras páginas la preparan. */
static void sueltos(const texto *z) {
    enum { VECES = 20, HILOS = 6 };
    const size_t n = (size_t)LADO * LADO * 4u;
    static a_la_vez a[HILOS];
    static uint8_t px[2][LADO * LADO * 4], otra[LADO * LADO * 4];
    pdf p = {0};
    bp_doc *d = documento(&p, z, "/Filter /FlateDecode", false);
    dibujar(d, 1, LADO, LADO, 1, px[1]);
    dibujar(d, 0, LADO, LADO, 1, px[0]);
    dibujar(d, 1, LADO, LADO, 1, otra);
    COMPROBAR(memcmp(px[1], otra, n) == 0, "los colores cambian cuando una imagen ya ha pedido todos");
    bp_close(d);
    for (int v = 0; v < VECES; v++) {
        pthread_t th[HILOS];
        d = pdf_abrir(&p);
        for (int i = 0; i < HILOS; i++) {
            a[i].d = d;
            a[i].pagina = i % 3 != 0;
            if (pthread_create(&th[i], NULL, hilo, &a[i]) != 0) exit(2);
        }
        for (int i = 0; i < HILOS; i++) pthread_join(th[i], NULL);
        for (int i = 0; i < HILOS; i++) COMPROBAR(memcmp(a[i].px, px[a[i].pagina], n) == 0, "vez %d: la página %d, a la vez que otras, no sale igual", v, a[i].pagina);
        bp_close(d);
    }
    pdf_liberar(&p);
}

int main(void) {
    static const caso casos[] = {
        {"las tablas delante", false, NADA, NADA, NADA, NADA, 1000, 0, true},
        {"las tablas detrás", true, NADA, NADA, NADA, NADA, 1000, 0, true},
        {"el resto, dañado", false, NADA, 2, NADA, NADA, 1000, 0, true},
        {"el resto, cortado", false, 800, NADA, NADA, NADA, 1000, 0, true},
        {"cortado en las tablas", true, 700, NADA, NADA, NADA, 1000, 0, false},
        {"dañado en las tablas", false, NADA, 0, NADA, NADA, 1000, 0, false},
        {"la A2B1 se sale", false, NADA, NADA, 0, NADA, 1000, 0, true},
        {"la B2A0 se sale", false, NADA, NADA, 2, NADA, 1000, 0, true},
        {"sin A2B1", false, NADA, NADA, NADA, 0, 1000, 0, true},
        {"sin B2A0", false, NADA, NADA, NADA, 2, 1000, 0, true},
        {"dice medir menos", false, NADA, NADA, NADA, NADA, 10, 0, true},
        {"dice medir más", false, NADA, NADA, NADA, NADA, 1500, 0, true},
        {"noventa etiquetas", false, NADA, NADA, NADA, NADA, 1000, 87, true},
        {"doscientas etiquetas", false, NADA, NADA, NADA, NADA, 1000, 197, true},
        {"comprimido, las tablas delante", false, NADA, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO},
        {"comprimido, las tablas detrás", true, NADA, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO},
        {"comprimido, el resto cortado", false, 900, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO},
        {"comprimido, cortado en las tablas", true, 700, NADA, NADA, NADA, 1000, 0, false, COMPRIMIDO},
        {"a medias, las tablas delante", false, NADA, NADA, NADA, NADA, 1000, 0, true, A_MEDIAS},
        {"a medias, las tablas detrás", true, NADA, NADA, NADA, NADA, 1000, 0, true, A_MEDIAS},
        /* Lo que se guarda de este no llega a dieciséis veces el flujo, pero con lo que hace falta para dejar los nodos para luego, sí. */
        {"una rejilla de 17 que cabe por poco", false, NADA, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO, 17},
        {"curvas largas", false, NADA, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO, 0, 4096},
        {"una cola que no cabe", false, NADA, NADA, NADA, NADA, 1000, 0, true, COMPRIMIDO, 0, 0, 6 << 20},
    };
    const size_t n = (size_t)LADO * LADO * 4u;
    uint8_t *una = malloc(n), *entero = malloc(n), *disp = malloc(n);
    if (!una || !entero || !disp) return 2;
    for (size_t k = 0; k < sizeof(casos) / sizeof(casos[0]); k++) {
        const caso *c = &casos[k];
        texto z = perfil(c);
        COMPROBAR(z.n > 65536, "%s: el flujo es pequeño, %zu bytes", c->que, z.n);
        pagina(&z, "/Filter /FlateDecode", true, 1, disp);
        pagina(&z, "/Filter /FlateDecode /DecodeParms << /Predictor 1 >>", false, 1, entero);
        if (c->lado) COMPROBAR(z.n > 80000 && z.n < 115000, "%s: el flujo es de %zu bytes", c->que, z.n);
        if (c->cola) { /* inflado entero no vale; por partes sí, y da lo mismo que sin la cola */
            COMPROBAR(memcmp(disp, entero, n) == 0, "%s: inflado entero no sale como DeviceCMYK", c->que);
            free(z.b);
            caso sin = *c;
            sin.cola = 0;
            semilla = 5122026u;
            z = perfil(&sin);
            pagina(&z, "/Filter /FlateDecode", false, 1, entero);
            free(z.b);
            semilla = 5122026u;
            z = perfil(c);
        }
        COMPROBAR((memcmp(disp, entero, n) != 0) == c->vale, "%s: %s como DeviceCMYK", c->que, c->vale ? "sale" : "no sale");
        for (int hilos = 1; hilos <= 8; hilos *= 2) {
            pagina(&z, hilos == 2 ? "/Filter [/FlateDecode]" : "/Filter /FlateDecode", false, hilos, una);
            COMPROBAR(memcmp(una, entero, n) == 0, "%s: con %d hilos no da lo mismo que inflado entero", c->que, hilos);
        }
        if (c->como == COMPRIMIDO && c->vale) sueltos(&z);
        free(z.b);
    }
    free(una);
    free(entero);
    free(disp);
    return resultado("perfil_icc_parte");
}
