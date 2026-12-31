/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que puede gastar un flujo JBIG2 (Kripta Studios; ITU-T T.88): con segmentos de pocos bytes no se pasa de la cuota de
 * memoria, contando todo lo que se pide, y poner en la página una región que no ha costado nada descodificar también se
 * descuenta del trabajo. Sale con 0 si todo va bien. */
#include "prueba.h"

/* El descodificador, con una cuota de memoria pequeña y contando los bytes que tiene pedidos. */
#define CUOTA ((size_t)32 << 20)
static size_t pedidos, pico;

typedef union cabecera {
    size_t n;
    max_align_t alineada;
} cabecera;

static void *cuenta_malloc(size_t n) {
    cabecera *c = (cabecera *)calloc(1, sizeof(cabecera) + n);
    if (!c) return NULL;
    c->n = n;
    pedidos += n;
    if (pedidos > pico) pico = pedidos;
    return c + 1;
}

static void *cuenta_calloc(size_t n, size_t tam) { return cuenta_malloc(n * tam); }

static void cuenta_free(void *p) {
    if (!p) return;
    cabecera *c = (cabecera *)p - 1;
    pedidos -= c->n;
    free(c);
}

#define kripta_jbig2 jbig2_de_prueba
#define kripta_jbig2_g jbig2_g_de_prueba
#define kripta_jbig2_glob_vale glob_vale_de_prueba
#define kripta_jbig2_glob_bytes glob_bytes_de_prueba
#define kripta_jbig2_glob_soltar glob_soltar_de_prueba
#define malloc cuenta_malloc
#define calloc cuenta_calloc
#define free cuenta_free
#include "imagen/kripta_jbig2.c"
#undef malloc
#undef calloc
#undef free

static void entero(texto *t, uint32_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) {
        const uint8_t b = (uint8_t)(v >> (8 * i));
        anadir(t, &b, 1);
    }
}

/* La cabecera de un segmento de la página 1, que cita a otro si cita > 0. Los números van en 4 bytes. */
static void segmento(texto *t, uint32_t num, int tipo, uint32_t cita, size_t largo) {
    entero(t, 100000 + num, 4);
    entero(t, (uint32_t)tipo, 1);
    entero(t, cita ? 0x20 : 0, 1);
    if (cita) entero(t, 100000 + cita, 4);
    entero(t, 1, 1);
    entero(t, (uint32_t)largo, 4);
}

static void pagina(texto *t, uint32_t w, uint32_t h) {
    segmento(t, 1, 48, 0, 19);
    entero(t, w, 4);
    entero(t, h, 4);
    for (int i = 0; i < 11; i++) entero(t, 0, 1);
}

static void region(texto *t, uint32_t w, uint32_t h) {
    entero(t, w, 4);
    entero(t, h, 4);
    for (int i = 0; i < 9; i++) entero(t, 0, 1); /* en (0, 0) y con OR */
}

/* Escribe bits en un texto, el más alto de cada byte primero. */
typedef struct bits {
    texto *t;
    int libres;
} bits;

static void poner_bits(bits *b, uint32_t v, int n) {
    while (n-- > 0) {
        if (b->libres == 0) {
            entero(b->t, 0, 1);
            b->libres = 8;
        }
        b->libres--;
        b->t->b[b->t->n - 1] = (char)(b->t->b[b->t->n - 1] | (int)(((v >> n) & 1u) << b->libres));
    }
}

/* Una racha de la tabla B.1: 0 o al menos 65808. */
static void racha(bits *b, uint32_t v) {
    if (v == 0) {
        poner_bits(b, 0, 5);
    } else {
        poner_bits(b, 7, 3);
        poner_bits(b, v - 65808, 32);
    }
}

/* Un diccionario Huffman que exporta n símbolos: nuevos y de ancho 0, o los del segmento que cita. */
static void diccionario(texto *t, uint32_t num, uint32_t cita, uint32_t n) {
    texto d = {0};
    entero(&d, 1, 2);
    entero(&d, n, 4);
    entero(&d, cita ? 0 : n, 4);
    bits b = {&d, 0};
    if (!cita) {
        poner_bits(&b, 0, 1);                              /* altura 1 (B.4) */
        for (uint32_t i = 0; i < n; i++) poner_bits(&b, 0, 1); /* anchos 0 (B.2) */
        poner_bits(&b, 63, 6);                             /* no hay más */
        poner_bits(&b, 0, 5);                              /* mapa colectivo sin comprimir */
        b.libres = 0;
    }
    racha(&b, 0);
    racha(&b, n);
    segmento(t, num, 0, cita, d.n);
    anadir(t, d.b, d.n);
    free(d.b);
}

/* Descodifica t; devuelve el trabajo gastado y deja en pico lo más que ha tenido pedido. */
static int64_t gasto(texto *t, int w, int h, const char *caso) {
    const int64_t todo = (int64_t)1 << 30;
    int64_t queda = todo;
    pedidos = pico = 0;
    uint8_t *px = jbig2_de_prueba((const uint8_t *)t->b, t->n, NULL, 0, w, h, &queda);
    COMPROBAR(px != NULL, "%s: no sale la imagen", caso);
    cuenta_free(px);
    COMPROBAR(pedidos == 0, "%s: %zu bytes sin soltar", caso, pedidos);
    COMPROBAR(pico < CUOTA + CUOTA / 16, "%s: %zu bytes pedidos a la vez", caso, pico);
    free(t->b);
    *t = (texto){0};
    return todo - queda;
}

int main(void) {
    j2_mem = CUOTA;
    texto t = {0};

    /* Diccionarios sin símbolos que guardan sus contextos (7.4.2.1.1, bit 9): 73 KB cada uno. */
    pagina(&t, 8, 8);
    for (uint32_t i = 0; i < 2000; i++) {
        segmento(&t, 2 + i, 0, 0, 18);
        entero(&t, 0x200, 2);
        for (int k = 0; k < 16; k++) entero(&t, 0, 1);
    }
    gasto(&t, 8, 8, "contextos");

    /* Diccionarios que exportan los símbolos de otro. */
    pagina(&t, 8, 8);
    diccionario(&t, 2, 0, 100000);
    for (uint32_t i = 0; i < 200; i++) diccionario(&t, 3 + i, 2, 100000);
    gasto(&t, 8, 8, "exportados");

    /* Regiones intermedias vacías. */
    pagina(&t, 8, 8);
    for (uint32_t i = 0; i < 400000; i++) {
        segmento(&t, 2 + i, 36, 0, 18);
        region(&t, 0, 0);
        entero(&t, 1, 1);
    }
    gasto(&t, 8, 8, "intermedias");

    /* Tablas de Huffman propias (B.2) de un millón de líneas de un valor. */
    pagina(&t, 8, 8);
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t lineas = 1000000;
        segmento(&t, 2 + i, 53, 0, 9 + lineas / 4 + 1);
        entero(&t, 0, 1);
        entero(&t, 0, 4);
        entero(&t, lineas, 4);
        for (uint32_t k = 0; k <= lineas / 4; k++) entero(&t, 0xAA, 1);
    }
    gasto(&t, 8, 8, "tablas");

    /* Regiones de texto sin instancias, del tamaño de la página: solo cuesta ponerlas. */
    enum { LADO = 4000, REGIONES = 50 };
    pagina(&t, LADO, LADO);
    diccionario(&t, 2, 0, 65808);
    const int64_t antes = gasto(&t, LADO, LADO, "sin regiones");
    pagina(&t, LADO, LADO);
    diccionario(&t, 2, 0, 65808);
    for (uint32_t i = 0; i < REGIONES; i++) {
        segmento(&t, 3 + i, 6, 2, 17 + 6 + 4);
        region(&t, LADO, LADO);
        entero(&t, 0x200, 2);
        entero(&t, 0, 4);
        entero(&t, 0, 4);
    }
    const int64_t con = gasto(&t, LADO, LADO, "regiones") - antes, bytes = (int64_t)REGIONES * LADO * LADO / 8;
    COMPROBAR(con > bytes / 8, "poner %lld bytes en la página gasta %lld", (long long)bytes, (long long)con);
    return resultado("jbig2_cuotas");
}
