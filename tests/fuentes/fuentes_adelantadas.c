/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las fuentes que se inflan por adelantado (src/fuentes/kripta_fuentes_adelantadas.inc). Incluye kripta_fuentes.c. Con flujos de
 * todas clases (los que se adelantan, los que son pocos bytes o demasiados, con otros filtros o estropeados):
 *  1. kf_leer_flujo da los mismos bytes y cobra lo mismo en un documento que los adelanta que en otro que no.
 *  2. Lo adelantado para un tope mayor no se usa con uno menor, y un flujo no se adelanta dos veces.
 *  3. Con varias páginas a la vez, que abren, encargan, leen y cierran en cualquier orden, tampoco cambia nada.
 *  4. Cerrar el documento con flujos a medias o sin usar no deja nada suelto (con ASan).
 *  5. El explorador de una página encarga las fuentes, a través de lo que sea, sin que la página pague nada que no pagara: no infla
 *     object streams para llegar a ellas, y si ya los inflaba, cada uno una vez aunque mil claves lleven a él.
 * Sale con 0 si todo va bien. */
#include "fuentes/kripta_fuentes.c"

#include <stdio.h>
#include <unistd.h>
#include <zlib.h>

enum { N = 20, PAGINAS = 4, VUELTAS = 12 };
static uint8_t *pdf;
static size_t largo;
static int fallos;

static void mal(const char *que, int i) {
    fprintf(stderr, "mal: %s (flujo %d)\n", que, i);
    __atomic_fetch_add(&fallos, 1, __ATOMIC_RELAXED);
}

static uint32_t azar(uint32_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

/* Un PDF de una página cuyos objetos 4 a 3 + N son los flujos. */
static void hacer_pdf(void) {
    size_t pos[4 + N] = {0};
    uint32_t s = 2463534242u;
    pdf = (uint8_t *)malloc((size_t)16 << 20);
    if (!pdf) exit(2);
    char *p = (char *)pdf;
    p += sprintf(p, "%%PDF-1.7\n");
    static const char *const fijos[] = {"<</Type/Catalog/Pages 2 0 R>>", "<</Type/Pages/Kids[3 0 R]/Count 1>>",
                                        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 9 9]/Font<</A 1 0 R/B 2 0 R/C<<>>>>>>"};
    for (int i = 0; i < 3; i++) {
        pos[1 + i] = (size_t)((uint8_t *)p - pdf);
        p += sprintf(p, "%d 0 obj%s endobj\n", 1 + i, fijos[i]);
    }
    for (int i = 0; i < N; i++) {
        size_t n = i % 10 == 7 ? 100u : i == 8 ? (size_t)5 << 20 : 20000u + azar(&s) % 200000u;
        uint8_t *d = (uint8_t *)malloc(n), *z = (uint8_t *)malloc(compressBound(n));
        if (!d || !z) exit(2);
        for (size_t k = 0; k < n; k++) d[k] = (uint8_t)(azar(&s) % 5u ? k / 64u : azar(&s));
        uLongf m = compressBound(n);
        if (compress2(z, &m, d, n, 1) != Z_OK) exit(2);
        if (i % 10 == 9) z[m - 1] ^= 1u; /* la suma no cuadra: se lee como un flujo cortado */
        pos[4 + i] = (size_t)((uint8_t *)p - pdf);
        p += sprintf(p, "%d 0 obj<</Length %lu/Filter%s>>stream\n", 4 + i, (unsigned long)m,
                     i % 10 == 4 ? "[/FlateDecode]" : i % 10 == 5 ? "/FlateDecode/DecodeParms<</Predictor 1>>" : "/FlateDecode");
        memcpy(p, z, m);
        p += m;
        p += sprintf(p, "\nendstream endobj\n");
        free(d);
        free(z);
    }
    const size_t xref = (size_t)((uint8_t *)p - pdf);
    p += sprintf(p, "xref\n0 %d\n0000000000 65535 f \n", 4 + N);
    for (int i = 1; i < 4 + N; i++) p += sprintf(p, "%010lu 00000 n \n", (unsigned long)pos[i]);
    p += sprintf(p, "trailer<</Size %d/Root 1 0 R>>\nstartxref\n%lu\n%%%%EOF\n", 4 + N, (unsigned long)xref);
    largo = (size_t)((uint8_t *)p - pdf);
}

static bp_doc *abrir(void) {
    bp_doc *doc = bp_open_memory(pdf, largo, NULL, 0);
    if (!doc || !kf_cache(doc) || !doc->kf->ade) exit(2);
    return doc;
}

static uint8_t *bien[N]; /* lo que se lee sin adelantar nada */
static size_t n_bien[N], cobra[N];

/* Lee el flujo i con el cerrojo de las fuentes, como bp_kf_buscar, y mira que sea el bueno. */
static void leer(bp_doc *doc, int i, size_t tope) {
    bp_arena a;
    bp_arena_init(&a, 4096);
    size_t n = 0;
    pthread_mutex_lock(&doc->kf->mu);
    const size_t antes = doc->kf->bytes;
    uint8_t *d = kf_leer_flujo(doc, &a, bp_load_obj(doc, &a, 4 + i), tope, &n);
    const size_t paga = doc->kf->bytes - antes;
    pthread_mutex_unlock(&doc->kf->mu);
    if (tope == KF_MAX_PROG_BYTES) {
        if (!d != !bien[i] || n != n_bien[i] || (d && memcmp(d, bien[i], n) != 0)) mal("no son los mismos bytes", i);
        if (paga != cobra[i]) mal("no cobra lo mismo", i);
    } else if (n > tope) mal("pasa del tope", i);
    free(d);
    bp_arena_free(&a);
}

static void encargar(bp_doc *doc, int i) {
    bp_arena a;
    bp_arena_init(&a, 4096);
    bp_kf_adelantar(doc, bp_load_obj(doc, &a, 4 + i));
    bp_arena_free(&a);
}

typedef struct { bp_doc *doc; uint32_t s; } pagina;
static void *paginas(void *arg) {
    pagina *p = (pagina *)arg;
    for (int v = 0; v < 3; v++) {
        const bool mia = bp_kf_adelanto_abrir(p->doc, 2 + (int)(azar(&p->s) % 4u));
        for (int k = 0; mia && k < 5; k++) encargar(p->doc, (int)(azar(&p->s) % N));
        for (int k = 0; k < 4; k++) leer(p->doc, (int)(azar(&p->s) % N), KF_MAX_PROG_BYTES);
        if (mia) bp_kf_adelanto_cerrar(p->doc);
    }
    return NULL;
}

/* ---- el explorador ---- */
static char *ex;
static size_t ex_pos[80];
static size_t exn;
static void trozo(const void *d, size_t n) {
    memcpy(ex + exn, d, n);
    exn += n;
}
static void objeto(int n, const char *dic, const uint8_t *d, size_t nd) { /* d: con stream */
    char c[256];
    ex_pos[n] = exn;
    trozo(c, (size_t)snprintf(c, sizeof(c), "%d 0 obj", n));
    trozo(dic, strlen(dic));
    if (d) {
        trozo("stream\n", 7);
        trozo(d, nd);
        trozo("\nendstream", 10);
    }
    trozo(" endobj\n", 8);
}
enum { MEGA = 1 << 20, EN_OBJSTM = 60 }; /* los objetos de EN_OBJSTM en adelante viven en el 50, que infla MEGA y no vale */

/* Lo que ha pagado la página en sus dos cuentas: la de los object streams y la de lo demás. */
static int64_t pagado(bp_doc *doc) {
    const bp_cuenta *const c = bp_cuenta_de(doc);
    return __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED) + __atomic_load_n(&c->dec_objstm, __ATOMIC_RELAXED);
}

/* Lo que paga la página por explorar los recursos res con hilos hilos, cuando ya ha encargado la fuente 20; -1 si no la encarga. */
static int64_t explora(const char *res, const char *descr, const char *largo20) {
    uint8_t *d = (uint8_t *)malloc(MEGA), *z = (uint8_t *)malloc(compressBound(MEGA));
    ex = (char *)malloc((size_t)4 << 20);
    if (!d || !z || !ex) exit(2);
    exn = 0;
    trozo("%PDF-1.7\n", 9);
    objeto(1, "<</Type/Catalog/Pages 2 0 R>>", NULL, 0);
    objeto(2, "<</Type/Pages/Kids[3 0 R]/Count 1>>", NULL, 0);
    char c[8192];
    snprintf(c, sizeof(c), "<</Type/Page/Parent 2 0 R/MediaBox[0 0 9 9]/Resources%s>>", res);
    objeto(3, c, NULL, 0);
    objeto(4, "<</F 5 0 R/G 6 0 R>>", NULL, 0);
    objeto(5, "<</Type/Font/FontDescriptor 60 0 R>>", NULL, 0);
    objeto(6, "<</Type/Font/DescendantFonts[7 0 R]>>", NULL, 0);
    objeto(7, "<</Type/Font/FontDescriptor 8 0 R>>", NULL, 0);
    objeto(8, descr, NULL, 0);
    objeto(9, "<</Type/ExtGState/ca 1>>", NULL, 0);
    uint32_t s = 88172645u;
    for (int i = 0; i < 60000; i++) d[i] = (uint8_t)(azar(&s) % 64u);
    uLongf m = compressBound(MEGA);
    if (compress2(z, &m, d, 60000, 1) != Z_OK) exit(2);
    char n[32];
    snprintf(n, sizeof(n), " %lu ", (unsigned long)m);
    objeto(10, n, NULL, 0);
    snprintf(c, sizeof(c), "<</Filter/FlateDecode/Length %s>>", largo20 ? largo20 : n);
    objeto(20, c, z, m);
    memset(d, ' ', MEGA);
    m = compressBound(MEGA);
    if (compress2(z, &m, d, MEGA, 9) != Z_OK) exit(2);
    snprintf(c, sizeof(c), "<</Type/ObjStm/N 9/First 90/Filter/FlateDecode/Length %lu>>", (unsigned long)m);
    objeto(50, c, z, m);
    /* la tabla, en un flujo sin filtro: 1 + 4 + 1 bytes por objeto */
    static uint8_t t[80 * 6];
    memset(t, 0, sizeof(t));
    ex_pos[51] = exn;
    for (int i = 1; i < 70; i++) {
        const size_t v = i >= EN_OBJSTM ? 50u : ex_pos[i];
        if (v == 0) continue;
        t[6 * i] = i >= EN_OBJSTM ? 2 : 1;
        for (int k = 0; k < 4; k++) t[6 * i + 1 + k] = (uint8_t)(v >> (24 - 8 * k));
        t[6 * i + 5] = (uint8_t)(i >= EN_OBJSTM ? i - EN_OBJSTM : 0);
    }
    const size_t xref = exn;
    objeto(51, "<</Type/XRef/Size 70/W[1 4 1]/Root 1 0 R/Length 420>>", t, 420);
    trozo(c, (size_t)snprintf(c, sizeof(c), "startxref\n%lu\n%%%%EOF\n", (unsigned long)xref));

    bp_doc *doc = bp_open_memory((const uint8_t *)ex, exn, NULL, 0);
    if (!doc || !kf_cache(doc) || !doc->kf->ade) exit(2);
    bp_arena a;
    bp_arena_init(&a, 4096);
    const bp_val *r = bp_dict_get(bp_load_obj(doc, &a, 3), "Resources");
    const int64_t antes = pagado(doc);
    void *x = bp_fijo_explorar_ini(doc, r, 4);
    bool esta = false;
    for (int i = 0; x && !esta && i < 3000; i++) {
        pthread_mutex_lock(&doc->kf->ade->mu);
        for (int k = 0; k < doc->kf->ade->n; k++) esta |= doc->kf->ade->v[k].off > ex_pos[20] && doc->kf->ade->v[k].off < ex_pos[50];
        pthread_mutex_unlock(&doc->kf->ade->mu);
        if (!esta) usleep(1000);
    }
    bp_fijo_explorar_fin(x);
    const int64_t cobro = esta ? pagado(doc) - antes : -1;
    bp_arena_free(&a);
    bp_close(doc);
    free(ex);
    free(d);
    free(z);
    return cobro;
}

static void explorador(void) {
    char mil[4096] = "<</Type/FontDescriptor";
    for (int i = 0; i < 100; i++) sprintf(mil + strlen(mil), "/FontFile%d 61 0 R", i + 10);
    strcat(mil, "/FontFile2 20 0 R>>");
    const char *const uno = "<</FontFile2 20 0 R>>", *const solo = "<</Font 4 0 R>>", *const con = "<</Font 4 0 R/ExtGState<</Z 62 0 R>>>>";
    if (explora(solo, uno, NULL) != 0) mal("una fuente suelta no se encarga, o se paga", 1);
    if (explora("<</Font<</F 5 0 R/G 6 0 R>>>>", uno, "10 0 R") != 0) mal("con su largo en otro objeto no se encarga, o se paga", 2);
    if (explora(solo, mil, NULL) != 0) mal("se infla para buscar fuentes", 3);
    if (explora(solo, uno, "63 0 R") != -1) mal("se encarga una cuyo largo hay que inflar", 4);
    /* con un object stream a la vista ya se inflaba: una vez por oleada y otra por objeto que se busca en él */
    const int64_t a = explora(con, uno, NULL), b = explora(con, mil, NULL);
    if (a < MEGA || b < a || b > a + 3 * MEGA) mal("cada clave infla el mismo flujo", (int)(b / MEGA));
}

int main(void) {
    explorador();
    hacer_pdf();
    bp_doc *doc = abrir();
    for (int i = 0; i < N; i++) {
        bp_arena a;
        bp_arena_init(&a, 4096);
        const size_t antes = doc->kf->bytes;
        bien[i] = kf_leer_flujo(doc, &a, bp_load_obj(doc, &a, 4 + i), KF_MAX_PROG_BYTES, &n_bien[i]);
        cobra[i] = doc->kf->bytes - antes;
        if (!bien[i]) mal("no se lee", i);
        bp_arena_free(&a);
    }
    bp_close(doc);

    int usados = 0;
    for (int de = 0; de < N; de += 5) { /* de cinco en cinco: caben */
        doc = abrir();
        if (!bp_kf_adelanto_abrir(doc, 4)) mal("no se abre", de);
        if (bp_kf_adelanto_abrir(doc, 4)) mal("dos paginas a la vez", de);
        for (int i = de; i < de + 5; i++) encargar(doc, i);
        const int n = doc->kf->ade->n;
        for (int i = de; i < de + 5; i++) encargar(doc, i);
        if (doc->kf->ade->n != n) mal("se encarga dos veces", de);
        for (int i = 0; i < n; i++) { /* a que acaben todos */
            pthread_mutex_lock(&doc->kf->ade->mu);
            const kf_ade_estado e = doc->kf->ade->v[i].estado;
            usados += e == KF_ADE_HECHO;
            if (e == KF_ADE_A_MEDIAS || (e == KF_ADE_ESPERA && doc->kf->ade->vivos > 0)) {
                pthread_cond_wait(&doc->kf->ade->c, &doc->kf->ade->mu);
                i--;
            }
            pthread_mutex_unlock(&doc->kf->ade->mu);
        }
        leer(doc, de, 5000); /* adelantado o no, no cabe */
        for (int i = de + 4; i >= de; i--) leer(doc, i, KF_MAX_PROG_BYTES);
        bp_kf_adelanto_cerrar(doc);
        bp_close(doc);
    }
    if (usados < 10) mal("casi nada se adelanta", usados);

    doc = abrir();
    bp_arena a;
    bp_arena_init(&a, 4096);
    int num[4];
    const bp_val *res = bp_dict_get(bp_load_obj(doc, &a, 3), "Font"); /* 1, 2 y uno directo */
    if (bp_kf_faltan(doc, res, num, 1) != 1 || num[0] != 1 || bp_kf_faltan(doc, res, num, 4) != 1 || num[0] != 2) mal("no son las que faltan", 0);
    if (bp_kf_faltan(doc, res, num, 4) != 0) mal("una fuente se da dos veces", 0);
    bp_arena_free(&a);
    bp_close(doc);

    for (int v = 0; v < VUELTAS; v++) {
        doc = abrir();
        pthread_t th[PAGINAS];
        pagina p[PAGINAS];
        for (int i = 0; i < PAGINAS; i++) {
            p[i] = (pagina){doc, 1u + (uint32_t)(v * PAGINAS + i) * 2654435761u};
            if (pthread_create(&th[i], NULL, paginas, &p[i]) != 0) exit(2);
        }
        for (int i = 0; i < PAGINAS; i++) pthread_join(th[i], NULL);
        if (bp_kf_adelanto_abrir(doc, 4)) /* y se cierra con flujos a medias, sin acabar la pagina */
            for (int i = 0; i < N; i++) encargar(doc, i);
        bp_close(doc);
    }
    for (int i = 0; i < N; i++) free(bien[i]);
    free(pdf);
    printf("%d adelantados; %d fallos\n", usados, fallos);
    return fallos != 0;
}
