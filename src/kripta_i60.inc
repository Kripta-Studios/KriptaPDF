/* SPDX-License-Identifier: AGPL-3.0-only */
/* I60 (Kripta Studios, 2026-12-18): analizador mínimo de nodos /Pages para el índice de páginas.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. src/bp_pdf.c lo incluye
 * solo con KRIPTA_I60 (src/kripta_profile.h, rama Mac arm64), justo antes de
 * worker_scan_objstm_pread; sin la macro no se compila.
 *
 * Procedencia. Reimplementa, sin copiar código, la idea de nodo_sencillo() de Quijote 2 v2.0.0
 * (github.com/DVerdeV/quijote@76eb41b, src/arbol.c; licencia MIT, Copyright (c) 2026 Damián
 * Verde (DVerdeV)): un analizador sin objetos para el diccionario de nodo corriente que, ante
 * cualquier cosa fuera de lo corriente (escape #xx, comentario, cadena, hexadecimal,
 * diccionario anidado, lista anidada, /Kids indirecto o con elementos que no sean «n g R»,
 * fin sin >>), no decide nada y deja el objeto al analizador general de K0.
 * Lo que NO se toma de Q2: Q2 baja por /Count sin comprobarlo y deduce las hojas. Aquí el
 * índice compacto sigue siendo el de K0 (ctx->nodes, un uint64 por objeto, y kids_pool), cada
 * hoja se clasifica como en K0 (/Type /Page confirmado y entrada XRef viva) y K3 usa /Count
 * solo como pista, con la verificación completa de hojas y herencia (k3_check).
 *
 * Igualdad con K0, por construcción: bp_i60_nodo produce los mismos efectos que
 * scan_page_or_pages_dict (ctx->nodes[obj], kids_pool, registros mb/rot/res y k3_propose) o no
 * produce ninguno y devuelve false. Solo acepta la gramática corriente, en la que cada paso de
 * K0 se reduce a lo que se repite aquí con las mismas expresiones (bp_i60_saltar termina donde
 * terminaría scan_skip_val); la parte final (MediaBox, Rotate, Resources y registros) es copia
 * literal de la de K0 y lee los mismos bytes con las mismas funciones.
 * Lo comprueba ../../banco/prueba_i60.c (PC): diferencial objeto a objeto y índice completo. */
#ifndef BP_I60_INC
#define BP_I60_INC

#define BP_I60_RARO ((size_t)-1)

static inline bool bp_i60_ws(uint8_t c) { return (k_pdf_cls[c] & BP_CC_WS) != 0; }
static inline bool bp_i60_sep(uint8_t c) { return (k_pdf_cls[c] & BP_CC_SEP) != 0; }
static inline bool bp_i60_dig(uint8_t c) { return (k_pdf_cls[c] & BP_CC_DIG) != 0; }

/* Salta un valor corriente que empieza en p (ni blanco ni '%'), terminando donde terminaría
 * scan_skip_val de K0. BP_I60_RARO ante cualquier otra cosa (cadena, hexadecimal,
 * diccionario, lista anidada, comentario), sin haber decidido nada. */
static size_t bp_i60_saltar(const uint8_t *buf, size_t len, size_t p) {
    if (p >= len) return BP_I60_RARO;
    uint8_t c = buf[p];
    if (c == '/') {
        p++;
        while (p < len && !bp_i60_sep(buf[p])) p++;
        return p;
    }
    if (!(k_pdf_cls[c] & BP_CC_DEL) && !(k_pdf_cls[c] & BP_CC_WS)) {
        /* Número, booleano, null o N G R: la misma búsqueda de referencia que K0. */
        p++;
        while (p < len && !bp_i60_sep(buf[p])) p++;
        if (bp_i60_dig(c)) {
            size_t look = p;
            while (look < len && bp_i60_ws(buf[look])) look++;
            if (look < len && buf[look] == '%') return BP_I60_RARO;
            if (look < len && bp_i60_dig(buf[look])) {
                while (look < len && bp_i60_dig(buf[look])) look++;
                if (look >= len || bp_i60_sep(buf[look])) {
                    while (look < len && bp_i60_ws(buf[look])) look++;
                    if (look < len && buf[look] == '%') return BP_I60_RARO;
                    if (look < len && buf[look] == 'R' && (look + 1 >= len || bp_i60_sep(buf[look + 1])))
                        p = look + 1;
                }
            }
        }
        return p;
    }
    if (c == '[') {
        /* Lista plana de nombres y números (MediaBox): K0 la recorre igual, sin mirar dentro. */
        p++;
        for (;;) {
            while (p < len && bp_i60_ws(buf[p])) p++;
            if (p >= len) return BP_I60_RARO;
            c = buf[p];
            if (c == ']') return p + 1;
            if (c == '/') {
                p++;
                while (p < len && !bp_i60_sep(buf[p])) p++;
                continue;
            }
            if (k_pdf_cls[c] & BP_CC_DEL) return BP_I60_RARO;
            p++;
            while (p < len && !bp_i60_sep(buf[p])) p++;
        }
    }
    return BP_I60_RARO;
}

/* true: ha hecho exactamente lo que habría hecho scan_page_or_pages_dict(ctx, tid, w, obj_num,
 * buf, len, pos). false: no ha tocado nada; el llamador usa el analizador general. */
static bool bp_i60_nodo(pt_scan_ctx *ctx, int tid, pt_worker_out *w, int obj_num, const uint8_t *buf,
                        size_t len, size_t pos) {
    while (pos < len && bp_i60_ws(buf[pos])) pos++;
    if (pos < len && buf[pos] == '%') return false;
    if (pos + 1 >= len || buf[pos] != '<' || buf[pos + 1] != '<') return true; /* K0: nada */
    pos += 2;

    int kind = 0; /* 1 = Pages */
    int32_t kids_stack[64];
    int32_t *local_kids = kids_stack;
    int lk_len = 0;
    int lk_cap = 64;
    const int xref_cap = ctx->doc->xref_cap;
#ifdef KRIPTA_K3
    int k3_count = -1;
#endif
    size_t mb_pos = 0, rot_pos = 0, res_pos = 0;
    bool ok = false;

    for (;;) {
        while (pos < len && bp_i60_ws(buf[pos])) pos++;
        if (pos >= len || buf[pos] == '%') goto raro;
        if (pos + 1 < len && buf[pos] == '>' && buf[pos + 1] == '>') break;
        if (buf[pos] != '/') goto raro;
        const size_t ks = pos + 1;
        size_t kp = ks;
        while (kp < len && !bp_i60_sep(buf[kp])) {
            if (buf[kp] == '#') goto raro;
            kp++;
        }
        const uint8_t *k = buf + ks;
        const size_t klen = kp - ks;
        pos = kp;
        while (pos < len && bp_i60_ws(buf[pos])) pos++;
        if (pos >= len || buf[pos] == '%') goto raro;

        if (klen == 4 && memcmp(k, "Type", 4) == 0) {
            if (buf[pos] != '/') goto raro;
            const size_t vs = pos + 1;
            size_t vp = vs;
            while (vp < len && !bp_i60_sep(buf[vp])) {
                if (buf[vp] == '#') goto raro;
                vp++;
            }
            const size_t vlen = vp - vs;
            if (vlen == 5 && memcmp(buf + vs, "Pages", 5) == 0) {
                kind = 1;
                pos = vp;
            } else if (vlen == 4 && memcmp(buf + vs, "Page", 4) == 0) {
                ctx->nodes[obj_num] = pt_make_leaf_page(false); /* K0: hoja y fin */
                ok = true;
                goto fin;
            } else {
                ok = true; /* K0: ni /Pages ni /Page, sin efecto */
                goto fin;
            }
        } else if (klen == 4 && memcmp(k, "Kids", 4) == 0) {
            if (buf[pos] != '[') goto raro; /* /Kids indirecto u otra cosa: analizador general */
            pos++;
            for (;;) {
                while (pos < len && bp_i60_ws(buf[pos])) pos++;
                if (pos >= len || buf[pos] == '%') goto raro;
                if (buf[pos] == ']') {
                    pos++;
                    break;
                }
                /* Solo la forma rápida de K0: <=9 cifras, blanco, cifras, blanco, R. */
                size_t p2 = pos;
                if (!bp_i60_dig(buf[p2])) goto raro;
                uint64_t rn = 0;
                while (p2 < len && bp_i60_dig(buf[p2])) rn = rn * 10u + (uint64_t)(buf[p2++] - '0');
                if (!(p2 - pos <= 9 && p2 < len && bp_i60_ws(buf[p2]))) goto raro;
                while (p2 < len && bp_i60_ws(buf[p2])) p2++;
                if (!(p2 < len && bp_i60_dig(buf[p2]))) goto raro;
                while (p2 < len && bp_i60_dig(buf[p2])) p2++;
                if (!(p2 < len && bp_i60_ws(buf[p2]))) goto raro;
                while (p2 < len && bp_i60_ws(buf[p2])) p2++;
                if (!(p2 < len && buf[p2] == 'R' && (p2 + 1 >= len || bp_i60_sep(buf[p2 + 1])))) goto raro;
                pos = p2 + 1;
                if (rn > 0 && rn < (uint64_t)xref_cap)
                    worker_push_kid(w, &local_kids, &lk_len, &lk_cap, (int32_t)rn);
            }
#ifdef KRIPTA_K3
        } else if (klen == 5 && memcmp(k, "Count", 5) == 0) {
            const size_t before = pos;
            size_t q = bp_i60_saltar(buf, len, pos);
            if (q == BP_I60_RARO) goto raro;
            if (ctx->k3_rank) k3_count = k3_count == -1 ? k3_direct_count(buf + before, buf + q) : 0;
            if (q == before) q++;
            pos = q;
#endif
        } else {
            if (klen == 8 && memcmp(k, "MediaBox", 8) == 0) mb_pos = pos;
            else if (klen == 6 && memcmp(k, "Rotate", 6) == 0) rot_pos = pos;
            else if (klen == 9 && memcmp(k, "Resources", 9) == 0) res_pos = pos;
            const size_t before = pos;
            size_t q = bp_i60_saltar(buf, len, pos);
            if (q == BP_I60_RARO) goto raro;
            if (q == before) q++;
            pos = q;
        }
    }

    /* Desde aquí, copia literal de la parte final de scan_page_or_pages_dict (K0). */
    if (kind == 0 && obj_num == ctx->doc->pages_root_obj_num && lk_len > 0) {
        kind = 1;
    }

    if (kind == 1) {
        bool has_mb = false;
        double mb[4] = {0, 0, 0, 0};
        if (mb_pos > 0 && mb_pos < len && buf[mb_pos] == '[') {
            size_t mp = mb_pos + 1;
            bool okb = true;
            for (int i = 0; i < 4; i++) {
                skip_ws_comments(buf, len, &mp);
                size_t before = mp;
                mb[i] = safe_parse_double(buf, len, &mp);
                if (mp == before) { okb = false; break; }
            }
            skip_ws_comments(buf, len, &mp);
            if (okb && mp < len && buf[mp] == ']') {
                has_mb = true;
            }
        }

        bool has_rot = false;
        int32_t rot = 0;
        if (rot_pos > 0 && rot_pos < len) {
            size_t rp = rot_pos;
            int64_t rn = 0, rg = 0;
            bool is_ref = false;
            if (parse_uint_token(buf, len, &rp, &rn)) {
                skip_ws_comments(buf, len, &rp);
                if (parse_uint_token(buf, len, &rp, &rg)) {
                    skip_ws_comments(buf, len, &rp);
                    if (rp < len && buf[rp] == 'R' && (rp + 1 >= len || is_pdf_sep(buf[rp + 1]))) {
                        is_ref = true;
                    }
                }
            }
            if (!is_ref) {
                rp = rot_pos;
                double rv = safe_parse_double(buf, len, &rp);
                if (rp > rot_pos) {
                    rot = (int32_t)rv;
                    has_rot = true;
                }
            }
        }

        bool has_res = false;
        int32_t res_obj = -1;
        if (res_pos > 0 && res_pos < len) {
            size_t sp2 = res_pos;
            int64_t ref_n = 0, ref_g = 0;
            bool is_ref = false;
            if (parse_uint_token(buf, len, &sp2, &ref_n)) {
                skip_ws_comments(buf, len, &sp2);
                if (parse_uint_token(buf, len, &sp2, &ref_g)) {
                    skip_ws_comments(buf, len, &sp2);
                    if (sp2 < len && buf[sp2] == 'R' && (sp2 + 1 >= len || is_pdf_sep(buf[sp2 + 1]))) {
                        is_ref = true;
                    }
                }
            }
            has_res = true;
            if (is_ref) res_obj = (int32_t)ref_n;
        }

        uint8_t attr = 0;
        if (has_mb)  attr |= PT_ATTR_MB;
        if (has_rot) attr |= PT_ATTR_ROT;
        if (has_res) attr |= PT_ATTR_RES;

#ifdef KRIPTA_K3
        k3_propose(ctx, w, obj_num, k3_count, attr);
#endif
        if (lk_len <= 1) {
            ctx->nodes[obj_num] = pt_make_pages_01(lk_len, lk_len ? local_kids[0] : 0, attr, false);
        } else if (lk_len == 2) {
            ctx->nodes[obj_num] = pt_make_pages_2(local_kids[0], local_kids[1], attr);
        } else if (lk_len <= 0x01FFFFFF) {
            if (worker_grow_kids_pool(w, lk_len) && w->kids_len <= 0x0FFFFFFF) {
                ctx->nodes[obj_num] = pt_make_pages_pool(tid, lk_len, w->kids_len, attr);
                memcpy(w->kids_pool + w->kids_len, local_kids, (size_t)lk_len * sizeof(int32_t));
                w->kids_len += lk_len;
            }
        }

        if (has_mb) {
            if (w->mb_len == w->mb_cap) {
                w->mb_cap = w->mb_cap ? w->mb_cap * 2 : 64;
                w->mbs = (mb_rec *)realloc(w->mbs, (size_t)w->mb_cap * sizeof(mb_rec));
            }
            if (w->mbs) {
                w->mbs[w->mb_len].obj_num = obj_num;
                memcpy(w->mbs[w->mb_len].rect, mb, sizeof(mb));
                w->mb_len++;
            }
        }
        if (has_rot) {
            if (w->rot_len == w->rot_cap) {
                w->rot_cap = w->rot_cap ? w->rot_cap * 2 : 64;
                w->rots = (rot_rec *)realloc(w->rots, (size_t)w->rot_cap * sizeof(rot_rec));
            }
            if (w->rots) {
                w->rots[w->rot_len].obj_num = obj_num;
                w->rots[w->rot_len].rot = rot;
                w->rot_len++;
            }
        }
        if (has_res) {
            if (w->res_len == w->res_cap) {
                w->res_cap = w->res_cap ? w->res_cap * 2 : 64;
                w->ress = (res_rec *)realloc(w->ress, (size_t)w->res_cap * sizeof(res_rec));
            }
            if (w->ress) {
                w->ress[w->res_len].obj_num = obj_num;
                w->ress[w->res_len].res_obj = res_obj;
                w->res_len++;
            }
        }
    }
    ok = true;
    goto fin;
raro:
    ok = false;
fin:
    if (lk_cap > 64) free(local_kids);
    return ok;
}

#endif /* BP_I60_INC */
