/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las imágenes de un contenido se descodifican en otros hilos mientras se dibuja lo de antes (kripta_imagen_adelantada.inc): ha de
 * salir lo mismo que con un hilo, que no adelanta nada. Con máscaras, repetidas, dentro de un formulario, rotas, nombradas y no
 * pintadas, varios hilos con el mismo documento, y cerrándolo cuando aún queda alguna a medias. Y no se gasta en lo que no se sabe si
 * se usa: ni se infla un object stream para mirar una imagen que solo sale en un comentario, ni un flujo que da más de lo que dice.
 * Un JPEG de cuatro componentes se adelanta como lo va a pedir quien lo pinta, diga lo que diga su /ColorSpace, y no se lee dos veces.
 * El que va dentro de Flate se adelanta igual, si no se infla mucho más de lo que ocupa. Muchas pequeñas, también.
 * Al dibujar una página, que llegue antes un hilo u otro depende de la máquina: ahí solo se mira que salga lo mismo. Que se adelanta
 * se comprueba aparte, esperando a los hilos antes de pintar la primera imagen (comprobar_adelanto). */
#include "prueba.h"
#include "bp_internal.h"
#include <pthread.h>

enum { LADO = 300, W = 700, H = 500, IMAGENES = 6, PAGINAS = 4 };

static void crear(pdf *p) {
    static const char *const clases[IMAGENES] = {
        "/ColorSpace /DeviceRGB", "/ColorSpace /DeviceRGB /SMask 5 0 R", "/ColorSpace /DeviceGray /Mask [10 90]",
        "/ColorSpace /DeviceRGB /Mask 6 0 R", "/ColorSpace /DeviceCMYK", "/ColorSpace /DeviceRGB",
    };
    static const int comps[IMAGENES] = {3, 3, 1, 3, 4, 3};
    static char d[W * H * 4], a[W * H];
    for (size_t i = 0; i < sizeof(d); i++) d[i] = (char)((i * 2654435769u) >> 21);
    for (size_t i = 0; i < sizeof(a); i++) a[i] = (char)(i / 97);
    pdf_arbol(p, PAGINAS, 7 + IMAGENES, 2);
    static char o[60000];
    size_t n = 0;
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    const size_t antes = n;
    static const char dentro[] = "q 0.7 0 0 0.7 20 30 cm /C Do 0.5 0 0 0.5 0 0 cm /B Do Q";
    pdf_flujo(p, dentro, sizeof(dentro) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Resources"
              " << /XObject << /B 8 0 R /C 9 0 R >> >>"); /* 3 */
    pdf_objeto(p, "%s", "<< >>"); /* 4 */
    texto z = zlib_sin_comprimir(a, sizeof(a));
    pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray"
              " /Filter /FlateDecode", W, H);
    pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 1 /ImageMask true"
              " /Filter /FlateDecode", W, H);
    free(z.b);
    for (int c = 0; c < IMAGENES; c++) {
        z = zlib_sin_comprimir(d, (size_t)(W * H * comps[c]));
        if (c == 5) memset(z.b + z.n / 2, 0x7F, z.n / 4); /* rota a la mitad */
        pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 %s /Filter /FlateDecode", W, H,
                  clases[c]);
        free(z.b);
    }
    static const char *const que[PAGINAS] = {
        "q 200 0 0 140 10 10 cm /A Do Q q 90 0 0 150 200 20 cm /B Do Q q 120 0 0 60 30 200 cm /C Do Q q 80 0 0 80 170 200 cm /D Do Q",
        ("q 100 0 0 90 5 5 cm /A Do Q q 100 20 -10 90 100 5 cm /A Do Q q 60 0 0 90 220 5 cm /E Do Q q 150 0 0 90 5 150 cm /F Do Q"
         " q 90 0 0 90 190 180 cm /B Do Q"),
        "q 260 0 0 260 10 10 cm /X Do Q q 50 0 0 50 240 240 cm /E Do Q", /* con un formulario */
        "q 10 0 0 10 900 900 cm /A Do Q q 0 0 0 0 re W n 100 0 0 100 0 0 cm /B Do Q false /C Do BX EX /D Do", /* no se ven */
    };
    for (int i = 0; i < PAGINAS; i++) {
        n = antes + (size_t)snprintf(o + antes, sizeof(o) - antes, "%s\n", que[i]);
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /A 7 0 R /B 8 0 R"
                      " /C 9 0 R /D 10 0 R /E 11 0 R /F 12 0 R /X 3 0 R >> >> >>", LADO, LADO, 8 + IMAGENES + 2 * i);
        pdf_flujo(p, o, n, "%s", "");
    }
    pdf_acabar(p);
}

static uint64_t cogidas_de(const bp_doc *d) { return d->adl_cogidas[0] + d->adl_cogidas[1]; }
static uint64_t tiradas_de(const bp_doc *d) { return d->adl_tiradas[0] + d->adl_tiradas[1]; }

/* Empieza con el contenido de la página, que es el objeto hoja, como quien la dibuja; espera a que los hilos acaben, y entonces pinta sus
 * imágenes una a una, o solo la del objeto dentro si no es 0. Se han de usar justo usadas y tirar tiradas, no puede quedar ninguna, y sale lo mismo que sin adelantar. */
static void comprobar_adelanto(const pdf *p, int hoja, int dentro, const char *que, uint64_t usadas, uint64_t tiradas) {
    static float una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(p);
        d->mem_budget_bytes = (size_t)2 << 30; /* con poca no se adelanta, y aquí no se mira la de la máquina */
        bp_arena arena;
        bp_arena_init(&arena, 65536);
        const bp_val *pag = bp_load_obj(d, &arena, hoja), *res = bp_dict_get_resolved(d, &arena, pag, "Resources");
        const bp_val *xo = bp_dict_get_resolved(d, &arena, res, "XObject");
        size_t n = 0;
        uint8_t *c = bp_decode_stream(d, &arena, bp_dict_get_resolved(d, &arena, pag, "Contents"), &n);
        if (!c || (!dentro && (!xo || xo->type != BP_VAL_DICT))) {
            fprintf(stderr, "FALLO: %s: no se lee la página\n", que);
            exit(1);
        }
        struct bp_adelanto *antes, *const a = bp_adelanto_empezar(d, &arena, c, n, res, hilos, true, &antes);
        bp_adelanto_esperar(d);
        float *px = hilos == 1 ? una : otra;
        for (size_t i = 0; i < LADO * LADO * 4; i++) px[i] = 1.0f;
        bp_surface s = {LADO, LADO, px, false, NULL, 0.0f};
        for (int i = 0; i < (dentro ? 1 : xo->u.dict.len); i++) {
            const bp_val *im = dentro ? bp_load_obj(d, &arena, dentro) : bp_resolve(d, &arena, xo->u.dict.kvs[i].val);
            if (!bp_val_is_name(bp_dict_get_resolved(d, &arena, im->u.stream.dict, "Subtype"), "Image")) continue;
            const bp_mat m = {70.0, 0.0, 0.0, 60.0, i * 37 % 230, i * 53 % 240};
            COMPROBAR(bp_render_image_xobject(d, &arena, im, m, 1.0f, BP_BM_NORMAL, &s, 1) == 0, "%s: no se pinta la %d", que, i);
        }
        bp_adelanto_acabar(a, antes);
        COMPROBAR(cogidas_de(d) == (hilos == 1 ? 0u : usadas) && tiradas_de(d) == (hilos == 1 ? 0u : tiradas) && d->adl_vivos == 0,
                  "%s, objeto %d, %d hilos: se usan %d adelantadas, se tiran %d y quedan %d bytes", que, hoja, hilos,
                  (int)cogidas_de(d), (int)tiradas_de(d), (int)d->adl_vivos);
        COMPROBAR(hilos == 1 || memcmp(una, otra, sizeof(una)) == 0, "%s, %d hilos: sale otra cosa", que, hilos);
        free(c);
        bp_arena_free(&arena);
        bp_close(d);
    }
}

/* La página nombra un formulario con dos imágenes, y los hilos se las saltan: porque ya hay mucho apartado, o porque las de dentro no
 * aciertan. Al llegar al formulario las adelanta él: la segunda y su máscara, que la primera la hace quien dibuja. */
static void comprobar_saltadas(const pdf *p) {
    static float px[LADO * LADO * 4];
    for (int k = 0; k < 2; k++) {
        bp_doc *d = pdf_abrir(p);
        d->mem_budget_bytes = (size_t)2 << 30;
        bp_arena arena;
        bp_arena_init(&arena, 65536);
        const bp_val *pag = bp_load_obj(d, &arena, 17), *form = bp_load_obj(d, &arena, 3);
        const bp_val *res[2] = {bp_dict_get_resolved(d, &arena, pag, "Resources"), bp_dict_get_resolved(d, &arena, form->u.stream.dict, "Resources")};
        uint8_t *c[2];
        size_t n[2];
        c[0] = bp_decode_stream(d, &arena, bp_dict_get_resolved(d, &arena, pag, "Contents"), &n[0]);
        c[1] = bp_decode_stream(d, &arena, form, &n[1]);
        const uint64_t mucho = (uint64_t)1 << 40;
        if (k) d->adl_tiradas[1] = 100;
        else d->adl_vivos = mucho;
        struct bp_adelanto *antes[2], *a[2];
        a[0] = bp_adelanto_empezar(d, &arena, c[0], n[0], res[0], 8, true, &antes[0]);
        bp_adelanto_esperar(d);
        if (!k) d->adl_vivos -= mucho;
        a[1] = bp_adelanto_empezar(d, &arena, c[1], n[1], res[1], 8, false, &antes[1]);
        bp_adelanto_esperar(d);
        bp_surface s = {LADO, LADO, px, false, NULL, 0.0f};
        for (int num = 9; num >= 8; num--) {
            const bp_mat m = {70.0, 0.0, 0.0, 60.0, 20.0, 30.0};
            COMPROBAR(bp_render_image_xobject(d, &arena, bp_load_obj(d, &arena, num), m, 1.0f, BP_BM_NORMAL, &s, 1) == 0, "no se pinta la %d", num);
        }
        COMPROBAR(d->adl_cogidas[0] == 2 && d->adl_cogidas[1] == 0, "saltadas, %d: el formulario usa %d adelantadas, y %d de fuera", k,
                  (int)d->adl_cogidas[0], (int)d->adl_cogidas[1]);
        for (int i = 1; i >= 0; i--) {
            bp_adelanto_acabar(a[i], antes[i]);
            free(c[i]);
        }
        COMPROBAR(d->adl_vivos == 0, "saltadas, %d: quedan %d bytes apartados", k, (int)d->adl_vivos);
        bp_arena_free(&arena);
        bp_close(d);
    }
}

/* Una página pinta el mismo contenido n veces, como en n formularios. La primera vez cada imagen se paga; la segunda ya está pagada y sin
 * guardar, y también se coge la adelantada; desde la tercera la página la tiene, aunque el documento la suelte, y no se adelanta. */
static void comprobar_pagadas(const pdf *p, int hoja, int n, int distintas) {
    static float px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(p);
    d->mem_budget_bytes = (size_t)2 << 30;
    bp_cuenta cuenta = {.lista = true}, *const fuera = bp_cuenta_abrir(&cuenta);
    bp_arena arena;
    bp_arena_init(&arena, 65536);
    const bp_val *pag = bp_load_obj(d, &arena, hoja), *res = bp_dict_get_resolved(d, &arena, pag, "Resources");
    const bp_val *xo = bp_dict_get_resolved(d, &arena, res, "XObject");
    size_t largo = 0;
    uint8_t *c = bp_decode_stream(d, &arena, bp_dict_get_resolved(d, &arena, pag, "Contents"), &largo);
    if (!c || !xo || xo->type != BP_VAL_DICT) exit(1);
    bp_surface s = {LADO, LADO, px, false, NULL, 0.0f};
    int64_t cobrado = 0;
    for (int v = 0; v < n; v++) {
        struct bp_adelanto *antes, *const a = bp_adelanto_empezar(d, &arena, c, largo, res, 4, false, &antes);
        bp_adelanto_esperar(d);
        for (int i = 0; i < xo->u.dict.len; i++) {
            const bp_mat m = {70.0, 0.0, 0.0, 60.0, i * 37 % 230, i * 53 % 240};
            COMPROBAR(bp_render_image_xobject(d, &arena, bp_resolve(d, &arena, xo->u.dict.kvs[i].val), m, 1.0f, BP_BM_NORMAL, &s, 1) == 0, "pagadas: no se pinta la %d", i);
        }
        bp_adelanto_acabar(a, antes);
        const uint64_t van = (uint64_t)distintas * (v ? 2u : 1u);
        COMPROBAR(d->adl_cogidas[0] == van && d->adl_tiradas[0] == 0 && d->adl_vivos == 0, "pagadas, vez %d: se han usado %d adelantadas, y no %d; se tiran %d y quedan %d bytes", v + 1,
                  (int)d->adl_cogidas[0], (int)van, (int)d->adl_tiradas[0], (int)d->adl_vivos);
        if (v == 0) cobrado = cuenta.dec_imagenes;
        COMPROBAR(cobrado > 0 && cuenta.dec_imagenes == cobrado, "pagadas, vez %d: se cobran otra vez", v + 1);
        if (v > 0) bp_img_vaciar(d); /* la página las sigue teniendo */
    }
    free(c);
    bp_cuenta_abrir(fuera);
    bp_img_pagadas_soltar(&cuenta);
    bp_arena_free(&arena);
    bp_close(d);
}

/* Quien dibuja una página empieza el adelanto con los hilos que le dan. Al volver, o queda algún hilo por acabar, o ha leído algo; solo
 * si acaba justo entonces sin leer nada no se nota, y se dibuja otra vez. */
static void comprobar_pagina(const pdf *p) {
    static uint8_t px[LADO * LADO * 4];
    bool visto = false;
    for (int v = 0; v < 300 && !visto; v++) {
        bp_doc *d = pdf_abrir(p);
        d->mem_budget_bytes = (size_t)2 << 30;
        dibujar(d, 0, LADO, LADO, 8, px);
        pthread_mutex_lock(&d->ig_mu);
        visto = d->adl_hilos > 0;
        pthread_mutex_unlock(&d->ig_mu);
        bp_adelanto_esperar(d);
        visto |= cogidas_de(d) + tiradas_de(d) > 0;
        bp_close(d);
    }
    COMPROBAR(visto, "al dibujar la página no se adelanta nada");
}

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, 0, 0};
    anadir(x, e, sizeof(e));
}

/* La página nombra en un comentario /A, con su /Width en un object stream, y pinta /B, que da cuatro veces lo que dice; o al revés. */
enum { OBJSTM = 5, IMG_A, IMG_B, XREF, ANCHO, TAMANO };
static pdf con_trampas(bool pinta_a) {
    static uint8_t d[W * H * 4];
    static char o[60000];
    for (size_t i = 0; i < sizeof(d); i++) d[i] = (uint8_t)(i / 911);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /A %d 0 R /B %d 0 R >> >> >>",
               LADO, LADO, IMG_A, IMG_B);
    size_t n = 0;
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    n += (size_t)snprintf(o + n, sizeof(o) - n, "q 200 0 0 200 20 20 cm /%c Do Q\n%% /%c Do \n", pinta_a ? 'A' : 'B', pinta_a ? 'B' : 'A');
    pdf_flujo(&p, o, n, "%s", "");
    char dentro[40];
    const int cabecera = snprintf(dentro, sizeof(dentro), "%d 0 ", ANCHO);
    snprintf(dentro + cabecera, sizeof(dentro) - (size_t)cabecera, "%d ", W);
    pdf_flujo(&p, dentro, strlen(dentro), "/Type /ObjStm /N 1 /First %d", cabecera);
    static const char *const ancho[2] = {"9 0 R", "700"};
    for (int i = 0; i < 2; i++) {
        texto z = zlib_sin_comprimir((const char *)d, (size_t)W * H * (i ? 4 : 1));
        pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %s /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray"
                  " /Filter /FlateDecode", ancho[i], H);
        free(z.b);
    }
    texto x = {0};
    const size_t xref = p.t.n;
    for (int i = 0; i < TAMANO; i++) entrada(&x, i == 0 ? 0 : i == ANCHO ? 2 : 1, i == 0 ? 0 : i == ANCHO ? OBJSTM : i == XREF ? xref : p.pos[i - 1]);
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R", (int)TAMANO);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", xref);
    free(x.b);
    return p;
}

static void comprobar_trampas(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int k = 0; k < 2; k++) {
        pdf p = con_trampas(k == 1);
        for (int v = 0; v < 6; v++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO, LADO, v ? 8 : 1, v ? otra : una);
            bool leido = false;
            for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) leido |= d->objstm_cache[i].stm_obj_num == OBJSTM;
            COMPROBAR(leido == (k == 1), "trampa %d: el object stream %s", k, leido ? "se lee sin hacer falta" : "no se ha leído");
            COMPROBAR(cogidas_de(d) == 0, "trampa %d: se adelanta un flujo que da de más, o sin leer su /Width", k);
            COMPROBAR(v == 0 || memcmp(una, otra, sizeof(una)) == 0, "trampa %d: distinta con 8 hilos", k);
            bp_close(d);
        }
        const uint8_t blanco[3] = {255, 255, 255};
        COMPROBAR(memcmp(una + (LADO * 150 + 150) * 4, blanco, 3) != 0, "trampa %d: no sale la imagen", k);
        pdf_liberar(&p);
    }
}

/* Una página que nombra imágenes que no se ven, dibujada muchas veces: se deja de adelantar. */
static void comprobar_tiradas(void) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    crear(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int v = 0; v < 60; v++) dibujar(d, PAGINAS - 1, LADO, LADO, 8, px);
    bp_adelanto_esperar(d);
    COMPROBAR(tiradas_de(d) <= 3 + 2 * IMAGENES, "se han leído %d imágenes para nada", (int)tiradas_de(d));
    COMPROBAR(d->adl_vivos == 0, "quedan %d bytes apartados", (int)d->adl_vivos);
    bp_close(d);
    pdf_liberar(&p);
}

/* Un JPEG CMYK (jpeg_cmyk.c, cmyk0_crudo): se coge el adelantado y no se tira ninguno. */
static void comprobar_cmyk(const char *cs) {
    static const char hex[] =
        "ffd8ffee000e41646f626500640000000000ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
        "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
        "00ffc40014100100000000000000000000000000000000ffc400160001010100000000000000000000000000000604ffda000e040100"
        "020003000400003f00986b44a38000001fffd9";
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    static char o[60000];
    uint8_t jpg[512];
    const size_t nj = de_hex(hex, jpg, sizeof(jpg));
    size_t n = 0;
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    n += (size_t)snprintf(o + n, sizeof(o) - n, "q 200 0 0 200 20 20 cm /I Do Q\n");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>", LADO, LADO);
    pdf_flujo(&p, o, n, "%s", "");
    pdf_flujo(&p, jpg, nj, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace %s"
              " /Filter /DCTDecode", W, H, cs); /* con las medidas del diccionario, mayores, merece adelantarse */
    pdf_flujo(&p, "", 0, "/N 3 /Alternate /DeviceRGB");  /* 6 y 7: perfiles vacíos; cuenta /N */
    pdf_flujo(&p, "", 0, "/N 4 /Alternate /DeviceCMYK");
    pdf_acabar(&p);
    for (int v = 0; v < 13; v++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, v ? 1 + v % 8 : 1, v ? otra : una);
        bp_adelanto_esperar(d);
        COMPROBAR(tiradas_de(d) == 0, "JPEG de cuatro con %s: se lee dos veces con %d hilos", cs, 1 + v % 8);
        COMPROBAR(v == 0 || memcmp(una, otra, sizeof(una)) == 0, "JPEG de cuatro con %s: distinto con %d hilos", cs, 1 + v % 8);
        bp_close(d);
    }
    comprobar_adelanto(&p, 3, 0, cs, 1, 0);
    pdf_liberar(&p);
}

/* Los n bytes de c en formato zlib, sin comprimir, y detrás 1 + 258 * veces ceros, comprimidos. */
static texto zlib_con_cola(const uint8_t *c, size_t n, int veces) {
    texto z = {0};
    const uint8_t cabecera[7] = {0x78, 0x01, 0, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)~n, (uint8_t)(~n >> 8)};
    anadir(&z, cabecera, sizeof(cabecera));
    anadir(&z, c, n);
    uint64_t bits = 0;
    int hay = 0;
#define PON(v, k) do { bits |= (uint64_t)(v) << hay; hay += (k); while (hay >= 8) { anadir(&z, &(uint8_t){(uint8_t)bits}, 1); bits >>= 8; hay -= 8; } } while (0)
    PON(3, 3);    /* el último bloque, con los códigos fijos */
    PON(0x0C, 8); /* un cero */
    for (int i = 0; i < veces; i++) PON(0xA3, 13); /* 258 bytes a distancia 1 */
    PON(0, 7);    /* el final */
    PON(0, 7);
#undef PON
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n + 1 + 258 * (size_t)veces; i++) {
        a = (a + (i < n ? c[i] : 0)) % 65521u;
        b = (b + a) % 65521u;
    }
    const uint8_t adler[4] = {(uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&z, adler, sizeof(adler));
    return z;
}

/* Un JPEG dentro de Flate, y de máscara el mismo: se adelantan los dos. Con un mega de ceros detrás, no, y sale lo mismo. */
static void comprobar_envuelto(void) {
    static const char hex[] = /* el de mascara_adelantada.c */
        "ffd8ffdb0043000101010101010101010101010101010101010101010101010101010101010101"
        "0101010101010101010101010101010101010101010101010101010101010101ffc40026"
        "000100000000000000000000000000000000100100000000000000000000000000000000"
        "ffc00011080008001003011100021100031100ffdd00040001ffda000c03010002000300003f0003ffd003ffd9";
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4], primera[LADO * LADO * 4];
    static char o[60000];
    uint8_t jpg[512];
    const size_t nj = de_hex(hex, jpg, sizeof(jpg));
    size_t n = 0;
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    n += (size_t)snprintf(o + n, sizeof(o) - n, "q 200 0 0 200 20 20 cm /I Do Q\n");
    for (int k = 0; k < 2; k++) {
        const texto z = k ? zlib_con_cola(jpg, nj, 4096) : zlib_sin_comprimir((const char *)jpg, nj);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>", LADO, LADO);
        pdf_flujo(&p, o, n, "%s", "");
        for (int m = 0; m < 2; m++) /* con las medidas del diccionario, mayores, merece adelantarse */
            pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /Device%s"
                      " /Filter [/FlateDecode /DCTDecode]", W, H, m ? "Gray" : "RGB /SMask 6 0 R");
        pdf_acabar(&p);
        for (int v = 0; v < 13; v++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO, LADO, v ? 1 + v % 8 : 1, v ? otra : una);
            bp_adelanto_esperar(d);
            COMPROBAR(k == 0 || cogidas_de(d) == 0, "JPEG dentro de Flate: se adelanta el que se infla mucho");
            COMPROBAR(k == 1 || tiradas_de(d) == 0, "JPEG dentro de Flate: se lee dos veces con %d hilos", 1 + v % 8);
            COMPROBAR(d->adl_vivos == 0, "JPEG dentro de Flate: quedan %d bytes apartados", (int)d->adl_vivos);
            COMPROBAR(v == 0 || memcmp(una, otra, sizeof(una)) == 0, "JPEG dentro de Flate, %d: distinto con %d hilos", k, 1 + v % 8);
            bp_close(d);
        }
        if (k == 0) comprobar_adelanto(&p, 3, 0, "JPEG dentro de Flate", 2, 0);
        if (k == 0) memcpy(primera, una, sizeof(una));
        else COMPROBAR(memcmp(primera, una, sizeof(una)) == 0, "JPEG dentro de Flate: con ceros detrás sale otra cosa");
        pdf_liberar(&p);
        free(z.b);
    }
    const uint8_t blanco[3] = {255, 255, 255};
    COMPROBAR(memcmp(primera + (LADO * 100 + 100) * 4, blanco, 3) != 0, "JPEG dentro de Flate: no sale la imagen");
}

/* Una página de muchas imágenes pequeñas: ninguna compensaría sola, y juntas sí. */
static void comprobar_pequenas(int cuantas) {
    enum { L = 64 };
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    static char o[60000], x[4000], px[L * L * 3];
    size_t n = 0, nx = 0;
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    for (int i = 0; i < cuantas; i++) {
        n += (size_t)snprintf(o + n, sizeof(o) - n, "q 26 0 0 26 %d %d cm /I%d Do Q\n", 6 + i % 10 * 29, 6 + i / 10 * 29, i);
        nx += (size_t)snprintf(x + nx, sizeof(x) - nx, " /I%d %d 0 R", i, 5 + i);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject <<%s >> >> >>", LADO, LADO, x);
    pdf_flujo(&p, o, n, "%s", "");
    for (int i = 0; i < cuantas; i++) {
        for (size_t k = 0; k < sizeof(px); k++) px[k] = (char)(((k + 1) * (2u * (unsigned)i + 1u) * 2654435769u) >> 23);
        const texto z = zlib_sin_comprimir(px, sizeof(px));
        pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB"
                  " /Filter /FlateDecode", L, L);
        free(z.b);
    }
    pdf_acabar(&p);
    for (int v = 0; v < 15; v++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1 + v % 8, v ? otra : una);
        bp_adelanto_esperar(d);
        COMPROBAR(d->adl_vivos == 0, "pequeñas: quedan %d bytes apartados", (int)d->adl_vivos);
        COMPROBAR(v == 0 || memcmp(una, otra, sizeof(una)) == 0, "pequeñas: distinto con %d hilos", 1 + v % 8);
        bp_close(d);
    }
    comprobar_adelanto(&p, 3, 0, "pequeñas", (uint64_t)cuantas, 0);
    if (cuantas <= 32) comprobar_pagadas(&p, 3, 4, cuantas); /* las que caben en la lista de la página */
    pdf_liberar(&p);
}

/* La imagen de dentro de un formulario, de otro que nombra este y de una máscara suave que se pone se adelanta con la página; la de una
 * máscara que no se pone, la de una capa y la de un formulario con los recursos de todo el documento, no. */
static void comprobar_dentro(void) {
    static const struct { const char *que, *pagina, *ultimo, *a, *b; uint64_t usadas; } casos[] = {
        {"formulario", "/XObject << /X 7 0 R >>", "/X Do", "/Resources << /XObject << /I 5 0 R >> >>", "", 1},
        {"formulario de un formulario", "/XObject << /X 7 0 R >>", "/X Do", "/Resources << /XObject << /X 7 0 R /I 8 0 R >> >>",
         "/Resources << /XObject << /I 5 0 R >> >>", 1},
        {"máscara suave", "/ExtGState << /M 6 0 R >>", "/M gs 0.5 g 20 20 200 200 re f", "/Resources << /XObject << /I 5 0 R >> >>", "", 1},
        {"máscara suave de un formulario", "/XObject << /X 8 0 R >>", "/X Do", "/Resources << /XObject << /I 5 0 R >> >>",
         "/Resources << /ExtGState << /M 6 0 R >> >>", 1},
        {"máscara suave que no se pone", "/ExtGState << /M 6 0 R >>", "0.5 g 20 20 200 200 re f", "/Resources << /XObject << /I 5 0 R >> >>", "", 0},
        {"capa", "/XObject << /X 7 0 R >>", "/X Do", "/OC << /Type /OCG /Name (c) >> /Resources << /XObject << /I 5 0 R >> >>", "", 0},
        {"muchos nombres", "/XObject << /X 7 0 R >>", "/X Do", "/Resources << /XObject << /A 5 0 R /B 5 0 R /C 5 0 R /D 5 0 R /E 5 0 R /F 5 0 R"
         " /G 5 0 R /H 5 0 R /I 5 0 R >> >>", "", 0},
    };
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    static char o[60000], px[W * H * 3];
    size_t n = 0;
    for (size_t i = 0; i < sizeof(px); i++) px[i] = (char)((i * 2654435769u) >> 21);
    for (int i = 0; i < 1200; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "%d.%d 0 0 rg %d %d 9 7 re f\n", i % 2, i % 9, i * 7 % 290, i * 13 % 290);
    for (size_t k = 0; k < sizeof(casos) / sizeof(casos[0]); k++) {
        const char *const que = casos[k].que;
        const size_t todo = n + (size_t)snprintf(o + n, sizeof(o) - n, "%s\n", casos[k].ultimo);
        static const char f[] = "/M gs q 250 0 0 250 20 20 cm /I Do Q";
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << %s >> >>", LADO, LADO, casos[k].pagina);
        pdf_flujo(&p, o, todo, "%s", "");
        const texto z = zlib_sin_comprimir(px, sizeof(px));
        pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB"
                  " /Filter /FlateDecode", W, H);
        free(z.b);
        pdf_objeto(&p, "%s", "<< /Type /ExtGState /SMask << /S /Luminosity /G 7 0 R >> >>");
        for (int i = 0; i < 2; i++)
            pdf_flujo(&p, f, sizeof(f) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency /CS /DeviceRGB >> %s",
                      LADO, LADO, i ? casos[k].b : casos[k].a);
        pdf_acabar(&p);
        for (int v = 0; v < 9; v++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO, LADO, 1 + v % 8, v ? otra : una);
            bp_adelanto_esperar(d);
            COMPROBAR(d->adl_vivos == 0, "%s: quedan %d bytes apartados", que, (int)d->adl_vivos);
            COMPROBAR(v == 0 || memcmp(una, otra, sizeof(una)) == 0, "%s: distinto con %d hilos", que, 1 + v % 8);
            bp_close(d);
        }
        comprobar_adelanto(&p, 3, 5, que, casos[k].usadas, 0);
        pdf_liberar(&p);
    }
}

static uint8_t sola[PAGINAS][LADO * LADO * 4];
typedef struct { bp_doc *doc; int desde, mal; } quien;

static void *varias(void *arg) {
    quien *q = (quien *)arg;
    uint8_t *px = (uint8_t *)malloc(LADO * LADO * 4);
    if (!px) exit(2);
    for (int v = 0; v < 2 * PAGINAS; v++) {
        const int i = (q->desde + v) % PAGINAS;
        dibujar(q->doc, i, LADO, LADO, 4, px);
        q->mal += memcmp(px, sola[i], LADO * LADO * 4) != 0;
    }
    free(px);
    return NULL;
}

int main(void) {
    static uint8_t otra[LADO * LADO * 4];
    pdf p = {0};
    crear(&p);
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *doc = pdf_abrir(&p);
        dibujar(doc, i, LADO, LADO, 1, sola[i]);
        COMPROBAR(cogidas_de(doc) == 0, "con un hilo también se adelanta");
        bp_close(doc);
    }
    COMPROBAR(memcmp(sola[0], sola[1], sizeof(sola[0])) != 0 && memcmp(sola[1], sola[2], sizeof(sola[0])) != 0, "páginas iguales");
    for (int vuelta = 0; vuelta < 12; vuelta++) {
        for (int i = 0; i < PAGINAS; i++) {
            bp_doc *doc = pdf_abrir(&p);
            dibujar(doc, i, LADO, LADO, 2 + vuelta % 7, otra);
            bp_close(doc); /* quizá con alguna a medias */
            COMPROBAR(memcmp(otra, sola[i], sizeof(otra)) == 0, "página %d, %d hilos: distinta", i, 2 + vuelta % 7);
        }
    }
    static const uint64_t usadas[PAGINAS] = {5, 5, 4, 5}, tiradas[PAGINAS] = {1, 0, 0, 1}; /* en la tercera, /E y las tres del formulario; la
                                                                                          máscara de /D da más de lo que dice */
    for (int i = 0; i < PAGINAS; i++) comprobar_adelanto(&p, 7 + IMAGENES + 2 * i, 0, "página de varias", usadas[i], tiradas[i]);
    comprobar_saltadas(&p);
    comprobar_pagina(&p);
    bp_doc *doc = pdf_abrir(&p);
    quien q[4];
    pthread_t t[4];
    for (int i = 0; i < 4; i++) {
        q[i] = (quien){doc, i, 0};
        if (pthread_create(&t[i], NULL, varias, &q[i]) != 0) exit(2);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(t[i], NULL);
        COMPROBAR(q[i].mal == 0, "varios hilos con el mismo documento: %d páginas distintas", q[i].mal);
    }
    bp_close(doc);
    pdf_liberar(&p);
    comprobar_trampas();
    comprobar_tiradas();
    static const char *const espacios[] = {"/DeviceCMYK", "/DeviceRGB", "/DeviceGray", "[/ICCBased 6 0 R]", "[/ICCBased 7 0 R]"};
    for (int i = 0; i < 5; i++) comprobar_cmyk(espacios[i]);
    comprobar_envuelto();
    comprobar_pequenas(80);
    comprobar_pequenas(30);
    comprobar_dentro();
    return resultado("imagen_adelantada");
}
