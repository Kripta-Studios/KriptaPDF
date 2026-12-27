/* SPDX-License-Identifier: AGPL-3.0-only */
/* R2_JIT en x86-64 (Kripta Studios): las kb vueltas de un bloque F2 compiladas a AVX2, 4 carriles por registro. Las mismas
 * unidades, la misma cota de la trampa y las mismas operaciones IEEE que el de arm64 (kripta_ps_tramos_ejecuta.inc, que lo
 * incluye); la comprobación contra el intérprete al compilar es común.
 * AVX2 tiene 16 registros, la mitad: solo los llevan los huecos que cambian, las máscaras y los temporales; las constantes, los
 * huecos de solo lectura y los literales se leen de memoria en la propia instrucción.
 *
 * rdi reg, rsi vectores, rdx kb, rcx fired, r8 s. Luego r14 = reg + desplazamiento del grupo, r12 = vectores que quedan,
 * r13 = fired, r15 = literales y rbx = vueltas que quedan. Pila, alineada a 32: [0] kb, [8] s, [32, 544) los ymm en la llamada. */
#define R2X_NV 16
#define R2X_FR 576

typedef struct r2x_op { int r; int32_t m; bool lit; } r2x_op;      /* registro r o, si es -1, memoria: r14 + m o r15 + m */

/* d = a op b, con b en registro o en memoria; imm: el byte de vcmppd, vblendvpd o vroundpd, o -1. mapa: 1 (0F) o 3 (0F3A). */
static void r2x_bin(jit_buf *j, int mapa, uint8_t op, int d, int a, r2x_op b, int imm) {
    if (b.r >= 0) vex_rr(j, d, a, b.r, mapa, 1, 0, op);
    else vex_rm_disp32(j, d, a, b.lit ? 15 : 14, b.m, mapa, 1, 0, op);
    if (imm >= 0) jb_u8(j, (uint8_t)imm);
}
static r2x_op r2x_r(int r) { return (r2x_op){r, 0, false}; }
static r2x_op r2x_lit(int k) { return (r2x_op){-1, 32 * k, true}; }
static void r2x_lee(jit_buf *j, int d, r2x_op b) {
    if (b.r != d) r2x_bin(j, 1, b.r >= 0 ? 0x28 : 0x10, d, 0, b, -1);      /* vmovapd o vmovupd */
}
static void r2x_pon(jit_buf *j, int32_t m, int s) { vex_rm_disp32(j, s, 0, 14, m, 1, 1, 0, 0x11); }
/* El operando en un registro: el suyo, o t con lo que haya en memoria. */
static int r2x_en(jit_buf *j, r2x_op b, int t) { if (b.r >= 0) return b.r; r2x_lee(j, t, b); return t; }
#define R2X_ADD 0x58
#define R2X_MUL 0x59
#define R2X_SUB 0x5C
#define R2X_AND 0x54
#define R2X_ANDN 0x55
#define R2X_OR 0x56
#define R2X_XOR 0x57
#define R2X_CMP 0xC2
#define r2x_op3(j, op, d, a, b) r2x_bin((j), 1, (op), (d), (a), (b), -1)
#define r2x_cmp(j, d, a, b, imm) r2x_bin((j), 1, R2X_CMP, (d), (a), (b), (imm))
/* d = m ? s : d */
static void r2x_mezcla(jit_buf *j, int d, int s, int m) { r2x_bin(j, 3, 0x4B, d, d, r2x_r(s), m << 4); }

/* El intérprete para los carriles del grupo que pasan la cota (bits de m), como r2_jit_cb. */
static void r2x_cb(const f1_seq *s, int64_t r, double *base, uint32_t m) {
    int idx[4], k = 0;
    for (int l = 0; l < 4; l++) if (m >> l & 1u) idx[k++] = l;
    f1_ir_list(s->insns, s->u[r].preA, s->u[r].post1, base, idx, k);
}

/* ¿Escribe el registro t alguna instrucción de [de, a)? */
static bool r2x_escribe(const f1_seq *s, int de, int a, int t) {
    for (int i = de; i < a; i++) if (s->insns[i].dst == t) return true;
    return false;
}

static void *r2_jit_emitir(const f1_seq *s, int W, size_t *cap_out) {
    const int RC = s->R + s->n_consts, SLOT = F1_L * (int)sizeof(double);
    if (W < 1 || W > 2) return NULL;
    int nl = 0, locS[2][BP_PS_SLOT_MAX];
    bool cambia[BP_PS_SLOT_MAX] = {false}, trampas = false;
    for (int r = 0; r < s->P; r++) {
        for (int o = 0; o < s->u[r].n_out; o++) cambia[s->u[r].out[o].slot] = true;
        for (int c = 0; c < s->n_cnt; c++) if (s->u[r].cnt_on[c]) cambia[s->cnt_slots[c]] = true;
        trampas |= s->u[r].n_tr != 0;
    }
    for (int h = 0; h < W; h++)
        for (int q = 0; q < s->R; q++) {
            locS[h][q] = cambia[q] ? nl++ : -1;
            if (nl > R2X_NV) return NULL;
        }
    if (nl + 2 + W + (trampas ? 5 : 0) >= R2X_NV) return NULL;
    const int vm = nl++, vt = nl++;
    int vfh[2] = {0, 0};
    for (int h = 0; h < W; h++) vfh[h] = nl++;
    int s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0;
    if (trampas) { s1 = nl++; s2 = nl++; s3 = nl++; s4 = nl++; s5 = nl++; }
    const int nfijo = nl;

    /* Literales, repetidos 4 veces cada uno. */
    enum { K_UNO, K_ABS, K_SIGNO, K_CERO, K_MAGIA, K_180I, K_180, K_1E7, K_90, K_RAD, K_MEDIO, K_24, K_FIJOS };
    double lit[K_FIJOS + F1_PMAX * (1 + BP_PS_SLOT_MAX)];
    int nlit = K_FIJOS, dlit[F1_PMAX][BP_PS_SLOT_MAX], clit[F1_PMAX];
    const uint64_t sin_signo = INT64_MAX;
    lit[K_UNO] = 1.0;
    memcpy(&lit[K_ABS], &sin_signo, sizeof(double));
    lit[K_SIGNO] = -0.0;
    lit[K_CERO] = 0.0;
    lit[K_MAGIA] = 0x1.8p52;    /* sumado a un entero de menos de 2^51, deja su paridad en el bit bajo */
    lit[K_180I] = 1.0 / 180.0;
    lit[K_180] = 180.0;
    lit[K_1E7] = 1e7;
    lit[K_90] = 90.0;
    lit[K_RAD] = 3.14159265358979323846 / 180.0;
    lit[K_MEDIO] = 0.5;
    lit[K_24] = 1.0 / 24.0;
    for (int r = 0; r < s->P; r++) {
        clit[r] = nlit;
        lit[nlit++] = s->u[r].sc_c - 1e-7;
        for (int c = 0; c < s->n_cnt; c++) {
            dlit[r][c] = -1;
            if (!s->u[r].cnt_on[c]) continue;
            dlit[r][c] = nlit;
            lit[nlit++] = s->u[r].cnt_delta[c];
        }
    }

    /* Temporales de cada unidad, por intervalos de vida, como en arm64. */
    int vtmp[F1_PMAX][64];
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const bool tr = u->n_tr != 0;
        int ini[64], fin[64], libre_hasta[R2X_NV];
        for (int i = 0; i < 64; i++) { ini[i] = INT32_MAX; fin[i] = -1; vtmp[r][i] = -1; }
        for (int i = u->pre0; i < u->body1; i++) {
            const ir_insn *in = &s->insns[i];
            const bool interp = tr && i >= u->preA && i < u->post1;
            const int p = interp ? u->preA : i;
            const bool dos = in->op != IR_NEG && in->op != IR_ABS;
            /* la llamada lee de memoria lo calculado antes */
            if (in->a < 64 && in->a >= RC && (!interp || ini[in->a] < u->preA) && fin[in->a] < p) fin[in->a] = p;
            if ((interp || dos) && in->b < 64 && in->b >= RC && (!interp || ini[in->b] < u->preA) && fin[in->b] < p) fin[in->b] = p;
            if (ini[in->dst] == INT32_MAX) ini[in->dst] = p;
        }
        for (int t = 0; t < u->n_tr; t++) if (u->tr_reg[t] >= RC && fin[u->tr_reg[t]] < u->preA) fin[u->tr_reg[t]] = u->preA;
        if (fin[u->cond_reg] < u->post1) fin[u->cond_reg] = u->post1;
        for (int o = 0; o < u->n_out; o++) if (fin[u->out[o].src] < u->body1) fin[u->out[o].src] = u->body1;
        for (int k = 0; k < R2X_NV; k++) libre_hasta[k] = -1;
        for (int p = u->pre0; p <= u->body1; p++) {
            for (int t = RC; t < s->n_regs; t++) {
                if (ini[t] != p) continue;
                if (tr && p == u->preA && fin[t] <= u->preA) continue;     /* de la llamada, y nadie lo lee después */
                int k = nfijo;
                while (k < R2X_NV && libre_hasta[k] >= p) k++;
                if (k >= R2X_NV) return NULL;
                libre_hasta[k] = fin[t] < 0 ? p : fin[t];
                vtmp[r][t] = k;
            }
        }
    }

    const size_t cap = ((size_t)W * ((size_t)s->n_insns * 48u + (size_t)s->P * (2048u + (size_t)s->n_regs * 32u)) +
                        (size_t)nlit * 32u + 8192u + 4095u) & ~(size_t)4095u;
    uint8_t *code = (uint8_t *)jit_mem_pedir(cap);
    if (!code) return NULL;
    jit_buf jb = {code, 0, cap, false}, *j = &jb;
    jit_entrada(j);
    JB_COD(j, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57");   /* push rbp; mov rbp, rsp; push rbx, r12-r15 */
    JB_COD(j, "\x48\x83\xE4\xE0\x48\x81\xEC");                             /* and rsp, -32; sub rsp, R2X_FR */
    jb_u32(j, R2X_FR);
    JB_COD(j, "\x49\x89\xFE\x49\x89\xF4\x49\x89\xCD");                     /* mov r14, rdi; r12, rsi; r13, rcx */
    JB_COD(j, "\x48\x89\x14\x24\x4C\x89\x44\x24\x08");                     /* mov [rsp], rdx; [rsp + 8], r8 */
    JB_COD(j, "\x49\xBF");                                                  /* mov r15, literales */
    const size_t pon_lit = j->len;
    jb_u64(j, 0);
    const size_t lazo_g = j->len;
    JB_COD(j, "\x4D\x85\xE4\x0F\x8E");                                     /* test r12, r12; jle fin */
    const size_t salta_fin = j->len;
    jb_u32(j, 0);
    for (int h = 0; h < W; h++)
        for (int q = 0; q < s->R; q++)
            if (locS[h][q] >= 0) r2x_lee(j, locS[h][q], (r2x_op){-1, q * SLOT + 32 * h, false});
    JB_COD(j, "\x48\x8B\x1C\x24");                                          /* mov rbx, [rsp] */
    const size_t lazo_k = j->len;
    for (int h = 0; h < W; h++)
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const bool tr = u->n_tr != 0;
        const int vf = vfh[h];
        r2x_op O[64];
        for (int i = 0; i < 64; i++) {
            const int k = i < s->R ? locS[h][i] : i < RC ? -1 : vtmp[r][i];
            O[i] = k >= 0 ? r2x_r(k) : (r2x_op){-1, i * SLOT + 32 * h, false};
        }
        size_t salta = 0;
        if (r == 0) r2x_op3(j, R2X_XOR, vf, vf, r2x_r(vf));
        for (int i = u->pre0; i < (tr ? u->preA : u->post1); i++) {
#define R2X_HAZ(in) do { \
                const int d = O[(in)->dst].r; \
                if (d < 0) { j->err = true; break; } \
                const int a = r2x_en(j, O[(in)->a], vt); \
                switch ((in)->op) { \
                    case IR_ADD: r2x_op3(j, R2X_ADD, d, a, O[(in)->b]); break; \
                    case IR_SUB: r2x_op3(j, R2X_SUB, d, a, O[(in)->b]); break; \
                    case IR_MUL: r2x_op3(j, R2X_MUL, d, a, O[(in)->b]); break; \
                    case IR_NEG: r2x_op3(j, R2X_XOR, d, a, r2x_lit(K_SIGNO)); break; \
                    case IR_ABS: r2x_op3(j, R2X_AND, d, a, r2x_lit(K_ABS)); break; \
                    case IR_LT: r2x_cmp(j, vt, a, O[(in)->b], 0x11); r2x_op3(j, R2X_AND, d, vt, r2x_lit(K_UNO)); break; \
                    case IR_EQ: r2x_cmp(j, vt, a, O[(in)->b], 0x00); r2x_op3(j, R2X_AND, d, vt, r2x_lit(K_UNO)); break; \
                    default: j->err = true; break; \
                } \
            } while (0)
            R2X_HAZ(&s->insns[i]);
        }
        if (tr) {
            /* La cota de arm64 (ver allí por qué es válida): vm, los carriles que quedan. La paridad de k, en el signo. */
            for (int t = 0; t < u->n_tr; t++) {
                r2x_lee(j, vt, O[u->tr_reg[t]]);
                r2x_op3(j, R2X_ADD, s1, vt, u->tr_cos[t] ? r2x_lit(K_90) : r2x_lit(K_CERO));
                r2x_op3(j, R2X_MUL, s2, s1, r2x_lit(K_180I));
                r2x_bin(j, 3, 0x09, s2, 0, r2x_r(s2), 9);                       /* vroundpd hacia abajo */
                r2x_op3(j, R2X_ADD, t == 0 ? s5 : s3, s2, r2x_lit(K_MAGIA));
                r2x_op3(j, R2X_MUL, s2, s2, r2x_lit(K_180));
                r2x_op3(j, R2X_SUB, s2, s1, r2x_r(s2));
                r2x_op3(j, R2X_AND, s1, s1, r2x_lit(K_ABS));
                r2x_cmp(j, s1, s1, r2x_lit(K_1E7), 0x12);                       /* |a| <= 1e7 */
                if (t == 0) r2x_lee(j, vm, r2x_r(s1));
                else r2x_op3(j, R2X_AND, vm, vm, r2x_r(s1));
                r2x_op3(j, R2X_SUB, s2, s2, r2x_lit(K_90));
                r2x_op3(j, R2X_AND, s2, s2, r2x_lit(K_ABS));
                r2x_op3(j, R2X_MUL, s2, s2, r2x_lit(K_RAD));
                r2x_op3(j, R2X_MUL, s2, s2, r2x_r(s2));
                r2x_op3(j, R2X_MUL, s1, s2, r2x_lit(K_24));
                r2x_op3(j, R2X_MUL, s1, s1, r2x_r(s2));
                r2x_op3(j, R2X_MUL, s2, s2, r2x_lit(K_MEDIO));
                r2x_lee(j, vt, r2x_lit(K_UNO));
                r2x_op3(j, R2X_SUB, s2, vt, r2x_r(s2));
                r2x_op3(j, R2X_ADD, s2, s2, r2x_r(s1));
                if (t == 0) r2x_lee(j, s4, r2x_r(s2));
                else r2x_op3(j, R2X_MUL, s4, s4, r2x_r(s2));
            }
            r2x_cmp(j, s1, s4, r2x_lit(clit[r]), 0x1E);                         /* U0 · U1 > c - 1e-7 */
            if (u->n_tr == 2 && u->sc_c - 1e-7 > 0.0) {
                r2x_op3(j, R2X_XOR, s3, s5, r2x_r(s3));
                vex3(j, 6, s3, s3, 1, 1, 1, 0, 0x73);                             /* vpsllq s3, s3, 63 */
                jb_u8(j, (uint8_t)(0xC0 | 6 << 3 | (s3 & 7)));
                jb_u8(j, 63);
                r2x_op3(j, R2X_XOR, vt, vt, r2x_r(vt));
                r2x_mezcla(j, s1, vt, s3);                                        /* signos distintos: se descarta */
            }
            r2x_op3(j, R2X_ANDN, vm, s1, r2x_r(vm));                              /* descartar = |a| <= 1e7 y no s1 */
            r2x_op3(j, R2X_XOR, vt, vt, r2x_r(vt));
            r2x_cmp(j, vt, vt, r2x_r(vt), 0x00);
            r2x_op3(j, R2X_XOR, vm, vm, r2x_r(vt));                               /* quedan los demás */
            emit_vmovmskpd(j, vm);
            JB_COD(j, "\x85\xC0\x0F\x84");                                     /* test eax, eax; jz fin de la unidad */
            salta = j->len;
            jb_u32(j, 0);
            for (int k = 0; k < R2X_NV; k++) vex_rsp_disp32(j, k, 0, 32 + 32 * k, 1, 1, 0, 0x29);
            for (int q = 0; q < s->R; q++) if (locS[h][q] >= 0) r2x_pon(j, q * SLOT + 32 * h, locS[h][q]);
            for (int t = RC; t < s->n_regs; t++)
                if (O[t].r >= 0 && r2x_escribe(s, u->pre0, u->preA, t)) r2x_pon(j, t * SLOT + 32 * h, O[t].r);
            JB_COD(j, "\x48\x8B\x7C\x24\x08\xBE");                             /* mov rdi, [rsp + 8]; mov esi, r */
            jb_u32(j, (uint32_t)r);
            JB_COD(j, "\x49\x8D\x56");                                          /* lea rdx, [r14 + 32h] */
            jb_u8(j, (uint8_t)(32 * h));
            JB_COD(j, "\x89\xC1");                                              /* mov ecx, eax */
            jit_llama(j, (uintptr_t)&r2x_cb);
            for (int k = 0; k < R2X_NV; k++) vex_rsp_disp32(j, k, 0, 32 + 32 * k, 1, 1, 0, 0x28);
            for (int t = RC; t < s->n_regs; t++)
                if (O[t].r >= 0 && r2x_escribe(s, u->preA, u->post1, t)) r2x_lee(j, O[t].r, (r2x_op){-1, t * SLOT + 32 * h, false});
        }
        /* La condición: valor != 0 (con un NaN, cierta). */
        {
            const int c = r2x_en(j, O[u->cond_reg], vt);
            r2x_cmp(j, tr ? vt : vm, c, r2x_lit(K_CERO), 0x04);
            if (tr) r2x_op3(j, R2X_AND, vm, vm, r2x_r(vt));
        }
        for (int i = u->post1; i < u->body1; i++) R2X_HAZ(&s->insns[i]);
#undef R2X_HAZ
        for (int o = 0; o < u->n_out; o++) r2x_mezcla(j, O[u->out[o].slot].r, r2x_en(j, O[u->out[o].src], vt), vm);
        for (int c = 0; c < s->n_cnt; c++) {
            if (dlit[r][c] < 0) continue;
            const int q = O[s->cnt_slots[c]].r;
            r2x_op3(j, R2X_ADD, vt, q, r2x_lit(dlit[r][c]));
            r2x_mezcla(j, q, vt, vm);
        }
        r2x_op3(j, R2X_OR, vf, vf, r2x_r(vm));
        if (salta) jb_patch32(j, salta, (int64_t)j->len - (int64_t)(salta + 4));
    }
    JB_COD(j, "\x48\xFF\xCB\x0F\x85");                                          /* dec rbx; jnz lazo_k */
    jb_u32(j, 0);
    jb_patch32(j, j->len - 4, (int64_t)lazo_k - (int64_t)j->len);
    for (int h = 0; h < W; h++) {
        for (int q = 0; q < s->R; q++) if (locS[h][q] >= 0) r2x_pon(j, q * SLOT + 32 * h, locS[h][q]);
        vex_rm_disp32(j, vfh[h], 0, 13, 32 * h, 1, 1, 0, 0x11);
    }
    JB_COD(j, "\x49\x83\xC5"); jb_u8(j, (uint8_t)(32 * W));                     /* add r13, 32W */
    JB_COD(j, "\x49\x83\xC6"); jb_u8(j, (uint8_t)(32 * W));                     /* add r14, 32W */
    JB_COD(j, "\x49\x83\xEC"); jb_u8(j, (uint8_t)W);                            /* sub r12, W */
    JB_COD(j, "\xE9");                                                           /* jmp lazo_g */
    jb_u32(j, 0);
    jb_patch32(j, j->len - 4, (int64_t)lazo_g - (int64_t)j->len);
    jb_patch32(j, salta_fin, (int64_t)j->len - (int64_t)(salta_fin + 4));
    JB_COD(j, "\x48\x8D\x65\xD8\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC5\xF8\x77\xC3");  /* lo contrario; vzeroupper; ret */
    while (!j->err && (j->len & 31u)) jb_u8(j, 0xCC);
    const uint64_t donde = (uint64_t)(uintptr_t)(code + j->len);
    if (!j->err) memcpy(code + pon_lit, &donde, sizeof(donde));
    for (int k = 0; k < nlit; k++) {
        uint64_t v;
        memcpy(&v, &lit[k], sizeof(v));
        for (int i = 0; i < 4; i++) jb_u64(j, v);
    }
    if (j->err || !jit_mem_ejecutar(code, cap)) { jit_mem_soltar(code, cap); return NULL; }
    *cap_out = cap;
    return code;
}
