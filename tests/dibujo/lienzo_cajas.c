/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las cajas del lienzo diferido (src/dibujo/kripta_lienzo_franjas.inc, Kripta Studios).
 *  1. Un marco de cuatro rectas: en una franja de en medio solo están sus dos lados, no la página entera; arriba, la recta de arriba.
 *     Con una raya más ancha o en diagonal, su caja la contiene.
 *  2. Dos letras separadas por dos píxeles van cada una en su caja y directas a la salida; dos que se pisan, en una sola y por la tesela.
 *  3. Un triángulo con la punta en la página y lo demás a miles o millones de píxeles no pinta fuera de su caja.
 *  4. Un relleno con recorte que se sale de él por un lado no toca lo que hay allí, aunque vaya directo.
 *  5. Las letras de un formulario opaco y Normal van directas como las de la página, menos las que corta su borde; con otro alfa, otro
 *     modo, máscara, recorte o algo ya pintado, el formulario es una sola caja.
 *  6. Páginas al azar con marcos y rayas, letras juntas, pisadas y con recorte, opacas o no, también dentro de formularios: con 2, 4 y 8
 *     hilos, los bytes de 1. */
#include "prueba.h"
#include "contenido/bp_render.c"

enum { LADO = 1000, PAGINAS = 150, FORMULARIOS = 24 };
static uint32_t semilla = 20261226;
static double en(double a, double b) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return a + (b - a) * (double)semilla / 4294967296.0;
}

static bp_bg1_item raya(double x0, double y0, double x1, double y1, double medio) {
    bp_bg1_item it;
    memset(&it, 0, sizeof(it));
    it.tipo = BP_BG1_TRAZO;
    it.u.trazo.t.p0 = (bp_pt){x0, y0};
    it.u.trazo.t.p1 = (bp_pt){x1, y1};
    it.u.trazo.t.half_w = medio;
    return it;
}

static void probar_marco(void) {
    bp_surface s = {LADO, LADO, NULL, false, NULL, 0.0f};
    bp_bg1_item v[4] = {raya(20, 20, 880, 20, 1.5), raya(880, 20, 880, 880, 1.5), raya(880, 880, 20, 880, 1.5), raya(20, 880, 20, 20, 1.5)};
    v[0].x1 = v[0].y1 = LADO; /* la primera lleva la caja de la serie; las demás, ninguna fila */
    bp_trama serie = {.desde = 0, .hasta = 4, .y0 = 0, .y1 = LADO};
    bp_bg1_lienzo ld;
    memset(&ld, 0, sizeof(ld));
    ld.surf = &s;
    ld.it = v;
    ld.n = 4;
    ld.tramas = &serie;
    bp_ld_tramos t = {0, {{0}}};
    int f[2] = {464, 448};
    COMPROBAR(bp_ld_tramos_de(&ld, 0, NULL, 448, 464, 0, LADO, &t, f) && t.n == 2, "en medio del marco, %d tramos", t.n);
    int ancho = 0;
    for (int i = 0; i < t.n; i++) ancho += t.t[i][1] - t.t[i][0];
    COMPROBAR(ancho <= 24 && t.t[0][0] <= 18 && t.t[0][1] >= 22 && t.t[1][0] <= 878 && t.t[1][1] >= 882, "en medio del marco, %d columnas", ancho);
    bp_ld_caja c[BP_LD_CAJAS];
    COMPROBAR(bp_ld_cajas(&ld, 0, LADO, 448, 464, c) == 2, "en medio del marco no hay dos cajas");
    COMPROBAR(bp_ld_cajas(&ld, 0, LADO, 16, 32, c) == 1 && c[0].c[0] <= 18 && c[0].c[2] >= 882, "arriba del marco no hay una caja de lado a lado");
    COMPROBAR(bp_ld_cajas(&ld, 0, LADO, 896, 912, c) == 0, "debajo del marco hay algo");
    int k[4];
    const bp_v4_trazo d = raya(100, 100, 300, 200, 20).u.trazo.t;
    bp_ld_trazo_caja(&d, LADO, LADO, k);
    COMPROBAR(k[0] <= 71 && k[1] <= 71 && k[2] >= 329 && k[3] >= 229 && k[0] > 60 && k[2] < 340, "caja de la diagonal: %d %d %d %d", k[0], k[1], k[2], k[3]);
}

static bool letra(bp_bg1_item *it, double x0, double x1) {
    bp_path p;
    bp_path_init(&p);
    bp_path_move(&p, x0, 100);
    bp_path_line(&p, x1, 100);
    bp_path_line(&p, 0.5 * (x0 + x1), 130);
    bp_path_close(&p);
    memset(it, 0, sizeof(*it));
    it->tipo = BP_LD_RELLENO;
    bool nada = false;
    it->u.relleno = bp_ld_relleno_preparar(&p, bp_mat_identity(), false, 0, 0, 0, 1, BP_BM_NORMAL, LADO, LADO, 8, &it->x0, &it->x1, &nada, NULL);
    if (it->u.relleno) bp_ld_relleno_aristas(it->u.relleno, &it->y0, &it->y1);
    bp_path_free(&p);
    return it->u.relleno != NULL;
}

static void probar_letras(void) {
    bp_surface s = {LADO, LADO, NULL, false, NULL, 0.0f};
    for (int pisan = 0; pisan < 2; pisan++) {
        bp_bg1_item v[2];
        if (!(letra(&v[0], 50.3, 70.2) && letra(&v[1], pisan ? 69.0 : 72.2, 95.0))) {
            COMPROBAR(false, "sin memoria");
            return;
        }
        bp_bg1_lienzo ld;
        memset(&ld, 0, sizeof(ld));
        ld.surf = &s;
        ld.it = v;
        ld.n = 2;
        bp_ld_caja c[BP_LD_CAJAS];
        const int n = bp_ld_cajas(&ld, 0, LADO, 96, 112, c);
        COMPROBAR(v[0].x0 <= 50 && v[0].x1 >= 71 && v[1].x1 >= 95, "columnas %d a %d y %d a %d", v[0].x0, v[0].x1, v[1].x0, v[1].x1);
        COMPROBAR(pisan ? n == 1 && !c[0].solo : n == 2 && c[0].solo == &v[0] && c[1].solo == &v[1], "%s: %d cajas", pisan ? "pisadas" : "sueltas", n);
        for (int i = 0; i < 2; i++) bp_ld_relleno_liberar(v[i].u.relleno);
    }
}

static void probar_lejos(void) {
    static float px[LADO * LADO * 4];
    bp_surface s = {LADO, LADO, px, false, NULL, 0.0f};
    int fuera = 0, dentro = 0;
    double peor = 0.0;
    for (int i = 0; i < 60000; i++) {
        /* la punta, abajo y justo pasado el centro de una subfila: ahí el corte cae a su lado */
        const double lejos = pow(10.0, en(3.5, 8.2)) * (i & 1 ? -1.0 : 1.0), x = floor(en(300, 700)), y = floor(en(515, 985)) + 0.375 + en(3e-5, 3.3e-5);
        bp_path p;
        bp_path_init(&p);
        bp_path_move(&p, x, y);
        bp_path_line(&p, x + lejos * en(0.5, 1), en(0.01, 3));
        bp_path_line(&p, x + lejos * 0.7, y - 1.3);
        bp_path_close(&p);
        int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
        bool nada = false;
        bp_ld_relleno *r = bp_ld_relleno_preparar(&p, bp_mat_identity(), false, 1, 1, 1, 1, BP_BM_NORMAL, LADO, LADO, 8, &x0, &x1, &nada, NULL);
        bp_path_free(&p);
        if (!r) continue;
        bp_ld_relleno_aristas(r, &y0, &y1);
        y0 = y0 > (int)y - 1 ? y0 : (int)y - 1; /* solo junto a la punta */
        bp_ld_relleno_filas(r, &s, NULL, y0, y1);
        for (int k = y0; k < y1; k++) {
            float *f = px + (size_t)k * LADO * 4;
            for (int j = 0; j < LADO; j++) {
                if (f[4 * j + 3] <= 0.0f) continue;
                dentro++;
                if (j >= x0 && j < x1) continue;
                fuera++;
                peor = fmax(peor, fabs(lejos));
            }
            memset(f, 0, LADO * 4 * sizeof(*f));
        }
        bp_ld_relleno_liberar(r);
    }
    COMPROBAR(fuera == 0 && dentro > 0, "vértices lejanos: %d píxeles fuera de su caja, de %d (hasta x = %g)", fuera, dentro, peor);
}

/* Cuatro triángulos alrededor de un recorte y, dentro, un relleno que llega a todos. El trazo cierra el lote de rellenos: van sueltos. */
static void probar_vecinos(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int i = 0; i < 24; i++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 2);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", LADO, LADO);
        static char c[1 << 16];
        char *s = c + sprintf(c, "0 g 330 480 m 392 490 l 340 540 l h f 610 480 m 670 490 l 640 540 l h f 470 330 m 530 340 l 500 393 l h f "
                                 "470 610 m 530 620 l 500 670 l h f\nq %.2f %.2f 200.3 200.6 re W n 0 0 1 RG 2 w 410 410 m 590 412 l S 1 0 0 rg ",
                              400.0 + en(0, 1), 400.0 + en(0, 1));
        const int n = i % 3 ? 5 + (int)en(0, 20) : 700; /* uno de cada tres, un enredo, que va por la tesela */
        for (int k = 0; k < n; k++) {
            const double r = i % 3 ? 160.0 : en(10, 190), a = i % 3 ? 6.2831853 * k / n : en(0, 6.2831853);
            s += sprintf(s, "%.2f %.2f %s ", 500 + r * cos(a), 500 + r * sin(a), k ? "l" : "m");
        }
        sprintf(s, "h f Q\n");
        pdf_contenido(&p, c);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, 0, LADO, LADO, h, otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "vecinos %d: con %d hilos no sale como con 1", i, h);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
}

/* Dos letras sueltas en un formulario de 400 x 400 en (300, 200), con otra en la página delante. cambio: qué lo hace distinto. */
static void probar_formulario(int cambio) {
    bp_surface pag = {LADO, LADO, NULL, false, NULL, 0.0f}, sup = {400, 400, NULL, false, NULL, 0.0f};
    bp_bg1_item v[2], w[2];
    if (!(letra(&v[0], 50.3, 70.2) && letra(&w[0], 50.3, 70.2) && letra(&w[1], 80.0, 95.0))) {
        COMPROBAR(false, "sin memoria");
        return;
    }
    bp_bg1_lienzo ld, h;
    memset(&ld, 0, sizeof(ld));
    memset(&h, 0, sizeof(h));
    ld.surf = &pag;
    ld.it = v;
    ld.n = 2;
    h.surf = &sup;
    h.it = w;
    h.n = 2;
    v[0].y0 = 300;
    v[0].y1 = 330;
    memset(&v[1], 0, sizeof(v[1]));
    v[1].tipo = BP_LD_GRUPO;
    v[1].x0 = 300; v[1].x1 = 700; v[1].y0 = 200; v[1].y1 = 600;
    v[1].a = 1.0f;
    v[1].bm = BP_BM_NORMAL;
    v[1].u.grupo.hijo = &h;
    v[1].u.grupo.dx0 = 300;
    v[1].u.grupo.dy0 = 200;
    int hechas[400 / KRIPTA_BG1_FILAS + 1];
    for (size_t i = 0; i < sizeof(hechas) / sizeof(*hechas); i++) hechas[i] = 0;
    static float lum[1];
    static uint8_t clip[1];
    bp_ld_recorte rec;
    memset(&rec, 0, sizeof(rec));
    rec.vivo[2] = rec.vivo[3] = LADO;
    switch (cambio) {
    case 1: h.recortado = true; h.recorte = (bp_recorte){{1, 0, 0, 0}, {0, 0, 0, 0}, {-60.25, 1, 1, 1}, false}; break; /* corta la primera */
    case 2: v[1].a = 0.5f; break;
    case 3: v[1].bm = BP_BM_MULTIPLY; break;
    case 4: v[1].u.grupo.lum = lum; break;
    case 5: v[1].u.grupo.clip = clip; break;
    case 6: h.hechas = hechas; break;
    case 7: v[1].rec = &rec; break;
    default: break;
    }
    bp_ld_caja c[BP_LD_CAJAS];
    const int n = bp_ld_cajas(&ld, 0, LADO, 304, 320, c);
    if (cambio < 2) {
        COMPROBAR(n == 3 && c[0].solo == &v[0] && !c[0].grupo && c[1].solo == (cambio ? NULL : &w[0]) && c[2].solo == &w[1] && c[2].grupo == &v[1],
                  "formulario %d: %d cajas", cambio, n);
        COMPROBAR(n == 3 && c[2].c[0] <= 380 && c[2].c[0] >= 378 && c[2].c[2] >= 395 && c[2].c[2] <= 398 && c[2].c[1] == 304 && c[2].c[3] == 320,
                  "formulario %d: la caja va de %d a %d", cambio, c[2].c[0], c[2].c[2]);
    } else {
        COMPROBAR(n == 2 && c[0].solo == &v[0] && !c[1].solo && c[1].c[0] == 300 && c[1].c[2] == 700, "formulario %d: %d cajas", cambio, n);
    }
    bp_ld_relleno_liberar(v[0].u.relleno);
    for (int i = 0; i < 2; i++) bp_ld_relleno_liberar(w[i].u.relleno);
}

static void color(char **c, const char *op) { *c += sprintf(*c, "%.3f %.3f %.3f %s ", en(0, 1), en(0, 1), en(0, 1), op); }

/* Un marco, a veces torcido, abierto o de una raya, o varios seguidos. */
static void marcos(char **c) {
    color(c, "RG");
    *c += sprintf(*c, "%.2f w %d J ", en(0.3, 9), (int)en(0, 3));
    for (int i = 0, n = 1 + (int)en(0, 3); i < n; i++) {
        const double a = en(3, 200), b = en(3, 200), x = en(300, 997), y = en(300, 997), t = en(0, 1) < 0.3 ? en(-40, 40) : 0.0;
        const double p[5][2] = {{a, b}, {x, b + t}, {x, y}, {a, y - t}, {a, b}};
        for (int k = 0, m = (int)en(1, 5); k < m; k++) *c += sprintf(*c, "%.2f %.2f m %.2f %.2f l S\n", p[k][0], p[k][1], p[k + 1][0], p[k + 1][1]);
    }
}

static void renglon(char **c) {
    const double cuerpo = en(4, 60), y = en(0, 990), hueco = en(-0.1, 0.4) * cuerpo;
    if (en(0, 1) < 0.7) color(c, "rg");
    else *c += sprintf(*c, "0 g ");
    for (double x = en(-20, 300); x < 1010; x += 0.6 * cuerpo + hueco) {
        for (int i = 0, n = 3 + (int)en(0, 7); i < n; i++) *c += sprintf(*c, "%.2f %.2f %s ", x + en(0, 0.6) * cuerpo, y + en(0, 1) * cuerpo, i ? "l" : "m");
        *c += sprintf(*c, "h %s\n", en(0, 1) < 0.2 ? "f*" : "f");
        if (cuerpo < 12 && x > 500) break;
    }
}

static void grupos(char **c) {
    for (int k = 0, n = 4 + (int)en(0, 24); k < n; k++) {
        const bool recorte = en(0, 1) < 0.25;
        *c += sprintf(*c, "q %s ", en(0, 1) < 0.2 ? "/T gs" : "/O gs");
        if (recorte) *c += sprintf(*c, "%.2f %.2f %.2f %.2f re W n ", en(0, 300), en(0, 300), en(200, 700), en(200, 700));
        if (recorte && en(0, 1) < 0.5) *c += sprintf(*c, "%.2f %.2f m %.2f %.2f l S ", en(0, 990), en(0, 990), en(0, 990), en(0, 990));
        if (en(0, 1) < 0.2) marcos(c);
        else renglon(c);
        *c += sprintf(*c, "Q\n");
    }
}

#define ESTADOS "/ExtGState << /T << /ca .5 /CA .6 >> /O << /ca 1 /CA 1 >> >>"
/* Una página con casi todo en formularios, que a este tamaño se graban como lienzos hijos: enteros o de una parte, con el borde en un píxel o
 * entre dos, puestos con el estado que haya, y uno dentro de otro. */
static void en_formularios(void) {
    static uint8_t una[LADO * LADO * 4 * 9], otra[LADO * LADO * 4 * 9];
    static char contenido[1 << 20];
    for (int i = 0; i < FORMULARIOS; i++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 2);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << " ESTADOS
                       " /XObject << /A 5 0 R /B 6 0 R >> >> >>", LADO, LADO);
        char *c = contenido;
        if (i % 4 == 3) c += sprintf(c, "%.2f %.2f .9 rg 0 0 %d %d re f\n", en(0, 1), en(0, 1), LADO, LADO);
        if (i % 3 == 1) grupos(&c);
        c += sprintf(c, "q %s /A Do Q ", i % 5 == 4 ? "/T gs" : "/O gs");
        if (i % 3 == 2) renglon(&c);
        c += sprintf(c, "q 1 0 0 1 %.2f %.2f cm /B Do Q ", i % 2 ? 0.0 : en(0, 60), i % 2 ? 0.0 : en(-60, 60));
        pdf_contenido(&p, contenido);
        for (int k = 0; k < 2; k++) {
            c = contenido;
            do {
                grupos(&c);
                *c = 0;
                if (strlen(contenido) > 50000) c = contenido; /* lo que pesa se ejecuta en la página, sin lienzo propio */
            } while (c == contenido);
            const double m = i % 3 ? en(0, 40) : 0.0;
            if (k == 0 && i % 6 == 5) c += sprintf(c, "/B Do ");
            pdf_flujo(&p, contenido, strlen(contenido), "/Type /XObject /Subtype /Form /BBox [%.2f %.2f %.2f %.2f] /Resources << " ESTADOS " %s >>",
                      m, m, LADO - m, LADO - 0.5 * m, k ? "" : "/XObject << /B 6 0 R >>");
        }
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        const int lado = i % 2 ? 3 * LADO : 2 * LADO - 7;
        dibujar(d, 0, lado, lado, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, 0, lado, lado, h, otra);
            COMPROBAR(memcmp(una, otra, (size_t)lado * (size_t)lado * 4u) == 0, "formularios %d: con %d hilos no sale como con 1", i, h);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
}

int main(void) {
    probar_marco();
    probar_letras();
    probar_lejos();
    probar_vecinos();
    for (int i = 0; i < 8; i++) probar_formulario(i);
    en_formularios();
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    static char contenido[1 << 20];
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << " ESTADOS " >> >>",
                   LADO, LADO, 4 + 2 * i);
        char *c = contenido;
        if (i % 4 == 3) c += sprintf(c, "%.2f %.2f .9 rg 0 0 %d %d re f\n", en(0, 1), en(0, 1), LADO, LADO);
        grupos(&c);
        pdf_contenido(&p, contenido);
    }
    pdf_acabar(&p);
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k < PAGINAS; k++) {
        dibujar(d, k, LADO, LADO, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, k, LADO, LADO, h, otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "página %d: con %d hilos no sale como con 1", k + 1, h);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("lienzo_cajas");
}
