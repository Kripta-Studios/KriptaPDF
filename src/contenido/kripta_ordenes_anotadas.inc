/* SPDX-License-Identifier: AGPL-3.0-only */
/* Órdenes anotadas (Kripta Studios, 2026-12-25). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye
 * antes de bp_pbin_replay_slot.
 *
 * Al repetir un trozo, un solo hilo pasa por todas sus órdenes. Lo que se puede saber de una orden sin el estado gráfico, o
 * suponiendo la CTM, lo apunta en ella el hilo que ha leído el trozo (bp_pbin_anotar), y la repetición lo usa si la CTM es
 * esa, bit a bit. El dibujo es el mismo con notas y sin ellas:
 *   cs y CS: en arg_off, uno más que el espacio del nombre, si es DeviceRGB o DeviceGray; si no, 0.
 *   BP_PBIN_TEXT_BLOCK: en n_args, cuántos de los que la siguen, sin nada en medio, tienen su cuerpo y su matriz, menos la
 *     posición. Si ella no se ve por pequeña, esos tampoco, y de todos solo queda la matriz del último.
 *   BP_PBIN_POLY_FILL: en str_off, uno más que su sitio en polis; 0, sin calcular. */

/* Lo que pinta un polígono relleno visto con una CTM. */
typedef struct bp_poli_visto {
    int32_t idx; /* el píxel que lo lleva entero, o BP_POLI_* */
    float cov;
} bp_poli_visto;
enum { BP_POLI_FUERA = -1, /* no pinta nada */ BP_POLI_GRANDE = -2 /* va como cualquier trayecto */ };
#define BP_POLI_CERCA 2u /* en str_len, con polis: bp_pieza_cerca */

/* El polígono de los nv vértices de v, que no llevan patrón, visto con ctm en surf: con una caja de hasta 1,2 píxeles de lado, un
 * píxel con su área. */
static inline __attribute__((always_inline)) bp_poli_visto bp_poli_ver(const bp_mat *ctm, const double *v, int nv, bool cerrado,
                                                                       const bp_surface *surf) {
    double dx[16], dy[16], minx, miny, maxx, maxy;
    BP_X86_FN(bp_poli_px)(ctm, v, v + 1, 2, nv, cerrado, dx, dy, &minx, &miny, &maxx, &maxy);
    if (maxx <= 0.0 || minx >= (double)surf->w || maxy <= 0.0 || miny >= (double)surf->h) return (bp_poli_visto){BP_POLI_FUERA, 0.0f};
    if (!(maxx - minx <= 1.2 && maxy - miny <= 1.2)) return (bp_poli_visto){BP_POLI_GRANDE, 0.0f};
    double area2 = 0.0;
    for (int k = 0; k < nv; k++) {
        const int j = k + 1 == nv ? 0 : k + 1;
        area2 += dx[k] * dy[j] - dx[j] * dy[k];
    }
    const double area = 0.5 * fabs(area2);
    const int ix = (int)floor(0.5 * (minx + maxx)), iy = (int)floor(0.5 * (miny + maxy));
    const float cov = (float)(area > 1.0 ? 1.0 : area);
    if (ix < 0 || ix >= surf->w || iy < 0 || iy >= surf->h || !(cov > 1e-6f)) return (bp_poli_visto){BP_POLI_FUERA, 0.0f};
    return (bp_poli_visto){iy * surf->w + ix, cov};
}

/* Un polígono que no pinta nada en surf: ¿lo pintaría K0 en el borde de la superficie entera? (bp_c1_en_la_orilla) */
static bool bp_poli_en_la_orilla(const bp_mat *ctm, const double *v, int nv, bool cerrado, const bp_surface *surf) {
    const double *e = bp_c1_entera;
    if (e[0] >= 0.0 && e[1] >= 0.0 && e[2] <= (double)surf->w && e[3] <= (double)surf->h) return false;
    double dx[16], dy[16], minx, miny, maxx, maxy;
    BP_X86_FN(bp_poli_px)(ctm, v, v + 1, 2, nv, cerrado, dx, dy, &minx, &miny, &maxx, &maxy);
    return (maxx <= 0.0 || minx >= (double)surf->w || maxy <= 0.0 || miny >= (double)surf->h) && bp_c1_en_la_orilla(minx, miny, maxx, maxy);
}

static inline bool bp_poli_cerca(const bp_mat *ctm, const double *v, int nv) {
    return nv > 2 && nv <= BP_PIEZA_VERT &&
           bp_pieza_cerca(ctm, false, nv, v[2] - v[0], v[3] - v[1], v[4] - v[0], v[5] - v[1]);
}

/* El espacio de dispositivo que se llama así, o BP_CS_PATTERN si no es DeviceRGB ni DeviceGray. */
static inline bp_cs_kind bp_cs_de_dispositivo(const uint8_t *nombre, size_t n) {
    if (n == 9 && memcmp(nombre, "DeviceRGB", 9) == 0) return BP_CS_RGB;
    if (n == 10 && memcmp(nombre, "DeviceGray", 10) == 0) return BP_CS_GRAY;
    return BP_CS_PATTERN;
}

static inline bool bp_texto_como(const bp_pbin_cmd *a, const bp_pbin_cmd *b, const double *nums) {
    return a->kind == BP_PBIN_TEXT_BLOCK && b->kind == BP_PBIN_TEXT_BLOCK && a->op_code == b->op_code &&
           memcmp(nums + a->arg_off, nums + b->arg_off, (a->op_code == BP_OP2('T', 'm') ? 5 : 1) * sizeof(double)) == 0;
}

/* Las notas de las órdenes de s, recién leídas. ctm: la que se supone, o NULL: sin polígonos. */
static void bp_pbin_anotar(bp_pbin_slot *s, const bp_mat *ctm, const bp_surface *surf) {
    if (!s->ok) return;
    s->anotado = true;
    s->con_rotulos = false;
    s->polis_len = 0;
    if (ctm) s->ctm = *ctm;
    for (size_t i = s->cmds_len; i-- > 0;) {
        bp_pbin_cmd *const cmd = &s->cmds[i];
        if (cmd->kind == BP_PBIN_TEXT_BLOCK) {
            s->con_rotulos = true;
            const bool sigue = i + 1 < s->cmds_len && cmd[1].n_args < UINT8_MAX && bp_texto_como(cmd, cmd + 1, s->nums);
            cmd->n_args = sigue ? (uint8_t)(cmd[1].n_args + 1) : 0;
        } else if (cmd->kind == BP_PBIN_NAME && (cmd->op_code == BP_OP2('c', 's') || cmd->op_code == BP_OP2('C', 'S'))) {
            const bp_cs_kind cs = bp_cs_de_dispositivo(s->raw + cmd->str_off, cmd->str_len);
            cmd->arg_off = cs == BP_CS_PATTERN ? 0 : 1u + (uint32_t)cs;
            cmd->n_args = 0;
        } else if (cmd->kind == BP_PBIN_POLY_FILL) {
            cmd->str_off = 0;
            if (!ctm) continue;
            if (s->polis_len == s->polis_cap) {
                const size_t cap = s->polis_cap ? 2 * s->polis_cap : 1024;
                bp_poli_visto *p = (bp_poli_visto *)realloc(s->polis, cap * sizeof(*p));
                if (!p) continue;
                s->polis = p;
                s->polis_cap = cap;
            }
            const double *v = s->nums + cmd->arg_off;
            s->polis[s->polis_len++] = bp_poli_ver(ctm, v, cmd->n_args, cmd->str_len != BP_POLI_ABIERTO, surf);
            cmd->str_off = (uint32_t)s->polis_len;
            if (bp_poli_cerca(ctm, v, cmd->n_args)) cmd->str_len |= BP_POLI_CERCA;
        }
    }
}
