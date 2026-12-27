/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del fichero que encoge mientras está abierto (Kripta Studios): otro programa lo guarda encima o lo vuelve a
 * descargar. Cada llamada da error, o la página de siempre si el sistema no deja acortarlo (Windows), y no se cierra
 * el proceso. Si vuelve a tener su tamaño y lo mismo dentro, sale otra vez. Sale con 0 si todo va bien. */
#include "prueba.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

enum { LADO = 64, PAGINAS = 40, GRANDE = 9 << 20 };
static const char fichero[] = "kripta_fichero_cortado.pdf";

static bool acortar(long n) {
#ifdef _WIN32
    int fd = -1;
    if (_sopen_s(&fd, fichero, _O_RDWR | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0) return false;
    const bool ok = _chsize_s(fd, n) == 0;
    _close(fd);
    return ok;
#else
    return truncate(fichero, n) == 0;
#endif
}

/* La página i, con un cuadro que crece con i. Detrás de la primera, `relleno` bytes que nadie usa. */
static pdf hacer(size_t relleno) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 4, 2);
    uint8_t *r = (uint8_t *)calloc(relleno + 1, 1);
    if (!r) exit(2);
    pdf_flujo(&p, r, relleno, "%s", "");
    free(r);
    for (int i = 0; i < PAGINAS; i++) {
        char c[64];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents %d 0 R >>", 5 + 2 * i);
        snprintf(c, sizeof(c), "0.2 g 5 5 %d 40 re f", 5 + i);
        pdf_contenido(&p, c);
    }
    pdf_acabar(&p);
    return p;
}

static void escribir(const pdf *p) {
    FILE *f = fopen(fichero, "wb");
    COMPROBAR(f && fwrite(p->t.b, 1, p->t.n, f) == p->t.n, "no se puede escribir %s", fichero);
    if (f) fclose(f);
}

static void probar(const char *caso, size_t relleno, long queda) {
    static uint8_t bien[4 * LADO * LADO], px[4 * LADO * LADO];
    pdf p = hacer(relleno);
    bp_doc *m = pdf_abrir(&p);
    escribir(&p);
    char err[256] = "";
    bp_doc *d = bp_open_file(fichero, err, sizeof(err));
    COMPROBAR(d, "%s: no se abre: %s", caso, err);
    if (d) {
        dibujar(m, 0, LADO, LADO, 1, bien);
        dibujar(d, 0, LADO, LADO, 1, px);
        COMPROBAR(memcmp(bien, px, sizeof(px)) == 0, "%s: antes de acortarlo, otra página", caso);
        const bool cortado = acortar(queda);
        const bool vale = !cortado;
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        for (int hilos = 1; hilos <= 4; hilos += 3) {
            for (int i = 0; i < PAGINAS; i += 13) {
                o.num_threads = hilos;
                const int r = bp_render_page(d, i, LADO, LADO, &o, px);
                COMPROBAR((r == 0) == vale, "%s: página %d, %d hilos: %d", caso, i + 1, hilos, r);
                if (r != 0) continue;
                dibujar(m, i, LADO, LADO, 1, bien);
                COMPROBAR(memcmp(bien, px, sizeof(px)) == 0, "%s: página %d, otra", caso, i + 1);
            }
        }
        bp_page_box caja;
        COMPROBAR((bp_page_info(d, PAGINAS - 1, &caja) == 0) == vale, "%s: bp_page_info", caso);
        bp_text_span *t = NULL;
        int n = 0;
        const int rt = bp_extract_text(d, 1, &t, &n);
        COMPROBAR((rt == 0) == vale, "%s: bp_extract_text", caso);
        if (rt == 0) bp_free_text_spans(t, n);
        bp_outline_item *s = NULL;
        n = 0;
        const int r = bp_get_outlines(d, &s, &n, 10);
        COMPROBAR(vale || r != 0, "%s: bp_get_outlines", caso);
        if (r == 0) bp_free_outlines(s, n);
        bp_trim_caches(d);
        if (cortado) {
            FILE *f = fopen(fichero, "r+b");
            COMPROBAR(f && fwrite(p.t.b, 1, p.t.n, f) == p.t.n, "%s: no se puede reponer", caso);
            if (f) fclose(f);
            dibujar(m, 20, LADO, LADO, 1, bien);
            dibujar(d, 20, LADO, LADO, 1, px);
            COMPROBAR(memcmp(bien, px, sizeof(px)) == 0, "%s: repuesto, otra página", caso);
        }
        bp_close(d);
    }
    bp_close(m);
    pdf_liberar(&p);
    remove(fichero);
}

int main(void) {
    probar("pequeño, a la mitad", 1000, 2000);
    probar("pequeño, vacío", 1000, 0);
    probar("grande, a la mitad", GRANDE, GRANDE / 2);
    probar("grande, vacío", GRANDE, 0);
    return resultado("fichero_cortado");
}
