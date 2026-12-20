/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_COUNT (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q2.md §4). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_pdf.c lo incluye solo con KRIPTA_Q1_COUNT y KRIPTA_K3.
 *
 * K3 ya usa /Count como pista: cada nodo /Pages se coloca en el rango N - Count (k3_propose) y, tras
 * el barrido, k3_check lanza un hilo por trabajador y recorre las N posiciones leyendo al azar el
 * nodo, el tipo del último hijo y el tipo de cada hoja para demostrar que los /Count cuadran con
 * los hijos reales. Q1_COUNT da por buenos los /Count igual que K3 (cada nodo se coloca donde dice
 * su /Count, sin bajar por sus subárboles), pero hace la demostración sin esa pasada:
 *
 *   - durante el barrido (que ya lee cada nodo), cada nodo X con rango i y k hijos apunta, en
 *     tablas propias, lo que su /Count promete: su último hijo T está en el rango i + k - 1
 *     (cola[i + k - 1] = T, por CAS: dos promesas al mismo sitio = mentira), sus hojas ocupan
 *     i .. i + k - 2 (se escriben ya en la lista de páginas) y cada hoja se marca en un mapa de
 *     bits; cada página que el barrido encuentra se marca en otro mapa;
 *   - los nodos con i + k = N (el final de la cadena) se apartan (como mucho 2) y se resuelven al
 *     final, leyendo sus hijos;
 *   - al terminar, una pasada lineal y sin hilos comprueba: cola[j] = rango[j] para todo j > 0
 *     (todo nodo colocado es exactamente el último hijo del anterior, y nadie apunta a un sitio
 *     vacío), cola[0] vacía, tantos nodos apuntados como propuestos, y hojas ⊆ páginas.
 *
 * Eso implica las condiciones de k3_check (raíz en 0, cadena de rangos estrictamente creciente que
 * parte [0, N) en tramos contiguos de hojas, cada hoja de tipo página, cada rango ocupado solo por
 * su nodo), así que la lista es la misma que daría K3 y, por tanto, la del recorrido de K0. Si
 * algo no cuadra (un /Count que miente, un nodo sin /Count, una hoja que no es página, memoria
 * insuficiente...), q1c_verificar devuelve false y se sigue por k3_check y, si también falla, por
 * el recorrido completo de K0: nunca se confía a ciegas y nunca se falla por ello. */
#ifndef KRIPTA_Q1_COUNT_INC
#define KRIPTA_Q1_COUNT_INC

#if defined(KRIPTA_K3) /* sin K3 (p. ej. sin libdeflate) Q1_COUNT no hace nada */

static void q1c_liberar(pt_scan_ctx *ctx) {
    free((void *)ctx->q1c_cola);
    free((void *)ctx->q1c_hoja);
    free((void *)ctx->q1c_pag);
    free(ctx->q1c_pags);   /* NULL si ya pasó a ser page_objs */
    ctx->q1c_cola = NULL;
    ctx->q1c_hoja = NULL;
    ctx->q1c_pag = NULL;
    ctx->q1c_pags = NULL;
}

static void q1c_reservar(pt_scan_ctx *ctx) {
    const int n = ctx->doc->page_count, cap = ctx->doc->xref_cap;
    if (n < 2 || cap <= 0) return;
    const size_t palabras = ((size_t)cap + 63u) / 64u;
    ctx->q1c_cola = (_Atomic uint32_t *)calloc((size_t)n, sizeof(uint32_t));
    ctx->q1c_hoja = (_Atomic uint64_t *)calloc(palabras, sizeof(uint64_t));
    ctx->q1c_pag = (_Atomic uint64_t *)calloc(palabras, sizeof(uint64_t));
    ctx->q1c_pags = (int *)malloc((size_t)n * sizeof(int));
    ctx->q1c_base = ctx->q1c_pags;
    if (!ctx->q1c_cola || !ctx->q1c_hoja || !ctx->q1c_pag || !ctx->q1c_pags) {
        q1c_liberar(ctx);
        ctx->q1c_base = NULL;
        return;
    }
    atomic_init(&ctx->q1c_malo, 0);
    atomic_init(&ctx->q1c_nf, 0);
}

static inline void q1c_bit(_Atomic uint64_t *mapa, int obj) {
    atomic_fetch_or_explicit(&mapa[(unsigned)obj >> 6], UINT64_C(1) << ((unsigned)obj & 63u), memory_order_relaxed);
}

static inline bool q1c_tiene(const _Atomic uint64_t *mapa, int obj) {
    return (atomic_load_explicit(&mapa[(unsigned)obj >> 6], memory_order_relaxed) >> ((unsigned)obj & 63u)) & 1u;
}

/* Página encontrada por el barrido (su entrada de la XRef ya se comprobó). */
static inline void q1c_pagina(pt_scan_ctx *ctx, int obj) {
    if (ctx->q1c_pag && obj > 0 && obj < ctx->doc->xref_cap) q1c_bit(ctx->q1c_pag, obj);
}

/* Nodo /Pages recién guardado en ctx->nodes, con su /Count (count) y sus hijos. */
static void q1c_nodo(pt_scan_ctx *ctx, pt_worker_out *w, int obj, int count, const int32_t *kids, int k) {
    if (!ctx->q1c_cola || w->k3_reject || atomic_load_explicit(&ctx->q1c_malo, memory_order_relaxed)) return;
    const int n = ctx->doc->page_count;
    if (count < 1 || count > n || k < 1 || pt_node_kind(ctx->nodes[obj]) != 1 || pt_node_klen(ctx->nodes[obj]) != k) {
        atomic_store_explicit(&ctx->q1c_malo, 1, memory_order_relaxed);
        return;
    }
    const int i = n - count;
    if ((int64_t)i + k == (int64_t)n) {
        const int f = atomic_fetch_add_explicit(&ctx->q1c_nf, 1, memory_order_relaxed);
        if (f >= 2) {
            atomic_store_explicit(&ctx->q1c_malo, 1, memory_order_relaxed);
            return;
        }
        ctx->q1c_f_obj[f] = obj;
        ctx->q1c_f_rango[f] = i;
    } else if ((int64_t)i + k < (int64_t)n && k >= 2) {
        uint32_t vacio = 0;
        if (!atomic_compare_exchange_strong_explicit(&ctx->q1c_cola[i + k - 1], &vacio, (uint32_t)kids[k - 1],
                                                     memory_order_relaxed, memory_order_relaxed)) {
            atomic_store_explicit(&ctx->q1c_malo, 1, memory_order_relaxed);
            return;
        }
        for (int j = 0; j < k - 1; j++) {
            ctx->q1c_pags[i + j] = kids[j];
            q1c_bit(ctx->q1c_hoja, kids[j]);
        }
    } else {
        atomic_store_explicit(&ctx->q1c_malo, 1, memory_order_relaxed);
        return;
    }
    w->q1c_marcados++;   /* por trabajador: un atómico compartido por nodo costaba más que lo ahorrado */
}

/* Tras el barrido (los hilos ya se unieron), con k3_index ya comprobado: raíz en el rango 0, ningún
 * k3_reject y starts >= num_workers. pages debe ser la lista que se escribió en el barrido. */
static bool q1c_verificar(pt_scan_ctx *ctx, int *pages) {
    if (!ctx->q1c_cola || !pages || pages != ctx->q1c_base) return false;
    if (atomic_load(&ctx->q1c_malo)) return false;
    const int n = ctx->doc->page_count, cap = ctx->doc->xref_cap;
    for (int t = 0; t < ctx->num_workers; t++)
        if (ctx->workers[t].q1c_marcados != ctx->workers[t].k3_starts) return false;
    const int nf = atomic_load(&ctx->q1c_nf);
    if (nf == 1) {
        /* Último nodo: todos sus hijos son hojas y llegan justo a N. */
        const int x = ctx->q1c_f_obj[0], i = ctx->q1c_f_rango[0];
        const uint64_t v = ctx->nodes[x];
        const int k = pt_node_klen(v);
        if (pt_node_kind(v) != 1 || k < 1 || (int64_t)i + k != (int64_t)n) return false;
        for (int j = 0; j < k; j++) {
            const int c = pt_node_kid(ctx, v, j);
            if (c < 1 || c >= cap) return false;
            pages[i + j] = c;
            q1c_bit(ctx->q1c_hoja, c);
        }
    } else if (nf == 2) {
        /* X termina en T, que es el último nodo, en el rango N - 1, con una sola hoja. */
        int a = -1;
        for (int q = 0; q < 2 && a < 0; q++) {
            const uint64_t vx = ctx->nodes[ctx->q1c_f_obj[q]];
            const int kx = pt_node_klen(vx);
            if (pt_node_kind(vx) == 1 && kx >= 2 && pt_node_kid(ctx, vx, kx - 1) == ctx->q1c_f_obj[1 - q]) a = q;
        }
        if (a < 0) return false;
        const int x = ctx->q1c_f_obj[a], ix = ctx->q1c_f_rango[a];
        const int t = ctx->q1c_f_obj[1 - a], it = ctx->q1c_f_rango[1 - a];
        const uint64_t vx = ctx->nodes[x], vt = ctx->nodes[t];
        const int kx = pt_node_klen(vx);
        if (it != n - 1 || (int64_t)ix + kx != (int64_t)n || pt_node_kind(vt) != 1 || pt_node_klen(vt) != 1) return false;
        if ((int)(k3_get(ctx, n - 1) & K3_ID) != t) return false;
        const int c = pt_node_kid(ctx, vt, 0);
        if (c < 1 || c >= cap) return false;
        pages[n - 1] = c;
        q1c_bit(ctx->q1c_hoja, c);
        for (int j = 0; j < kx - 1; j++) {
            const int h = pt_node_kid(ctx, vx, j);
            if (h < 1 || h >= cap) return false;
            pages[ix + j] = h;
            q1c_bit(ctx->q1c_hoja, h);
        }
    } else {
        return false;
    }
    /* Enlaces de la cadena: cada nodo colocado (salvo la raíz) es el último hijo del anterior. */
    if (atomic_load_explicit(&ctx->q1c_cola[0], memory_order_relaxed)) return false;
    for (int j = 1; j < n; j++) {
        const uint32_t r = k3_get(ctx, j) & K3_ID;
        const uint32_t e = atomic_load_explicit(&ctx->q1c_cola[j], memory_order_relaxed);
        if (e) {
            if (r != e) return false;
        } else if (r && !(j == n - 1 && nf == 2)) {
            return false;
        }
    }
    /* Hojas ⊆ páginas encontradas por el barrido (tipo 2 en ctx->nodes). */
    const size_t palabras = ((size_t)cap + 63u) / 64u;
    for (size_t q = 0; q < palabras; q++) {
        if (atomic_load_explicit(&ctx->q1c_hoja[q], memory_order_relaxed) &
            ~atomic_load_explicit(&ctx->q1c_pag[q], memory_order_relaxed))
            return false;
    }
    return true;
}

#endif /* KRIPTA_K3 */
#endif
