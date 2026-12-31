/* SPDX-License-Identifier: AGPL-3.0-only */
/* Qué colores lee un degradado axial pequeño (Kripta Studios, 2026-12-25). Va en un fichero propio para que
 * bp_mesh_pat.c se compile como antes, y con su propia inversa de la matriz: si comparte cuentas con quien pinta, el
 * compilador puede redondear las de allí de otra forma y mover el borde del degradado. */
#include "bp_internal.h"

#define PUNTOS 8192   /* con más puntos sale igual de caro mirar qué se lee que hacer la tabla */
#define MARGEN 1e-2   /* en entradas de la tabla */

static bool hasta(double v, double tope) { return fabs(v) <= tope; } /* false si es NaN */

/* Marca en usa, de entradas + 1 sitios (1025 como mucho), las entradas de la tabla que puede leer bp_sh23_worker en un axial:
 * la de cada punto de la caja que deja ver el recorte, y la siguiente. Solo si compensa, si todo es corriente y si se sabe
 * que el margen basta; si no, devuelve false y va la tabla entera.
 *
 * El margen. En el punto (x, y), f = (inversa(x, y) - inicio) . eje * n / |eje|^2 es el sitio en la tabla, y tam, la suma sin
 * signo de sus términos. Con u = 2^-53:
 *   - la inversa: el determinante sale de restar dos productos que, sin signo, suman 1000 veces él como mucho. Su error es de
 *     unas 2000 u, y el de cada término de f, con las demás operaciones, de menos de 4100 u;
 *   - bp_sh23_worker suma el paso de columna en columna: hasta w veces, y w < 65536.
 * Cada una de las dos cuentas de f, la de allí y la de aquí, falla en menos de 70000 u tam. Con tam < 1e7, entre las dos, menos
 * de 2e-4. Allí f pasa además a float: 1023 * 2^-24, menos de 1e-4. En total, menos de 3e-4 de entrada; MARGEN es 1e-2. */
bool kripta_axial_entradas(const double coords[4], bp_mat ctm, const uint8_t *clip_mask, int w, int y0, int y1,
                           int entradas, bool *usa) {
    const double x0 = coords[0], y0_c = coords[1], dx = coords[2] - x0, dy = coords[3] - y0_c, eje2 = dx * dx + dy * dy;
    const double ad = ctm.a * ctm.d, bc = ctm.b * ctm.c, det = fabs(ad - bc);
    bp_mat m;
    if (!(entradas <= 1024 && w < 65536 && y1 < 65536 && hasta(ctm.a, 1e6) && hasta(ctm.b, 1e6) && hasta(ctm.c, 1e6) &&
          hasta(ctm.d, 1e6) && hasta(ctm.e, 1e9) && hasta(ctm.f, 1e9) && hasta(x0, 1e9) && hasta(y0_c, 1e9) &&
          hasta(coords[2], 1e9) && hasta(coords[3], 1e9) && eje2 >= 1e-12 && det >= 1e-12 &&
          fabs(ad) + fabs(bc) <= 1e3 * det && bp_mat_invert(ctm, &m))) return false;
    const double n = (double)(entradas - 1), k = n / eje2;
    const double lx = w + fabs(ctm.e), ly = y1 + fabs(ctm.f);
    const double tam = ((fabs(m.a) * lx + fabs(m.c) * ly + fabs(x0)) * fabs(dx) +
                        (fabs(m.b) * lx + fabs(m.d) * ly + fabs(y0_c)) * fabs(dy)) * k;
    if (!(tam < 1e7)) return false;

    int xa = 0, xb = w - 1;
    if (clip_mask) {
        xa = w - 1;
        xb = 0;
        for (int y = y0; y < y1; y++) {
            const uint8_t *fila = clip_mask + (size_t)y * (size_t)w;
            int x = 0;
            while (x < xa && !fila[x]) x++;
            xa = x;
            x = w - 1;
            while (x > xb && !fila[x]) x--;
            xb = x;
        }
    }
    /* f en el primer punto, y lo que cambia por columna y por fila */
    const double fx = (m.a * dx + m.b * dy) * k, fy = (m.c * dx + m.d * dy) * k;
    const double f0 = ((m.e - x0) * dx + (m.f - y0_c) * dy) * k + fx * (xa + 0.5) + fy * (y0 + 0.5);
    double margen = MARGEN;
    int nx = xb - xa + 1, ny = y1 - y0;
    /* En un degradado derecho, todas las filas, o todas las columnas, leen lo mismo. */
    if (fabs(fx) * nx < 1e-3) { margen += fabs(fx) * nx; nx = 1; }
    if (fabs(fy) * ny < 1e-3) { margen += fabs(fy) * ny; ny = 1; }
    if ((size_t)nx * (size_t)ny > PUNTOS) return false;
    memset(usa, 0, ((size_t)entradas + 1) * sizeof(*usa));
    for (int y = 0; y < ny; y++) {
        for (int x = 0; x < nx; x++) {
            const double f = f0 + fy * y + fx * x, a = f - margen, b = f + margen;
            const int ka = a <= 0.0 ? 0 : a >= n ? entradas - 1 : (int)a;
            const int kb = b <= 0.0 ? 0 : b >= n ? entradas - 1 : (int)b;
            usa[ka] = usa[ka + 1] = usa[kb + 1] = true; /* kb es ka o ka + 1 */
        }
    }
    return true;
}
