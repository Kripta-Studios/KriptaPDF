/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_PSMEM (Kripta Studios, 2026-12-19). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/funciones/bp_ps.c lo incluye solo con KRIPTA_Q1_PSMEM.
 * Memoria del AST de los programas de tipo 4 grandes (Q1_PSM_MIN_PROG <= len <= Q1_PSM_MAX_PROG, con scr vacía). La
 * pila de trabajo del analizador (scr) se reserva una vez, como un trozo de la arena con sitio para len + 2 nodos.
 * Cada nodo apilado consume al menos un byte del programa, así que ps_scr_push no la hace crecer nunca, y las páginas
 * que no se tocan no cuestan. Al cerrar el procedimiento raíz, el trozo pasa a la arena tal cual: sus nodos son los del
 * raíz desde la posición 0 y no hay copia. El AST es el mismo; solo cambia dónde vive. Si la reserva falla, scr crece
 * por realloc y los nodos del raíz se copian a la arena, como en los programas pequeños. */
#ifndef KRIPTA_Q1_PS_INC
#define KRIPTA_Q1_PS_INC

#define Q1_PSM_MIN_PROG 65536u
#define Q1_PSM_MAX_PROG (8u * 1024u * 1024u)
typedef struct q1_psm_estado {
    int activo;
    ps_ast_chunk *trozo;   /* el de scr mientras no pase a la arena */
} q1_psm_estado;
static _Thread_local q1_psm_estado q1_psm;

/* En el '}' del procedimiento raíz (depth 0, base 0). true si ha entregado el trozo. */
static bool q1_psm_entregar(ps_ast_node *out_proc, ps_ast_arena *arena, ps_ast_scratch *scr) {
    ps_ast_chunk *t = q1_psm.trozo;
    if (!t || scr->items != t->data) return false;
    int count = scr->len;
    t->used = count;
    t->cap = count;          /* la arena no reparte nada más de este trozo */
    t->next = arena->head;
    arena->head = t;
    if (count > 0) {
        out_proc->u.items = t->data;
        out_proc->len = count;
    }
    q1_psm.trozo = NULL;
    scr->items = NULL;
    scr->len = 0;
    scr->cap = 0;
    return true;
}

#endif
