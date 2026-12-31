/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la imagen opaca que va directa a los bytes de la página (Kripta Studios; bp_imagen_directa, kripta_imagen_filas.inc, y
 * bp_ld_franja_imagen, kripta_lienzo_franjas.inc).
 *
 * 1. La cuenta en dos ejes, fila a fila, contra la de siempre: con el umbral de repesca de verdad no cambia ningún byte, tampoco con
 *    muestras al azar ni con empates a medio nivel; con el umbral bajado hasta la cota escrita (BP_DIRECTA_COTA), tampoco: la cota se
 *    cumple; y sin repesca, que es saltarse la cota a propósito, sí cambian. Donde no hay vectores no se hace la de dos ejes, y la fila
 *    sale de la cuenta de siempre.
 * 2. Páginas con imágenes: con 1 hilo no hay lista y se pinta por el camino de siempre; con 2, 4, 8 y 12, y en ventanas, sale lo mismo.
 *    Se cuenta en cuántas franjas ha ido la imagen directa: alguna donde tiene que ir, ninguna donde no puede (máscara suave, clave de
 *    color, plantilla, datos cortados, opacidad, otro modo de fusión, recorte, giro, algo encima). También con la imagen dentro de un
 *    formulario que es un grupo de transparencia: entra si el grupo no tiene efecto, y no si lleva opacidad, un recorte que
 *    corte la imagen o algo encima. */
#include "kripta_profile.h"
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"
#include "prueba.h"

/* La de la biblioteca es la de este fichero: se cuenta aquí cuántas franjas van directas. */
#define bp_imagen_plan_directa bp_imagen_plan_directa_de_verdad
#include "flujos/bp_stream.c"
#undef bp_imagen_plan_directa

static int directas;
bool bp_imagen_plan_directa(const bp_imagen_plan *p, uint8_t *bytes, int ancho, int y0, int y1, const uint8_t *fondo, float *mem, float *aparte,
                            void (*convertir)(const float *rgba, uint8_t *bytes, size_t npx), int dx, int dy, const bp_recorte *rec) {
    const bool si = bp_imagen_plan_directa_de_verdad(p, bytes, ancho, y0, y1, fondo, mem, aparte, convertir, dx, dy, rec);
    if (si) __atomic_add_fetch(&directas, 1, __ATOMIC_RELAXED);
    return si;
}

/* ---------------------------------------------------------------- 1. la cuenta */

static uint32_t semilla = 20261226u;
static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}

static void canal_a_canal(const float *rgba, uint8_t *b, size_t npx) {
    for (size_t i = 0; i < 4u * npx; i++) b[i] = bp_canal8(rgba[i]);
}

enum { MUESTRAS = 700, PIXELES = 1024, FILAS = 400 };

/* Una fila de muestras RGBA opacas. tipo 0: al azar en [0, 1]; 1: niveles de 8 bits; 2: niveles vecinos, de los que salen empates al
 * mezclarlos por mitades y cuartos; 3: blanco y negro; 4: justo a medio nivel, más o menos un pelo. */
static void muestras(int tipo, float *f) {
    for (int i = 0; i < MUESTRAS; i++) {
        for (int c = 0; c < 3; c++) {
            float v;
            switch (tipo) {
            case 0: v = (float)(azar() >> 8) * (1.0f / 16777215.0f); break;
            case 1: v = (float)(azar() & 255u) * (1.0f / 255.0f); break;
            case 2: v = (float)(120u + (azar() & 7u)) * (1.0f / 255.0f); break;
            case 3: v = (azar() & 1u) ? 1.0f : 0.0f; break;
            default: v = (127.5f + (float)((int)(azar() % 41u) - 20) * 0.00001f) * (1.0f / 255.0f); break;
            }
            f[4 * i + c] = v;
        }
        f[4 * i + 3] = 1.0f;
    }
}

static void la_cuenta(void) {
    static float arriba[4 * MUESTRAS], abajo[4 * MUESTRAS], h0[4 * PIXELES], h1[4 * PIXELES], sale[4 * PIXELES], tx[PIXELES];
    static int32_t cols[2 * PIXELES];
    static uint8_t ref[4 * PIXELES], mano[4 * PIXELES], got[4 * PIXELES];
    long distintos[3] = {0, 0, 0}, empates_sin = 0, revisados = 0, repetidos = 0, canales = 0;
    for (int tipo = 0; tipo < 5; tipo++) {
        for (int f = 0; f < FILAS; f++) {
            /* de 1,22 a 9 veces de ampliación, y a veces por dos y por cuatro justos, que es donde salen los empates */
            const double paso = f % 5 == 0 ? 0.5 : f % 5 == 1 ? 0.25 : 0.11 + 0.71 * (double)(azar() >> 8) / 16777215.0;
            const double desde = f % 5 < 2 ? 0.0 : (double)(azar() & 1023u) / 1024.0;
            for (int i = 0; i < PIXELES; i++) {
                const double fx = ((double)i + 0.5 + desde) * paso - 0.5;
                const int64_t x0 = (int64_t)floor(fx);
                cols[2 * i] = (int32_t)(x0 < 0 ? 0 : x0 >= MUESTRAS ? MUESTRAS - 1 : x0);
                cols[2 * i + 1] = (int32_t)(x0 + 1 < 0 ? 0 : x0 + 1 >= MUESTRAS ? MUESTRAS - 1 : x0 + 1);
                tx[i] = (float)(fx - (double)x0);
            }
            const float ty = f % 5 == 0 ? (f % 2 ? 0.25f : 0.75f) : f % 5 == 1 ? 0.125f * (float)(1 + 2 * (f % 4)) : (float)(azar() >> 8) * (1.0f / 16777216.0f);
            muestras(tipo, arriba);
            muestras(tipo, abajo);
            const bp_filas_tarea t = {.bucle = f % 3 == 0 ? BP_BUCLE_TABLA : BP_BUCLE_NORMAL, .cols = cols, .tx = tx, .a = 0, .b = PIXELES};
            unsigned cuenta[2] = {0, 0};
            const float *const debajo = f % 7 == 3 ? arriba : abajo; /* en el borde de la imagen las dos filas son la misma */
            bp_directa_fila(&t, arriba, debajo, NULL, NULL, ty, PIXELES, BP_DIRECTA_UMBRAL, sale, canal_a_canal, ref, cuenta);
            COMPROBAR(cuenta[0] == 0, "sin filas estiradas ha ido por bloques");
            /* la de siempre, escrita aparte: bp_bilineal4 y bp_canal8, con alfa 1 */
            for (int i = 0; i < PIXELES; i++) {
                bp_v4f p00, p10, p01, p11;
                memcpy(&p00, arriba + 4 * cols[2 * i], sizeof(p00));
                memcpy(&p10, arriba + 4 * cols[2 * i + 1], sizeof(p10));
                memcpy(&p01, debajo + 4 * cols[2 * i], sizeof(p01));
                memcpy(&p11, debajo + 4 * cols[2 * i + 1], sizeof(p11));
                const bp_v4f r = bp_bilineal4(p00, p10, p01, p11, tx[i], ty, t.bucle);
                for (int c = 0; c < 3; c++) mano[4 * i + c] = bp_canal8(r[c]);
                mano[4 * i + 3] = 255;
            }
            COMPROBAR(memcmp(ref, mano, sizeof(ref)) == 0, "tipo %d, fila %d: la cuenta de siempre no es la de bp_bilineal4", tipo, f);
            if (!BP_DIRECTA_VECTOR) continue;
            bp_directa_estirar(&t, arriba, PIXELES, h0);
            if (debajo != arriba) bp_directa_estirar(&t, abajo, PIXELES, h1);
            static const float umbrales[3] = {BP_DIRECTA_UMBRAL, BP_DIRECTA_COTA, -1.0f};
            for (int u = 0; u < 3; u++) {
                cuenta[0] = cuenta[1] = 0;
                memset(got, 0x5a, sizeof(got));
                bp_directa_fila(&t, arriba, debajo, h0, debajo != arriba ? h1 : h0, ty, PIXELES, umbrales[u], sale, canal_a_canal, got, cuenta);
                long d = 0;
                for (size_t k = 0; k < sizeof(got); k++) d += got[k] != ref[k];
                distintos[u] += d;
                if (u == 0) {
                    revisados += cuenta[0];
                    repetidos += cuenta[1];
                    canales += 4 * PIXELES;
                }
                if (u == 2 && (tipo == 2 || tipo == 4)) empates_sin += d;
                COMPROBAR(u != 2 || cuenta[1] == 0, "sin repesca se han repetido %u píxeles", cuenta[1]);
            }
        }
    }
    if (!BP_DIRECTA_VECTOR) {
        printf("imagen_directa: sin vectores aquí; la cuenta en dos ejes no se usa\n");
        return;
    }
    COMPROBAR(revisados == canales / 4, "han ido por bloques %ld píxeles de %ld", revisados, canales / 4);
    COMPROBAR(distintos[0] == 0, "con el umbral de 1/1024, %ld bytes distintos de %ld", distintos[0], canales);
    COMPROBAR(distintos[1] == 0, "con el umbral en la cota de 0,0003, %ld bytes distintos: la cota no se cumple", distintos[1]);
    COMPROBAR(empates_sin > 0, "sin repesca no cambia ningún byte con empates: la prueba no ve lo que tiene que ver");
    printf("imagen_directa: %ld canales; repetido el %.2f %% de los píxeles; sin repesca cambian %ld bytes (%ld con empates)\n", canales,
           100.0 * (double)repetidos / (double)revisados, distintos[2], empates_sin);
}

/* ---------------------------------------------------------------- 2. páginas */

enum { GW = 97, GH = 61, CW = 53, CH = 47, EW = 100, EH = 100 };

typedef struct caso {
    const char *nombre, *dibujo;
    int directa; /* 1: con varios hilos alguna franja va directa; 2: alguna a 1000 px (más pequeño, el formulario va por su textura y no por la
                  * lista); 3: ninguna a 1000 px, donde sin mirar el recorte del grupo sí iría; 0: ninguna; -1: no se mira */
    int funde;   /* la página nombra un modo de fusión: se pinta sobre transparente y el papel va debajo al final */
} caso;

/* Donde no se sabe repetir la cuenta del bilineal (BP_SUMA4_ORDEN == 0 en src/sistema/kripta_x86.h: clang en x86-64), bp_imagen_filas no guarda la
 * imagen ampliada y la pinta quien la pintaba: no hay plan, ninguna franja puede ir directa y el dibujo es el de siempre. */
#define HAY_PLAN (BP_SUMA4_ORDEN != 0)

#define PAGINA "0 0 300 300 re f "
#define TODA(x) "q 300 0 0 300 0 0 cm /" x " Do Q "
#define DENTRO(x) "q 240 0 0 200 30 50 cm /" x " Do Q "

static void objeto_imagen(pdf *p, const char *dic, int w, int h, int n, int tipo, size_t largo) {
    const size_t total = (size_t)w * (size_t)h * (size_t)n;
    uint8_t *b = (uint8_t *)malloc(total);
    if (!b) exit(2);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            for (int c = 0; c < n; c++) {
                int v = (x * (3 + c) + y * (5 - c) + ((x * y) % 11) * 7 + c * 40) % 256;
                if (tipo == 1) v = 120 + ((x + 2 * y + c) % 8);         /* niveles vecinos: empates al ampliar por dos y por cuatro */
                if (tipo == 2) v = (x + y) % 4;                         /* índices de una paleta de cuatro */
                if (tipo == 3) v = ((x / 3 + y / 2) % 2) ? 0xAA : 0x33; /* bits de una plantilla */
                b[((size_t)y * (size_t)w + (size_t)x) * (size_t)n + (size_t)c] = (uint8_t)v;
            }
        }
    }
    pdf_flujo(p, b, largo ? largo : total, "%s", dic);
    free(b);
}

static void paginas(void) {
    static const caso casos[] = {
        {"gris, la página entera", TODA("G"), 1, 0},
        {"RGB, la página entera", TODA("C"), 1, 0},
        {"gris con márgenes", DENTRO("G"), 1, 0},
        {"RGB con márgenes sobre un fondo de color", "0.9 0.8 0.7 rg " PAGINA DENTRO("C"), 1, 0},
        {"gris de niveles vecinos, la página entera", TODA("E"), 1, 0},
        {"gris de niveles vecinos, con márgenes", "q 250 0 0 250 25 25 cm /E Do Q ", 1, 0},
        {"paleta de cuatro colores", TODA("P"), -1, 0},
        {"dos imágenes, una encima de otra", TODA("G") DENTRO("C"), -1, 0},
        {"un rectángulo estrecho debajo", "1 0 0 rg 10 10 50 280 re f " DENTRO("G"), -1, 0},
        {"la página entera y cosas debajo", "1 0 0 rg 10 10 50 280 re f 0 0.5 1 rg 100 40 120 200 re f " TODA("C"), 1, 0},
        {"un rectángulo encima", TODA("G") "0 0.5 0 rg 20 0 260 300 re f ", 0, 0},
        {"un trazo encima, de arriba abajo", TODA("G") "1 0 0 RG 3 w 150 0 m 151 300 l S ", 0, 0},
        {"con máscara suave", TODA("M"), 0, 0},
        {"con clave de color", TODA("K"), 0, 0},
        {"plantilla de un bit", "0.2 0.3 0.8 rg " TODA("S"), 0, 0},
        {"con los datos cortados", TODA("T"), 0, 0},
        {"con opacidad", "/A gs " TODA("G"), 0, 0},
        {"con otro modo de fusión", "0.9 0.9 0.5 rg " PAGINA "/X gs " TODA("G"), 0, 1},
        {"gris, la página entera, con papel debajo", TODA("G"), 1, 1},
        {"RGB con márgenes, con papel debajo", DENTRO("C"), 1, 1},
        {"gris con márgenes y un rectángulo de otro modo debajo, con papel", "0.9 0.9 0.5 rg /X gs 20 20 100 260 re f /Y gs " DENTRO("G"), -1, 1},
        {"con un recorte que la corta", "q 40 40 200 200 re W n " TODA("G") "Q ", 0, 0},
        {"dentro de un grupo del tamaño de la página", "/F Do ", 1, 0},
        {"dentro de un grupo, con márgenes", "/H Do ", 2, 0},
        /* a 1000 px la caja queda a un sexto de píxel del centro de la última columna de la imagen: el recorte la deja a menos de 1 */
        {"dentro de un grupo movido, con la caja cortando la última columna", "q 1 0 0 1 20 10 cm /H Do Q ", 3, 0},
        {"dentro de un grupo que va dentro de otro", "/N Do ", 1, 0},
        {"dentro de un formulario que no es grupo", "/L Do ", -1, 0},
        {"dentro de un grupo, con papel debajo", "/F Do ", 1, 1},
        {"dentro de un grupo, sobre un fondo de color", "0.9 0.8 0.7 rg " PAGINA "/H Do ", 2, 0},
        {"dentro de un grupo, con cosas debajo en la página", "1 0 0 rg 10 10 50 280 re f /F Do ", 1, 0},
        {"dentro de un grupo, con algo debajo en el grupo", "/J Do ", 1, 0},
        {"dentro de un grupo con márgenes y la caja a medio píxel", "/V Do ", 2, 0},
        {"dentro de un grupo más pequeño que la imagen", "/W Do ", 0, 0},
        {"dentro de un grupo con opacidad", "/A gs /F Do ", 0, 0},
        {"dentro de un grupo con otro modo de fusión", "0.9 0.9 0.5 rg " PAGINA "/X gs /F Do ", 0, 1},
        {"dentro de un grupo con un recorte que lo corta", "q 40 40 200 200 re W n /F Do Q ", 0, 0},
        {"dentro de un grupo, con un rectángulo encima", "/F Do 0 0.5 0 rg 20 0 260 300 re f ", 0, 0},
        {"dentro de un grupo, con un rectángulo encima en el grupo", "/U Do ", 0, 0},
        {"girada un cuarto de vuelta", "q 0 300 -300 0 300 0 cm /G Do Q ", 0, 0},
        {"reducida a menos de dos tercios", "0.8 g 0 0 300 300 re f q 15 0 0 10 100 100 cm /G Do Q ", 0, 0},
        {"reducida solo un poco", "0.8 g 0 0 300 300 re f q 30 0 0 20 100 100 cm /G Do Q ", -1, 0},
    };
    static const int lados[] = {600, 900, 1000}, hilos[] = {2, 4, 8, 12};
    static uint8_t ref[1000 * 1000 * 4], buf[1000 * 1000 * 4];
    for (int k = 0; k < (int)(sizeof(casos) / sizeof(*casos)); k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R /Resources << /XObject << /G 5 0 R /C 6 0 R"
                       " /E 7 0 R /P 8 0 R /M 9 0 R /K 11 0 R /S 12 0 R /T 13 0 R /F 14 0 R /H 15 0 R /N 16 0 R /L 17 0 R /J 18 0 R /U 19 0 R /V 20 0 R"
                       " /W 21 0 R >>"
                       " /ExtGState << /A << /ca 0.5 >> %s >> >> >>", casos[k].funde ? "/X << /BM /Multiply >> /Y << /BM /Normal >>" : "");
        pdf_contenido(&p, casos[k].dibujo);
        char dic[400];
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 0, 0); /* 5 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB", CW, CH);
        objeto_imagen(&p, dic, CW, CH, 3, 0, 0); /* 6 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", EW, EH);
        objeto_imagen(&p, dic, EW, EH, 1, 1, 0); /* 7 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8"
                                   " /ColorSpace [/Indexed /DeviceRGB 3 <102030 F0E0D0 20C040 4040F0>]", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 2, 0); /* 8 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray /SMask 10 0 R", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 0, 0); /* 9 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 0, 0); /* 10: la máscara */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray /Mask [10 60]", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 0, 0); /* 11 */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 1 /ImageMask true", 96, GH);
        objeto_imagen(&p, dic, 12, GH, 1, 3, 0); /* 12: 96 bits por fila */
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", GW, GH);
        objeto_imagen(&p, dic, GW, GH, 1, 0, (size_t)GW * 23u + 31u); /* 13: faltan filas */
        /* 14 a 21: formularios con la imagen dentro; todos menos el 17, grupos de transparencia */
        static const char *const formas[8][3] = {
            {"/BBox [0 0 300 300] /Group << /S /Transparency >>", "/XObject << /G 5 0 R >>", TODA("G")},
            {"/BBox [30 50 270 250] /Group << /S /Transparency >>", "/XObject << /C 6 0 R >>", DENTRO("C")},
            {"/BBox [0 0 300 300] /Group << /S /Transparency >>", "/XObject << /F 14 0 R >>", "/F Do "},
            {"/BBox [0 0 300 300]", "/XObject << /G 5 0 R >>", TODA("G")},
            {"/BBox [0 0 300 300] /Group << /S /Transparency >>", "/XObject << /G 5 0 R >>", "0 0.6 0.9 rg 40 30 200 250 re f " TODA("G")},
            {"/BBox [0 0 300 300] /Group << /S /Transparency >>", "/XObject << /G 5 0 R >>", TODA("G") "0.8 0.1 0.1 rg 20 0 260 300 re f "},
            {"/BBox [30.2 50.3 270.4 250.6] /Group << /S /Transparency >>", "/XObject << /C 6 0 R >>", "q 240.2 0 0 200.3 30.2 50.3 cm /C Do Q "},
            {"/BBox [30 50 270 250] /Group << /S /Transparency >>", "/XObject << /G 5 0 R >>", TODA("G")},
        };
        for (int f = 0; f < 8; f++) {
            snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Form %s /Resources << %s >>", formas[f][0], formas[f][1]);
            pdf_flujo(&p, formas[f][2], strlen(formas[f][2]), "%s", dic);
        }
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        for (int l = 0; l < 3; l++) {
            const int lado = lados[l], alto = lado / 5;
            const size_t bytes = (size_t)lado * (size_t)lado * 4u;
            directas = 0;
            dibujar(d, 0, lado, lado, 1, ref);
            COMPROBAR(directas == 0, "%s a %d: con un hilo van %d franjas directas", casos[k].nombre, lado, directas);
            int tinta = 0;
            for (size_t j = 0; j < bytes; j += 4 * 101) tinta += ref[j] < 250 || ref[j + 1] < 250 || ref[j + 2] < 250;
            COMPROBAR(tinta > 50, "%s a %d: la página sale en blanco", casos[k].nombre, lado);
            for (int h = 0; h < 4; h++) {
                directas = 0;
                dibujar(d, 0, lado, lado, hilos[h], buf);
                COMPROBAR(memcmp(ref, buf, bytes) == 0, "%s a %d: distinta con %d hilos", casos[k].nombre, lado, hilos[h]);
                if (!HAY_PLAN) {
                    COMPROBAR(directas == 0, "%s a %d con %d hilos: sin plan van %d franjas directas", casos[k].nombre, lado, hilos[h], directas);
                } else if (casos[k].directa == 1 || (casos[k].directa == 2 && lado == 1000)) {
                    COMPROBAR(directas > 0, "%s a %d con %d hilos: ninguna franja va directa", casos[k].nombre, lado, hilos[h]);
                }
                if (casos[k].directa == 0 || (casos[k].directa == 3 && lado == 1000)) COMPROBAR(directas == 0, "%s a %d con %d hilos: %d franjas van directas", casos[k].nombre, lado, hilos[h], directas);
                for (int y = 0; y < lado; y += alto) {
                    bp_render_opts o = {0};
                    o.num_threads = hilos[h];
                    o.use_viewport = 1;
                    o.vx1 = 1.0;
                    o.vy0 = (double)y / lado;
                    o.vy1 = (double)(y + alto) / lado;
                    COMPROBAR(bp_render_page(d, 0, lado, alto, &o, buf) == 0 && memcmp(buf, ref + (size_t)y * (size_t)lado * 4u, (size_t)alto * (size_t)lado * 4u) == 0,
                              "%s a %d con %d hilos, ventana desde %d", casos[k].nombre, lado, hilos[h], y);
                }
            }
        }
        bp_close(d);
        pdf_liberar(&p);
    }
}

int main(void) {
    la_cuenta();
    paginas();
    return resultado("imagen_directa");
}
