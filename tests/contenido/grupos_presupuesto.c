/* SPDX-License-Identifier: AGPL-3.0-only */
/* Grupos no aislados que agotan el presupuesto de la página (Kripta Studios; src/contenido/kripta_grupos.inc, bp_grupo_sobra_pasada). Los que se
 * dibujan una vez, porque la pasada aislada no hace falta, gastan lo mismo que si se dibujaran dos: las texturas con grupos dentro que ha
 * guardado la primera no gastarían otra vez en la segunda. El presupuesto se acaba en el mismo sitio, y lo de detrás sale igual. */
#include "pares.h"

#define GRUPO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceRGB >> "
#define AISLADO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true /CS /DeviceRGB >> "
/* Su borde, fuera de los grupos. */
#define GRANDE "/Type /XObject /Subtype /Form /BBox [-50 -50 150 150] /Group << /S /Transparency /I true /CS /DeviceRGB >> "
#define FONDO "0.9 1 0.6 rg -50 -50 200 200 re "
#define MEZCLA "/ExtGState << /M << /BM /Multiply >> /T << /ca 0.7 >> >> "

enum { LADO = 500, VECES = 12, PROPIOS = 4, CASOS = 2 }; /* PROPIOS: objetos de cada repetición, para que ninguna aproveche las texturas de otra */
static uint8_t una[LADO * LADO * 4], dos[LADO * LADO * 4], solas[LADO * LADO * 4];

/* Los grupos G, donde la pasada aislada no hace falta y donde sí. */
static const char *const donde[CASOS][2] = {
    {"/G Do 0 0 1 rg 1 1 3 3 re f", "0 0 1 rg 1 1 3 3 re f /G Do"}, /* sobre nada; con una esquina pintada */
    {FONDO "f /G Do 0 0 1 rg 1 1 4.5 4.5 re f", FONDO "2 2 3 3 re f* /G Do 0 0 1 rg 1 1 4.5 4.5 re f"}, /* sobre un fondo opaco, que redondea de otra forma: hasta un nivel; con un hueco, que se tapa después */
};

/* Los píxeles en que difieren a y b en más de tol, en la muestra k o, con k < 0, en todos. */
static int distintos(const uint8_t *a, const uint8_t *b, int k, int tol) {
    int n = 0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            const size_t i = ((size_t)y * LADO + (size_t)x) * 4u;
            if (k >= 0 && (x < LADO * 9 / 10 || y * VECES / LADO != k)) continue;
            int mas = 0;
            for (int j = 0; j < 4; j++) mas |= abs(a[i + (size_t)j] - b[i + (size_t)j]) > tol;
            n += mas;
        }
    }
    return n;
}

static void probar(int caso) {
    texto dic[VECES][PROPIOS], c[3], recursos = {0};
    memset(dic, 0, sizeof(dic));
    memset(c, 0, sizeof(c));
    par_objeto objetos[1 + VECES * PROPIOS];
    objetos[0] = (par_objeto){GRUPO "/Resources << " MEZCLA ">>", "/M gs 0.8 0.5 0.2 rg 10 10 60 60 re f 0.2 0.6 0.9 rg 30 30 60 60 re f"}; /* 3 */
    poner(&recursos, "/XObject << /D 3 0 R");
    for (int j = 0; j < 3; j++) poner(&c[j], "0.9 0.7 0.9 rg 0 0 100 100 re f\n");
    for (int i = 0; i < VECES; i++) {
        const int num = 4 + i * PROPIOS;
        /* Uno aislado, que va por su textura, con el 3 dentro; el grupo que lo lleva, y los dos sitios de este. */
        poner(&dic[i][0], AISLADO "/Resources << /XObject << /D 3 0 R >> >>");
        poner(&dic[i][1], GRUPO "/Resources << " MEZCLA "/XObject << /F %d 0 R >> >>", num);
        for (int j = 0; j < 2; j++) poner(&dic[i][2 + j], GRANDE "/Resources << /XObject << /G %d 0 R >> >>", num + 1);
        const char *const datos[PROPIOS] = {
            "0.9 0.9 0.4 rg 0 0 50 50 re f /D Do",
            "q /M gs 0.8 0.9 0.7 rg 5 5 80 80 re f Q q 0.7 0 0 0.7 9 20 cm /T gs /F Do Q",
            donde[caso][0], donde[caso][1],
        };
        for (int k = 0; k < PROPIOS; k++) objetos[1 + i * PROPIOS + k] = (par_objeto){dic[i][k].b, datos[k]};
        poner(&recursos, " /A%d %d 0 R /B%d %d 0 R", i, num + 2, i, num + 3);
        /* Detrás de cada uno, una muestra a la derecha: el 3 sobre un color, que con presupuesto se multiplica con él. */
        for (int j = 0; j < 3; j++) {
            if (j < 2) poner(&c[j], "q 0.35 0 0 0.35 %d 5 cm /%c%d Do Q\n", 2 * i, j ? 'B' : 'A', i);
            poner(&c[j], "q 0.08 0 0 0.06 91 %.4f cm /D Do Q\n", 100.0 - 100.0 * (i + 1) / VECES + 1.0);
        }
    }
    poner(&recursos, " >>");
    const par p[] = {{"", c[0].b, c[1].b, LADO, 0}, {"", c[2].b, c[2].b, LADO, 0}};
    pdf doc = pares_pdf(recursos.b, objetos, 1 + VECES * PROPIOS, p, 2);
    bp_doc *d = pdf_abrir(&doc);
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        dibujar(d, 0, LADO, LADO, hilos, una);
        dibujar(d, 1, LADO, LADO, hilos, dos);
        dibujar(d, 2, LADO, LADO, hilos, solas);
        int primera = 0, base = 0;
        while (primera < VECES && distintos(una, solas, primera, 0) == 0) primera++;
        while (base < VECES && distintos(dos, solas, base, 0) == 0) base++;
        fprintf(stderr, "caso %d, %d hilos: sin presupuesto desde la muestra %d; con las dos pasadas, desde la %d\n", caso, hilos, primera, base);
        COMPROBAR(base > 0 && base < VECES, "caso %d, %d hilos: la página no agota el presupuesto, o empieza sin él (%d)", caso, hilos, base);
        COMPROBAR(primera == base, "caso %d, %d hilos: el presupuesto se acaba en la muestra %d, y con las dos pasadas en la %d", caso, hilos, primera, base);
        const int n = distintos(una, dos, -1, caso);
        COMPROBAR(n == 0, "caso %d, %d hilos: %d píxeles distintos de los de las dos pasadas", caso, hilos, n);
    }
    bp_close(d);
    pdf_liberar(&doc);
    for (int j = 0; j < 3; j++) free(c[j].b);
    for (int i = 0; i < VECES * PROPIOS; i++) free(dic[i / PROPIOS][i % PROPIOS].b);
    free(recursos.b);
}

int main(void) {
    (void)pares_correr;
    for (int caso = 0; caso < CASOS; caso++) probar(caso);
    return resultado("grupos_presupuesto");
}
