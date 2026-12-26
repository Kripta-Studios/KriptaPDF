/* SPDX-License-Identifier: AGPL-3.0-only */
#include "kripta_profile.h" /* KX: perfil por host (Kripta Studios, 2026-12-18) */
/* Filtros de los flujos (Flate, LZW, ASCII85, ASCIIHex, RunLength, CCITTFax, JBIG2 y predictores) y pintado de los
 * XObject de imagen. Lo que se lee es hostil: toda salida lleva un tope y un flujo roto da lo que se haya podido decodificar
 * o nada. Una imagen gigante sin máscara se decodifica y se suma por filas sin guardarla entera
 * (bp_render_giant_streaming y bp_render_giant_par_flate); las demás se decodifican enteras y se muestrean por
 * franjas en hilos.
 * Contribución de optimización de Kripta Studios, 2026-12-18: OF1_LD, K25, K40 y G60 (kripta_profile.h). */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "bp_internal.h"
#include "bp_par_flate.h"
#include "bp_fax.h"
#include <fcntl.h>
#include <unistd.h>

#include "kripta_inflado.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "../third_party/stb_image.h"
#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
#include <libdeflate.h> /* OF1_LD: FlateDecode de una pasada */
#endif

/* ==================== Flate Decompression ==================== */

static int bp_flate_run(const uint8_t *src, size_t src_len, int window_bits,
                        uint8_t **dst_out, size_t *dst_len_out, size_t tope) {
    bp_zstream zs;
    memset(&zs, 0, sizeof(zs));

    int init_rc = (window_bits == 0) ? bp_inflateInit(&zs) : bp_inflateInit2(&zs, window_bits);
    if (init_rc != Z_OK) return -1;

    size_t cap = 4096;
    if (src_len > 1024) {
        size_t est = src_len <= (SIZE_MAX / 4) ? src_len * 4 : SIZE_MAX;
        cap = est < (16ULL * 1024ULL * 1024ULL) ? est : (16ULL * 1024ULL * 1024ULL);
        if (cap < 4096) cap = 4096;
    }
    if (cap > tope) cap = tope > 0 ? tope : 1;

    uint8_t *dst = (uint8_t *)malloc(cap);
    if (!dst) {
        bp_inflateEnd(&zs);
        return -1;
    }

    size_t in_pos = 0;
    size_t out_pos = 0;
    int status = 0;

    for (;;) {
        if (zs.avail_in == 0 && in_pos < src_len) {
            size_t rem = src_len - in_pos;
            uint32_t chunk = rem > 0x40000000u ? 0x40000000u : (uint32_t)rem;
            zs.next_in = (Bytef *)(uintptr_t)(src + in_pos);
            zs.avail_in = chunk;
            in_pos += chunk;
        }

        if (out_pos == cap) {
            if (cap >= tope || cap > SIZE_MAX / 2) { /* más de lo que cabe: el flujo no se usa */
                status = -3;
                break;
            }
            size_t new_cap = cap * 2 < tope ? cap * 2 : tope;
            uint8_t *ndst = (uint8_t *)realloc(dst, new_cap);
            if (!ndst) {
                status = -1;
                break;
            }
            dst = ndst;
            cap = new_cap;
        }

        size_t out_rem = cap - out_pos;
        uint32_t out_chunk = out_rem > 0x40000000u ? 0x40000000u : (uint32_t)out_rem;
        zs.next_out = (Bytef *)(dst + out_pos);
        zs.avail_out = out_chunk;

        int ret = bp_inflate(&zs, Z_NO_FLUSH);
        out_pos += (size_t)(out_chunk - zs.avail_out);

        if (ret == Z_STREAM_END) {
            status = 0;
            break;
        }
        if (ret == Z_OK) {
            if (zs.avail_out == 0) continue;
            if (in_pos < src_len) continue;
            /* All input consumed without Z_STREAM_END */
            status = (out_pos > 0) ? 0 : -1;
            break;
        }
        if (ret == Z_BUF_ERROR) {
            if (zs.avail_out == 0) continue;
            if (in_pos < src_len) continue;
            /* Truncated stream recovery if we produced bytes */
            status = (out_pos > 0) ? 0 : -1;
            break;
        }
        if (ret == Z_DATA_ERROR) {
            /* Return -2 to signal caller to retry raw deflate when window_bits==0 */
            status = (window_bits == 0 && out_pos == 0) ? -2 : (out_pos > 0 ? 0 : -1);
            break;
        }
        status = -1;
        break;
    }

    bp_inflateEnd(&zs);
    if (status != 0) {
        free(dst);
        return status;
    }
    *dst_out = dst;
    *dst_len_out = out_pos;
    return 0;
}

#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
/* Devuelve 0 con *dst_out y *dst_len_out si libdeflate descomprime el flujo zlib ENTERO; 2 si pasa de tope bytes; 1
 * si no aplica o falla (el llamador sigue con zlib desde el primer byte). Solo cabecera zlib válida, método 8,
 * ventana de hasta 32 KiB (la de Adobe suele ser de 4) y sin diccionario; el Adler-32 se comprueba y nunca hay salida parcial. En un flujo
 * válido zlib da los mismos bytes; los dos ignoran lo que siga al final del flujo. */
static int of1_ld_flate(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope) {
    if (src_len < 6) return 1;
    unsigned cmf = src[0], flg = src[1];
    if ((cmf & 0x0Fu) != 8u || (cmf >> 4) > 7u || ((cmf << 8) | flg) % 31u != 0u || (flg & 0x20u)) return 1;
    size_t cap = src_len <= (SIZE_MAX / 8) ? src_len * 8 : SIZE_MAX;
    if (cap < 65536) cap = 65536;
    if (cap > (64ULL << 20)) cap = (size_t)(64ULL << 20);
    if (cap > tope) cap = tope;
    struct libdeflate_decompressor *d = libdeflate_alloc_decompressor();
    if (!d) return 1;
    for (int intento = 0; intento < 8; intento++) {
        uint8_t *dst = (uint8_t *)malloc(cap);
        if (!dst) break;
        size_t usado_in = 0, usado_out = 0;
        enum libdeflate_result r = libdeflate_zlib_decompress_ex(d, src, src_len, dst, cap, &usado_in, &usado_out);
        if (r == LIBDEFLATE_SUCCESS) {
            libdeflate_free_decompressor(d);
            if (usado_out == 0) { /* salida vacía: la da zlib, con su búfer de 4096 B */
                free(dst);
                return 1;
            }
            *dst_out = dst;
            *dst_len_out = usado_out;
            return 0;
        }
        free(dst);
        if (r == LIBDEFLATE_INSUFFICIENT_SPACE && cap >= tope) { /* pasa de tope: zlib llegaría igual a él */
            libdeflate_free_decompressor(d);
            return 2;
        }
        if (r != LIBDEFLATE_INSUFFICIENT_SPACE || cap > SIZE_MAX / 4) break;
        cap = cap * 4 < tope ? cap * 4 : tope;
    }
    libdeflate_free_decompressor(d);
    return 1;
}
#endif

/* Inflado entero de src: 0, -3 si la salida pasa de tope bytes (ya se inflaron tope) o -1 si el flujo no vale. */
int bp_flate_decompress(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope) {
    if (!dst_out || !dst_len_out) return -1;
    *dst_out = NULL;
    *dst_len_out = 0;

    if (!src || src_len == 0) {
        uint8_t *empty = (uint8_t *)malloc(1);
        if (!empty) return -1;
        empty[0] = 0;
        *dst_out = empty;
        *dst_len_out = 0;
        return 0;
    }

#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
    int ld = of1_ld_flate(src, src_len, dst_out, dst_len_out, tope);
    if (ld == 0) return 0;
    if (ld == 2) return -3;
#endif
    int rc = bp_flate_run(src, src_len, 0, dst_out, dst_len_out, tope);
    if (rc == -2) {
        rc = bp_flate_run(src, src_len, -15, dst_out, dst_len_out, tope);
    }
    return rc == 0 || rc == -3 ? rc : -1;
}

/* ==================== Streaming Flate Reader ==================== */

#define BP_FLATE_IN_CHUNK (256u * 1024u)

struct bp_flate_stream {
    bp_doc *doc;
    size_t off;
    size_t len;
    size_t in_pos;
    size_t total_out;
    uint8_t *in_buf;
    bool use_pread;
    bool raw_tried;
    bool eof;
    bp_zstream zs;
    bool zs_init;
};

int64_t bp_doc_read_bytes(bp_doc *doc, uint8_t *dst, size_t want, size_t off) {
    if (!doc || !dst) return -1;
    if (off > doc->data_len) return -1;
    size_t avail = doc->data_len - off;
    if (want > avail) want = avail;
    if (want == 0) return 0;
    if (doc->owns_mmap && doc->fd >= 0) {
        int64_t r = bp_pread_fd(doc->fd, dst, want, off);
        return r < 0 ? -1 : r;
    }
    memcpy(dst, doc->data + off, want);
    return (int64_t)want;
}

bp_flate_stream *bp_flate_stream_open(bp_doc *doc, size_t off, size_t len) {
    if (!doc || off > doc->data_len || len > doc->data_len - off) return NULL;
    bp_flate_stream *fs = (bp_flate_stream *)calloc(1, sizeof(bp_flate_stream));
    if (!fs) return NULL;
    fs->doc = doc;
    fs->off = off;
    fs->len = len;
    fs->use_pread = (doc->owns_mmap && doc->fd >= 0);
    if (fs->use_pread && len > 0) {
        size_t cap = len < BP_FLATE_IN_CHUNK ? len : BP_FLATE_IN_CHUNK;
        fs->in_buf = (uint8_t *)malloc(cap);
        if (!fs->in_buf) {
            free(fs);
            return NULL;
        }
    }
    if (len == 0) {
        fs->eof = true;
        return fs;
    }
    if (bp_inflateInit(&fs->zs) != Z_OK) {
        free(fs->in_buf);
        free(fs);
        return NULL;
    }
    fs->zs_init = true;
    return fs;
}

int64_t bp_flate_stream_read(bp_flate_stream *fs, uint8_t *dst, size_t dst_cap, bool *eof_out) {
    if (eof_out) *eof_out = true;
    if (!fs || !dst || dst_cap == 0) return 0;
    if (fs->eof) {
        if (eof_out) *eof_out = true;
        return 0;
    }

    size_t produced = 0;
    while (produced < dst_cap) {
        if (fs->zs.avail_in == 0 && fs->in_pos < fs->len) {
            size_t rem = fs->len - fs->in_pos;
            if (fs->use_pread) {
                size_t chunk = rem > BP_FLATE_IN_CHUNK ? BP_FLATE_IN_CHUNK : rem;
                int64_t r = bp_pread_fd(fs->doc->fd, fs->in_buf, chunk, fs->off + fs->in_pos);
                if (r <= 0) {
                    fs->eof = true;
                    break;
                }
                fs->zs.next_in = (Bytef *)fs->in_buf;
                fs->zs.avail_in = (uInt)r;
                fs->in_pos += (size_t)r;
            } else {
                uInt chunk = rem > 0x40000000u ? 0x40000000u : (uInt)rem;
                fs->zs.next_in = (Bytef *)(uintptr_t)(fs->doc->data + fs->off + fs->in_pos);
                fs->zs.avail_in = chunk;
                fs->in_pos += chunk;
            }
        }

        size_t out_rem = dst_cap - produced;
        uInt out_chunk = out_rem > 0x40000000u ? 0x40000000u : (uInt)out_rem;
        fs->zs.next_out = (Bytef *)(dst + produced);
        fs->zs.avail_out = out_chunk;

        int ret = bp_inflate(&fs->zs, Z_NO_FLUSH);
        size_t got = (size_t)(out_chunk - fs->zs.avail_out);
        produced += got;
        fs->total_out += got;

        if (ret == Z_STREAM_END) {
            fs->eof = true;
            break;
        }
        if (ret == Z_OK) {
            if (fs->zs.avail_out == 0) continue;
            if (fs->in_pos < fs->len) continue;
            fs->eof = true;
            break;
        }
        if (ret == Z_BUF_ERROR) {
            if (fs->zs.avail_out == 0) continue;
            if (fs->in_pos < fs->len) continue;
            fs->eof = true;
            break;
        }
        if (ret == Z_DATA_ERROR && !fs->raw_tried && fs->total_out == 0) {
            bp_inflateEnd(&fs->zs);
            memset(&fs->zs, 0, sizeof(fs->zs));
            if (bp_inflateInit2(&fs->zs, -15) != Z_OK) {
                fs->zs_init = false;
                fs->eof = true;
                return -1;
            }
            fs->raw_tried = true;
            fs->in_pos = 0;
            fs->zs.avail_in = 0;
            continue;
        }
        fs->eof = true;
        if (produced == 0) return -1;
        break;
    }

    if (eof_out) *eof_out = fs->eof;
    return (int64_t)produced;
}

void bp_flate_stream_close(bp_flate_stream *fs) {
    if (!fs) return;
    if (fs->zs_init) bp_inflateEnd(&fs->zs);
    free(fs->in_buf);
    free(fs);
}

/* ==================== Other Stream Filters ==================== */

static int bp_hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint8_t *bp_decode_ascii_hex(const uint8_t *src, size_t src_len, size_t *out_len) {
    uint8_t *dst = (uint8_t *)malloc(src_len / 2 + 1);
    if (!dst) return NULL;

    size_t n = 0;
    int hi = -1;
    for (size_t i = 0; i < src_len; i++) {
        uint8_t c = src[i];
        if (c == '>') break;
        int v = bp_hex_val(c);
        if (v < 0) continue;
        if (hi < 0) {
            hi = v;
        } else {
            dst[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    if (hi >= 0) {
        dst[n++] = (uint8_t)(hi << 4);
    }
    *out_len = n;
    return dst;
}

static uint8_t *bp_decode_ascii85(const uint8_t *src, size_t src_len, size_t *out_len) {
    size_t cap = (src_len / 5 + 1) * 4 + 4;
    uint8_t *dst = (uint8_t *)malloc(cap);
    if (!dst) return NULL;

    size_t n = 0;
    uint32_t tuple[5];
    int count = 0;

    for (size_t i = 0; i < src_len; i++) {
        uint8_t c = src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0') {
            continue;
        }
        if (c == '~') break; /* fin de datos (~>) */
        if (c == 'z') {
            if (count != 0) continue;
            if (n + 4 > cap) {
                size_t ncap = cap * 2 + 4;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[n++] = 0; dst[n++] = 0; dst[n++] = 0; dst[n++] = 0;
            continue;
        }
        if (c < '!' || c > 'u') continue;
        tuple[count++] = (uint32_t)(c - '!');
        if (count == 5) {
            uint64_t val = 0;
            for (int k = 0; k < 5; k++) val = val * 85u + tuple[k];
            if (n + 4 > cap) {
                size_t ncap = cap * 2 + 4;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[n++] = (uint8_t)(val >> 24);
            dst[n++] = (uint8_t)(val >> 16);
            dst[n++] = (uint8_t)(val >> 8);
            dst[n++] = (uint8_t)(val);
            count = 0;
        }
    }

    if (count > 1) {
        for (int k = count; k < 5; k++) tuple[k] = 84u;
        uint64_t val = 0;
        for (int k = 0; k < 5; k++) val = val * 85u + tuple[k];
        if (n + 4 > cap) {
            size_t ncap = cap + 8;
            uint8_t *nd = (uint8_t *)realloc(dst, ncap);
            if (!nd) { free(dst); return NULL; }
            dst = nd; cap = ncap;
        }
        for (int k = 0; k < count - 1; k++) {
            dst[n++] = (uint8_t)(val >> (24 - k * 8));
        }
    }

    *out_len = n;
    return dst;
}

static uint8_t *bp_decode_run_length(const uint8_t *src, size_t src_len, size_t *out_len, size_t tope) {
    size_t cap = src_len * 2 + 16;
    if (cap < 256) cap = 256;
    uint8_t *dst = (uint8_t *)malloc(cap);
    if (!dst) return NULL;

    size_t n = 0;
    size_t i = 0;
    while (i < src_len) {
        uint8_t b = src[i++];
        if (b == 128) break;
        if (b < 128) {
            size_t count = (size_t)b + 1;
            if (i + count > src_len) count = src_len - i;
            if (n + count > tope) { free(dst); return NULL; }
            if (n + count > cap) {
                size_t ncap = (cap * 2 > n + count) ? cap * 2 : n + count + 256;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            memcpy(dst + n, src + i, count);
            n += count;
            i += count;
        } else {
            if (i >= src_len) break;
            uint8_t val = src[i++];
            size_t count = (size_t)(257 - b);
            if (n + count > tope) { free(dst); return NULL; }
            if (n + count > cap) {
                size_t ncap = (cap * 2 > n + count) ? cap * 2 : n + count + 256;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            memset(dst + n, val, count);
            n += count;
        }
    }
    *out_len = n;
    return dst;
}

static uint8_t *bp_decode_lzw(const uint8_t *src, size_t src_len, int early_change, size_t *out_len, size_t tope) {
    size_t cap = src_len * 3 + 256;
    if (cap < 4096) cap = 4096;
    uint8_t *dst = (uint8_t *)malloc(cap);
    if (!dst) return NULL;

    int16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4096];

    for (int i = 0; i < 256; i++) {
        prefix[i] = -1;
        suffix[i] = (uint8_t)i;
    }

    int next_code = 258;
    int code_bits = 9;
    int prev_code = -1;
    uint8_t first_char = 0;

    uint32_t bit_buf = 0;
    int bit_cnt = 0;
    size_t in_pos = 0;
    size_t out_pos = 0;

    for (;;) {
        while (bit_cnt < code_bits && in_pos < src_len) {
            bit_buf = (bit_buf << 8) | src[in_pos++];
            bit_cnt += 8;
        }
        if (bit_cnt < code_bits) break;

        int code = (int)((bit_buf >> (bit_cnt - code_bits)) & ((1u << code_bits) - 1u));
        bit_cnt -= code_bits;

        if (code == 256) {
            next_code = 258;
            code_bits = 9;
            prev_code = -1;
            continue;
        }
        if (code == 257) break;

        if (prev_code < 0) {
            if (code >= 256) break;
            if (out_pos + 1 > tope) { free(dst); return NULL; }
            if (out_pos + 1 > cap) {
                size_t ncap = cap * 2;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[out_pos++] = (uint8_t)code;
            prev_code = code;
            first_char = (uint8_t)code;
            continue;
        }

        int sp = 0;
        if (code < next_code) {
            int cur = code;
            while (cur >= 0 && sp < 4096) {
                stack[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            first_char = stack[sp - 1];
        } else if (code == next_code) {
            stack[sp++] = first_char;
            int cur = prev_code;
            while (cur >= 0 && sp < 4096) {
                stack[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            first_char = stack[sp - 1];
        } else {
            break;
        }

        if (out_pos + (size_t)sp > tope) { free(dst); return NULL; }
        if (out_pos + (size_t)sp > cap) {
            size_t ncap = cap * 2;
            while (ncap < out_pos + (size_t)sp) ncap *= 2;
            uint8_t *nd = (uint8_t *)realloc(dst, ncap);
            if (!nd) { free(dst); return NULL; }
            dst = nd; cap = ncap;
        }
        for (int k = sp - 1; k >= 0; k--) {
            dst[out_pos++] = stack[k];
        }

        if (next_code < 4096) {
            prefix[next_code] = (int16_t)prev_code;
            suffix[next_code] = first_char;
            next_code++;
            int thresh = (1 << code_bits) - (early_change ? 1 : 0);
            if (next_code >= thresh && code_bits < 12) {
                code_bits++;
            }
        }
        prev_code = code;
    }

    *out_len = out_pos;
    return dst;
}

/* ==================== Predictors (TIFF 2 & PNG 10..15) ==================== */

#include "kripta_predictor_png.inc"

static void bp_apply_tiff_row(uint8_t *row, size_t row_bytes, size_t columns, int colors, int bpc) {
    if (bpc == 8) {
        size_t stride = (size_t)colors;
        for (size_t i = stride; i < row_bytes; i++) {
            row[i] = (uint8_t)(row[i] + row[i - stride]);
        }
    } else if (bpc == 16) {
        size_t stride = (size_t)colors * 2;
        for (size_t i = stride; i + 1 < row_bytes; i += 2) {
            uint16_t cur = ((uint16_t)row[i] << 8) | row[i + 1];
            uint16_t prv = ((uint16_t)row[i - stride] << 8) | row[i - stride + 1];
            uint16_t sum = (uint16_t)(cur + prv);
            row[i] = (uint8_t)(sum >> 8);
            row[i + 1] = (uint8_t)(sum & 0xFFu);
        }
    } else if (bpc == 1 || bpc == 2 || bpc == 4) {
        uint8_t mask = (uint8_t)((1u << bpc) - 1u);
        int ppb = 8 / bpc;
        uint8_t prev[64];
        if (colors > 64) return;
        memset(prev, 0, (size_t)colors);
        size_t total_samples = columns * (size_t)colors;
        for (size_t s = 0; s < total_samples; s++) {
            size_t byte_idx = s / (size_t)ppb;
            if (byte_idx >= row_bytes) break;
            int shift = (ppb - 1 - (int)(s % (size_t)ppb)) * bpc;
            uint8_t val = (row[byte_idx] >> shift) & mask;
            size_t c = s % (size_t)colors;
            uint8_t sum = (uint8_t)((val + prev[c]) & mask);
            prev[c] = sum;
            row[byte_idx] = (uint8_t)((row[byte_idx] & ~(mask << shift)) | (sum << shift));
        }
    }
}

static uint8_t *bp_apply_predictor(uint8_t *buf, size_t *len_io, const bp_val *parms,
                                   bp_doc *doc, bp_arena *arena) {
    if (!buf || !parms || parms->type != BP_VAL_DICT) return buf;

    int predictor = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Predictor"), 1);
    if (predictor <= 1) return buf;

    int colors = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Colors"), 1);
    int bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "BitsPerComponent"), 8);
    int64_t columns = bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Columns"), 1);

    if (colors < 1 || bpc < 1 || columns < 1) return buf;
    size_t row_bits = (size_t)columns * (size_t)colors * (size_t)bpc;
    size_t row_bytes = (row_bits + 7u) / 8u;
    if (row_bytes == 0) return buf;

    size_t len = *len_io;

    if (predictor == 2) {
        size_t n_rows = len / row_bytes;
        for (size_t r = 0; r < n_rows; r++) {
            bp_apply_tiff_row(buf + r * row_bytes, row_bytes, (size_t)columns, colors, bpc);
        }
        return buf;
    }

    if (predictor >= 10) {
        size_t bpp = ((size_t)colors * (size_t)bpc + 7u) / 8u;
        if (bpp < 1) bpp = 1;
        size_t stride = row_bytes + 1;
        size_t n_rows = len / stride;
        size_t rem = len % stride;

        /* In-place unfiltering: dst offset (r * row_bytes) is always <= src offset (r * (row_bytes + 1) + 1) */
        for (size_t r = 0; r < n_rows; r++) {
            const uint8_t *src_row = buf + r * stride;
            uint8_t ftype = src_row[0];
            uint8_t *dst_row = buf + r * row_bytes;
            const uint8_t *prev = (r > 0) ? (buf + (r - 1) * row_bytes) : NULL;
            bp_png_tramo(ftype, src_row + 1, prev, dst_row, 0, row_bytes, bpp);
        }
        size_t out_len = n_rows * row_bytes;
        if (rem > 1) {
            size_t tail_bytes = rem - 1;
            const uint8_t *src_row = buf + n_rows * stride;
            uint8_t *dst_row = buf + out_len;
            const uint8_t *prev = (n_rows > 0) ? (buf + (n_rows - 1) * row_bytes) : NULL;
            bp_png_tramo(src_row[0], src_row + 1, prev, dst_row, 0, tail_bytes, bpp);
            out_len += tail_bytes;
        }
        *len_io = out_len;
        return buf;
    }

    return buf;
}

/* ==================== Stream Decoder ==================== */

static bool bp_name_eq(const bp_val *v, const char *a, const char *b) {
    if (!v || v->type != BP_VAL_NAME) return false;
    return strcmp(v->u.str.s, a) == 0 || (b && strcmp(v->u.str.s, b) == 0);
}

/* /DecodeParms de CCITTFaxDecode con los valores resueltos (bp_fax_decode lee con bp_dict_get). */
static const bp_val *bp_fax_parms(bp_doc *doc, bp_arena *arena, const bp_val *p) {
    if (!p || p->type != BP_VAL_DICT || p->u.dict.len <= 0) return p;
    bp_val *copia = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_dict_kv *kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)p->u.dict.len * sizeof(bp_dict_kv));
    if (!copia || !kvs) return p;
    *copia = *p;
    copia->u.dict.kvs = kvs;
    copia->u.dict.cap = p->u.dict.len;
    for (int i = 0; i < p->u.dict.len; i++) {
        kvs[i].key = p->u.dict.kvs[i].key;
        bp_val *rv = bp_resolve(doc, arena, p->u.dict.kvs[i].val);
        kvs[i].val = rv ? rv : p->u.dict.kvs[i].val;
    }
    return copia;
}

/* Lo que bp_decode_stream da en una página, sumando todos sus flujos (formularios, CharProcs, máscaras, patrones,
 * imágenes...): 16 veces el fichero, entre 2 y 8 GiB, unos segundos de inflado; y un flujo solo, a lo sumo 2 GiB.
 * Agotado, el flujo no se descodifica (como uno roto); el que pasa de lo que queda gasta lo que se infló. Una
 * bomba Flate de un formulario dibujado mil veces no se infla mil veces, y una de 8 GB no pasa de la memoria de la
 * arena.
 * Las imágenes Flate o sin comprimir llevan otra cuenta, siempre de 8 GiB. Una página normal puede traer muchas grandes, y
 * comprimidas ocupan muy poco: veinte de 8000 x 8000 con su /SMask son 5 GB y caben en 17 MB. Aparte, no dejan sin
 * formularios ni fuentes al resto de la página. Ahí solo va lo que cabe en las medidas de la imagen (bp_dec_cabe): lo que
 * el flujo dé de más es de la página, y una de 10 x 10 que se infla a 2 GiB la agota a la primera.
 * De una cadena de filtros se cuenta lo que da cada uno, no solo el último; y si detrás de
 * ASCIIHexDecode o de ASCII85Decode hay otro, lo que dé más de los dos: el mismo contenido no se cuenta dos veces. */
#define BP_DEC_POR_BYTE 16u
#define BP_DEC_MIN ((size_t)2 << 30)
#define BP_DEC_MAX ((size_t)8 << 30)
#define BP_DEC_FLUJO ((size_t)2 << 30)

void bp_dec_pagina(bp_doc *doc) {
    if (!doc) return;
    __atomic_store_n(&doc->dec_pagina, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&doc->dec_imagenes, 0, __ATOMIC_RELAXED);
}

/* Bytes que pueden llegar a hacer falta de la imagen de este diccionario, con el byte de predictor de cada fila y una fila
 * de más: hay quien la escribe, y no es motivo para perder la imagen si la página está agotada. */
static uint64_t bp_dec_cabe(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    const int64_t w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    const int64_t h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    const int64_t bpc = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 1);
    if (w <= 0 || h <= 0 || w > INT32_MAX || h > INT32_MAX) return 0;
    const bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
    const uint64_t comps = cs && cs->type == BP_VAL_ARRAY ? BP_CS_ESPECIAL_MAX : 4u; /* un nombre da 4 como mucho */
    const uint64_t fila = ((uint64_t)w * comps * (bpc > 8 ? 16u : 8u) + 7u) / 8u + 1u;
    return fila > BP_DEC_MAX / ((uint64_t)h + 1u) ? BP_DEC_MAX : fila * ((uint64_t)h + 1u);
}

/* Apunta n bytes descodificados: los primeros cabe a la cuenta de las imágenes, y el resto a la de la página. */
static void bp_dec_apuntar(bp_doc *doc, size_t n, uint64_t cabe) {
    const size_t suyo = (uint64_t)n < cabe ? n : (size_t)cabe;
    if (suyo > 0) __atomic_add_fetch(&doc->dec_imagenes, (int64_t)suyo, __ATOMIC_RELAXED);
    if (n > suyo) __atomic_add_fetch(&doc->dec_pagina, (int64_t)(n - suyo), __ATOMIC_RELAXED);
}

static size_t bp_dec_tope(const bp_doc *doc) {
    size_t t = doc->data_len < BP_DEC_MAX / BP_DEC_POR_BYTE ? doc->data_len * BP_DEC_POR_BYTE : BP_DEC_MAX;
    return t < BP_DEC_MIN ? BP_DEC_MIN : t;
}

/* JBIG2Decode (7.4.7; kripta_jbig2.c): la imagen de /Width x /Height del diccionario. Su trabajo se descuenta también
 * de lo que puede dar la página, tres bytes por unidad (un píxel descodificado cuesta más que un byte inflado), y no pasa
 * de lo que piden sus píxeles y sus datos con holgura: unas medidas dañadas no dejan sin nada al resto de la página. Los
 * /JBIG2Globals son otro flujo, que no puede ser JBIG2 a su vez. */
#define BP_JBIG2_BYTES 3
#define BP_JBIG2_POR_PIXEL 256 /* capas a toda página */
#define BP_JBIG2_POR_DATO 256
#define BP_JBIG2_MIN ((int64_t)1 << 26)
static uint8_t *bp_jbig2(bp_doc *doc, bp_arena *arena, const bp_val *dict, const bp_val *parms, const uint8_t *datos,
                         size_t n, size_t *out_len) {
    static _Thread_local bool dentro;
    const int64_t w = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Width") : NULL, 0);
    const int64_t h = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Height") : NULL, 0);
    if (dentro || w <= 0 || h <= 0 || w > BP_IMG_MAX_LADO || h > BP_IMG_MAX_LADO) return NULL;
    const bp_val *g = parms ? bp_dict_get_resolved(doc, arena, parms, "JBIG2Globals") : NULL;
    size_t n_glob = 0;
    dentro = true;
    uint8_t *glob = g && g->type == BP_VAL_STREAM ? bp_decode_stream(doc, arena, g, &n_glob) : NULL;
    dentro = false;
    const int64_t queda = (int64_t)bp_dec_tope(doc) - __atomic_load_n(&doc->dec_pagina, __ATOMIC_RELAXED);
    const int64_t pide = BP_JBIG2_MIN + BP_JBIG2_POR_PIXEL * w * h + BP_JBIG2_POR_DATO * (int64_t)(n + n_glob);
    const int64_t tope = pide < queda / BP_JBIG2_BYTES ? pide : queda / BP_JBIG2_BYTES;
    int64_t trabajo = tope;
    uint8_t *px = trabajo > 0 ? kripta_jbig2(datos, n, glob, n_glob, (int)w, (int)h, &trabajo) : NULL;
    free(glob);
    if (tope > 0) __atomic_add_fetch(&doc->dec_pagina, (tope - trabajo) * BP_JBIG2_BYTES, __ATOMIC_RELAXED);
    *out_len = (((size_t)w + 7u) >> 3) * (size_t)h;
    return px;
}

uint8_t *bp_decode_stream(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!doc || !stm_val || stm_val->type != BP_VAL_STREAM) return NULL;

    size_t off = stm_val->u.stream.data_off;
    size_t len = stm_val->u.stream.data_len;
    const uint8_t *mem = NULL;
    if (stm_val->u.stream.en_memoria) mem = (const uint8_t *)(uintptr_t)off;
    else if (off > doc->data_len || len > doc->data_len - off) return NULL;

    const bp_val *dict = stm_val->u.stream.dict;
    bp_val *filter_val = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
    bp_val *dp_val = dict ? bp_dict_get_resolved(doc, arena, dict, "DecodeParms") : NULL;
    if (!dp_val && dict) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    const bp_val *filters[16];
    const bp_val *parms[16];
    int n_filters = 0;

    if (filter_val) {
        if (filter_val->type == BP_VAL_NAME) {
            filters[0] = filter_val;
            parms[0] = (dp_val && dp_val->type == BP_VAL_DICT) ? dp_val : NULL;
            n_filters = 1;
        } else if (filter_val->type == BP_VAL_ARRAY) {
            for (int i = 0; i < filter_val->u.arr.len && n_filters < 16; i++) {
                bp_val *fv = bp_resolve(doc, arena, filter_val->u.arr.items[i]);
                if (!fv || fv->type != BP_VAL_NAME) continue;
                bp_val *pv = NULL;
                if (dp_val) {
                    if (dp_val->type == BP_VAL_ARRAY && i < dp_val->u.arr.len) {
                        pv = bp_resolve(doc, arena, dp_val->u.arr.items[i]);
                    } else if (dp_val->type == BP_VAL_DICT && i == 0) {
                        pv = dp_val;
                    }
                }
                filters[n_filters] = fv;
                parms[n_filters] = (pv && pv->type == BP_VAL_DICT) ? pv : NULL;
                n_filters++;
            }
        }
    }

    const bp_val *sub = dict ? bp_dict_get_resolved(doc, arena, dict, "Subtype") : NULL;
    bool imagen = sub && bp_name_eq(sub, "Image", NULL);
    for (int i = 0; i < n_filters; i++)
        imagen = imagen && (bp_name_eq(filters[i], "FlateDecode", "Fl") || bp_name_eq(filters[i], "Crypt", NULL));
    const uint64_t cabe = imagen ? bp_dec_cabe(doc, arena, dict) : 0;
    const int64_t gastado = __atomic_load_n(&doc->dec_pagina, __ATOMIC_RELAXED);
    const size_t tope_pag = bp_dec_tope(doc);
    if (gastado < 0) return NULL;
    size_t queda = (size_t)gastado < tope_pag ? tope_pag - (size_t)gastado : 0;
    if (queda == 0 && cabe == 0) return NULL;
    if (cabe > 0) { /* lo que cabe, de la cuenta de las imágenes, aunque la página esté agotada; lo de más, de la página */
        const size_t usado = (size_t)__atomic_load_n(&doc->dec_imagenes, __ATOMIC_RELAXED);
        if (usado >= BP_DEC_MAX) return NULL;
        queda += cabe < BP_DEC_MAX - usado ? (size_t)cabe : BP_DEC_MAX - usado;
    }
    const size_t tope = queda < BP_DEC_FLUJO ? queda : BP_DEC_FLUJO;
    size_t apuntado = 0; /* lo de cur que ya está en su cuenta */

    uint8_t *cur = (uint8_t *)malloc(len ? len : 1);
    if (!cur) return NULL;
    if (len > 0 && mem) {
        memcpy(cur, mem, len);
    } else if (len > 0) {
        if (doc->owns_mmap && doc->fd >= 0 && len > 1024u * 1024u) {
            if (bp_pread_fd(doc->fd, cur, len, off) != (int64_t)len) {
                free(cur);
                return NULL;
            }
        } else {
            memcpy(cur, doc->data + off, len);
        }
    }
    size_t cur_len = len;
    bool ascii = false; /* cur salió de un filtro ASCII */
    size_t debe = 0;    /* lo que dio y aún no está en la cuenta */

    for (int i = 0; i < n_filters; i++) {
        const bp_val *f = filters[i];
        const bp_val *p = parms[i];
        uint8_t *next = NULL;
        size_t next_len = 0;
        debe = ascii && apuntado < cur_len ? cur_len - apuntado : 0;

        if (bp_name_eq(f, "FlateDecode", "Fl")) {
            int rf = bp_flate_decompress(cur, cur_len, &next, &next_len, tope);
            if (rf != 0) {
                if (rf == -3) bp_dec_apuntar(doc, tope, cabe); /* el trabajo hecho */
                free(cur);
                goto roto;
            }
            free(cur);
            bp_dec_apuntar(doc, next_len, cabe);
            apuntado = SIZE_MAX;
            cur = bp_apply_predictor(next, &next_len, p, doc, arena);
            cur_len = next_len;
        } else if (bp_name_eq(f, "ASCIIHexDecode", "AHx")) {
            next = bp_decode_ascii_hex(cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            apuntado = next_len > cur_len ? next_len - cur_len : 0;
            ascii = true;
            bp_dec_apuntar(doc, apuntado, 0);
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "ASCII85Decode", "A85")) {
            next = bp_decode_ascii85(cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            apuntado = next_len > cur_len ? next_len - cur_len : 0;
            ascii = true;
            bp_dec_apuntar(doc, apuntado, 0);
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "RunLengthDecode", "RL")) {
            next = bp_decode_run_length(cur, cur_len, &next_len, tope);
            free(cur);
            if (!next) {
                __atomic_add_fetch(&doc->dec_pagina, (int64_t)tope, __ATOMIC_RELAXED);
                goto roto;
            }
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "LZWDecode", "LZW")) {
            int early = 1;
            if (p) {
                early = (int)bp_val_int(bp_dict_get_resolved(doc, arena, p, "EarlyChange"), 1);
            }
            next = bp_decode_lzw(cur, cur_len, early != 0, &next_len, tope);
            free(cur);
            if (!next) {
                __atomic_add_fetch(&doc->dec_pagina, (int64_t)tope, __ATOMIC_RELAXED);
                goto roto;
            }
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = bp_apply_predictor(next, &next_len, p, doc, arena);
            cur_len = next_len;
        } else if (bp_name_eq(f, "DCTDecode", "DCT") || bp_name_eq(f, "JPXDecode", NULL)) {
            /* Pass through JPEG and JPEG 2000 bytes untouched for bp_render_image_xobject */
            continue;
        } else if (bp_name_eq(f, "CCITTFaxDecode", "CCF")) {
            /* CCITT G3/G4 (bp_fax.c, de kret arena-5f0974a): a 1 bit por muestra, filas alineadas a byte. */
            const bp_val *rp = bp_fax_parms(doc, arena, p);
            int64_t fw = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Width") : NULL, 0);
            int64_t fh = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Height") : NULL, 0);
            if (fw <= 0) fw = bp_val_int(bp_dict_get(rp, "Columns"), 1728);
            if (fh <= 0) fh = bp_val_int(bp_dict_get(rp, "Rows"), 0);
            if (fw <= 0 || fh <= 0 || fw > (int64_t)BP_FAX_MAX_COLUMNS || fh > (int64_t)BP_FAX_MAX_ROWS) {
                free(cur);
                goto roto;
            }
            next = bp_fax_decode(cur, cur_len, (int)fw, (int)fh, rp);
            free(cur);
            if (!next) goto roto;
            next_len = (((size_t)fw + 7u) >> 3) * (size_t)fh;
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "JBIG2Decode", NULL)) {
            next = bp_jbig2(doc, arena, dict, p, cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "Crypt", NULL)) {
            continue; /* 7.4.10: el descifrado ya está hecho */
        } else {
            /* Un filtro que no está en ISO 32000 (7.4): lo que queda no son los datos, y pintarlo sería ruido. */
            free(cur);
            goto roto;
        }
        if (debe > cur_len) bp_dec_apuntar(doc, debe - cur_len, 0);
    }

    if (apuntado < cur_len) bp_dec_apuntar(doc, cur_len - apuntado, cabe);
    if (out_len) *out_len = cur_len;
    return cur;

roto:
    bp_dec_apuntar(doc, debe, 0);
    return NULL;
}

#include "kripta_flujo_inicio.inc"

/* ==================== ColorSpace & Image Metadata ==================== */

typedef enum bp_cs_type {
    BP_CS_GRAY = 0,
    BP_CS_RGB,
    BP_CS_CMYK,
    BP_CS_LAB,
    BP_CS_INDEXED
} bp_cs_type;

typedef struct bp_image_info {
    int64_t img_w;
    int64_t img_h;
    int bpc;
    int comps;
    bp_cs_type cs_type;
    bp_cs_type base_cs;
    bp_val *transformacion;
    bool sin_tinta;
    bp_ps_func *tinta;
    int n_alt;
    kripta_cal cal; /* si él o el alternativo de sus tintas son CalGray o CalRGB; en un Indexed ya va en la paleta */
    const kripta_cal_tabla *cal_tabla; /* NULL: con cal */
    bool is_mask;
    float mask_rgb[3]; /* color con que pinta una ImageMask (el de relleno; negro si no se da) */
    int hival;
    uint8_t palette[256 * 3];
    double dmin[BP_CS_ESPECIAL_MAX]; /* más de cuatro, solo con tintas de DeviceN */
    double dmax[BP_CS_ESPECIAL_MAX];
    bool is_default_decode;

    bool is_dct;
    bool is_jpx;
    bool sin_cs;       /* el diccionario no da /ColorSpace */
    int jpx_bits;      /* los de las muestras de un JPX, que salen a 8 */
    bool suave;        /* /Interpolate true */
    bool is_flate;
    bool is_raw;
    int predictor;
    int pred_colors;
    int pred_bpc;
    int64_t pred_cols;
    /* Tabla por valor de muestra (bp_lut_muestras): 0, ninguna; 1, el píxel sale de su única componente y lut[4 s] es
     * {r, g, b, a}; 3, RGB de 8 bits sin tinta ni Cal y lut[256 c + s] es la componente c. Vale solo con lut_tinta. */
    int lut_tipo;
    /* Con lut_tipo a 0, CMYK de 8 bits sin tinta: lut[256 c + s] es el sitio de esa tinta en los nodos de kripta_cmyk.h. */
    bool lut_cmyk;
    const bp_ps_func *lut_tinta;
    float lut[256 * 4];
} bp_image_info;

static void bp_cmyk_to_rgb(float c, float m, float y, float k, float *r, float *g, float *b) {
    const float tintas[4] = {c, m, y, k};
    float rgb[3];
    kripta_cmyk_rgb(tintas, rgb);
    *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
}

static void bp_lab_to_rgb(float L, float a, float b_ch, float *r, float *g, float *b) {
    float fy = (L + 16.0f) / 116.0f;
    float fx = a / 500.0f + fy;
    float fz = fy - b_ch / 200.0f;
    float x = (fx * fx * fx > 0.008856f) ? (fx * fx * fx) : ((fx - 16.0f / 116.0f) / 7.787f);
    float y = (L > 7.9996f) ? (fy * fy * fy) : (L / 903.3f);
    float z = (fz * fz * fz > 0.008856f) ? (fz * fz * fz) : ((fz - 16.0f / 116.0f) / 7.787f);
    /* D65 approximate */
    x *= 0.95047f;
    z *= 1.08883f;
    float rl =  3.2406f * x - 1.5372f * y - 0.4986f * z;
    float gl = -0.9689f * x + 1.8758f * y + 0.0415f * z;
    float bl =  0.0557f * x - 0.2040f * y + 1.0570f * z;
    *r = bp_clampf(rl <= 0.0031308f ? 12.92f * rl : 1.055f * powf(rl > 0 ? rl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
    *g = bp_clampf(gl <= 0.0031308f ? 12.92f * gl : 1.055f * powf(gl > 0 ? gl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
    *b = bp_clampf(bl <= 0.0031308f ? 12.92f * bl : 1.055f * powf(bl > 0 ? bl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
}

static void bp_parse_base_cs(bp_doc *doc, bp_arena *arena, bp_val *cs,
                             bp_cs_type *out_type, int *out_comps, kripta_cal *cal) {
    cal->hay = false;
    *out_type = BP_CS_RGB;
    *out_comps = 3;
    if (!cs) return;
    cs = bp_resolve(doc, arena, cs);
    if (!cs) return;

    if (cs->type == BP_VAL_NAME) {
        if (bp_name_eq(cs, "DeviceGray", "G")) { *out_type = BP_CS_GRAY; *out_comps = 1; }
        else if (bp_name_eq(cs, "DeviceRGB", "RGB")) { *out_type = BP_CS_RGB; *out_comps = 3; }
        else if (bp_name_eq(cs, "DeviceCMYK", "CMYK")) { *out_type = BP_CS_CMYK; *out_comps = 4; }
        return;
    }

    if (cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0) {
        bp_val *head = bp_resolve(doc, arena, cs->u.arr.items[0]);
        if (bp_name_eq(head, "CalGray", "CalRGB")) kripta_cal_leer(doc, arena, cs, cal);
        if (bp_name_eq(head, "DeviceGray", "G") || bp_name_eq(head, "CalGray", NULL)) {
            *out_type = BP_CS_GRAY; *out_comps = 1;
        } else if (bp_name_eq(head, "DeviceRGB", "RGB") || bp_name_eq(head, "CalRGB", NULL)) {
            *out_type = BP_CS_RGB; *out_comps = 3;
        } else if (bp_name_eq(head, "DeviceCMYK", "CMYK")) {
            *out_type = BP_CS_CMYK; *out_comps = 4;
        } else if (bp_name_eq(head, "Lab", NULL)) {
            *out_type = BP_CS_LAB; *out_comps = 3;
        } else if (bp_name_eq(head, "ICCBased", NULL) && cs->u.arr.len >= 2) {
            bp_val *icc = bp_resolve(doc, arena, cs->u.arr.items[1]);
            const bp_val *icc_dict = (icc && icc->type == BP_VAL_STREAM) ? icc->u.stream.dict : icc;
            int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, icc_dict, "N"), 3);
            if (n == 1) { *out_type = BP_CS_GRAY; *out_comps = 1; }
            else if (n == 4) { *out_type = BP_CS_CMYK; *out_comps = 4; }
            else { *out_type = BP_CS_RGB; *out_comps = 3; }
            kripta_cal_leer(doc, arena, cs, cal);
        } else if (bp_name_eq(head, "Separation", NULL)) {
            *out_type = BP_CS_GRAY; *out_comps = 1;
        }
    }
}

void bp_lab_rango(bp_doc *doc, bp_arena *arena, const bp_val *cs, double rango[4]) {
    rango[0] = rango[2] = -100.0;
    rango[1] = rango[3] = 100.0;
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 2) return;
    const bp_val *d = bp_resolve(doc, arena, cs->u.arr.items[1]);
    const bp_val *r = d && d->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, d, "Range") : NULL;
    if (!r || r->type != BP_VAL_ARRAY || r->u.arr.len < 4) return;
    for (int k = 0; k < 4; k++) rango[k] = bp_val_num(bp_resolve(doc, arena, r->u.arr.items[k]), rango[k]);
}

bool bp_cs_sin_marca(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return false;
    const bp_val *tipo = bp_resolve(doc, arena, cs->u.arr.items[0]);
    const bool varias = bp_val_is_name(tipo, "DeviceN");
    if (!varias && !bp_val_is_name(tipo, "Separation")) return false;
    const bp_val *n = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (!varias) return bp_val_is_name(n, "None");
    if (!n || n->type != BP_VAL_ARRAY || n->u.arr.len < 1) return false;
    for (int i = 0; i < n->u.arr.len; i++)
        if (!bp_val_is_name(bp_resolve(doc, arena, n->u.arr.items[i]), "None")) return false;
    return true;
}

/* PDF 1.7, 8.6.6.4-5: cada muestra de Separation o DeviceN lleva una
 * concentración por tinta. Primero se aplica Decode, luego la función
 * que convierte esas concentraciones al espacio alternativo. */
static bool bp_tintas_imagen(bp_doc *doc, bp_arena *arena, bp_val *cs, bp_val *tipo, bp_image_info *info) {
    bool varias = bp_name_eq(tipo, "DeviceN", NULL);
    if ((!varias && !bp_name_eq(tipo, "Separation", NULL)) || cs->u.arr.len < 4) return false;
    int n = 1;
    const bp_val *nombres = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (varias) {
        if (!nombres || nombres->type != BP_VAL_ARRAY || nombres->u.arr.len < 1 ||
            nombres->u.arr.len > BP_CS_ESPECIAL_MAX) return false; /* caben en dmin y dmax */
        n = (int)nombres->u.arr.len;
    }
    bp_val *alt = bp_resolve(doc, arena, cs->u.arr.items[2]);
    bp_val *fn = bp_resolve(doc, arena, cs->u.arr.items[3]);
    if (!alt || !fn) return false;
    bp_parse_base_cs(doc, arena, alt, &info->cs_type, &info->n_alt, &info->cal);
    info->sin_tinta = bp_cs_sin_marca(doc, arena, cs);
    info->comps = n;
    info->transformacion = fn;
    return true;
}

#define BP_PALETA_TINTAS BP_CS_ESPECIAL_MAX

/* La base de un espacio Indexed que es Separation o DeviceN: su transformación compilada (NULL si no lo es o no vale), con
 * las tintas por entrada de la paleta en *n y el espacio alternativo en *alt, *n_alt y *cal. */
static bp_ps_func *bp_tinta_paleta(bp_doc *doc, bp_arena *arena, const bp_val *cs, bp_cs_type *alt, int *n, int *n_alt,
                                   kripta_cal *cal) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return NULL;
    const bp_val *tipo = bp_resolve(doc, arena, cs->u.arr.items[0]);
    int tintas = 1;
    if (bp_name_eq(tipo, "DeviceN", NULL)) {
        const bp_val *nombres = bp_resolve(doc, arena, cs->u.arr.items[1]);
        if (!nombres || nombres->type != BP_VAL_ARRAY || nombres->u.arr.len < 1 ||
            nombres->u.arr.len > BP_PALETA_TINTAS) return NULL;
        tintas = nombres->u.arr.len;
    } else if (!bp_name_eq(tipo, "Separation", NULL)) {
        return NULL;
    }
    bp_ps_func *fn = bp_func_compile(doc, arena, bp_resolve(doc, arena, cs->u.arr.items[3]));
    if (!fn) return NULL;
    bp_parse_base_cs(doc, arena, bp_resolve(doc, arena, cs->u.arr.items[2]), alt, n_alt, cal);
    *n = tintas;
    return fn;
}

/* Una entrada de esa paleta, en RGB de 8 bits. */
static void bp_color_de_tintas(const bp_ps_func *fn, const uint8_t *entrada, int n, bp_cs_type alt, int n_alt,
                               const kripta_cal *cal, uint8_t rgb[3]) {
    double t[BP_PALETA_TINTAS] = {0}, v[4] = {0};
    float c[3];
    for (int i = 0; i < n; i++) t[i] = entrada[i] / 255.0;
    bp_func_eval(fn, t, n, v, n_alt);
    if (alt == BP_CS_CMYK) {
        bp_cmyk_to_rgb((float)v[0], (float)v[1], (float)v[2], (float)v[3], &c[0], &c[1], &c[2]);
    } else if (alt == BP_CS_LAB) {
        bp_lab_to_rgb((float)v[0], (float)v[1], (float)v[2], &c[0], &c[1], &c[2]);
    } else {
        for (int i = 0; i < 3; i++) c[i] = (float)v[alt == BP_CS_GRAY ? 0 : i];
        if (cal->hay) kripta_cal_rgb(cal, c);
    }
    for (int i = 0; i < 3; i++) rgb[i] = (uint8_t)(bp_clampf(c[i], 0.0f, 1.0f) * 255.0f + 0.5f);
}

static void bp_parse_indexed_cs(bp_doc *doc, bp_arena *arena, bp_val *cs, bp_image_info *info) {
    info->cs_type = BP_CS_INDEXED;
    info->comps = 1;
    info->base_cs = BP_CS_RGB;
    info->hival = 255;
    memset(info->palette, 0, sizeof(info->palette));

    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return;
    bp_val *base_cs = bp_resolve(doc, arena, cs->u.arr.items[1]);
    int base_comps = 3;
    kripta_cal cal;
    bp_parse_base_cs(doc, arena, base_cs, &info->base_cs, &base_comps, &cal);
    int alt_comps = 0;
    bp_ps_func *tinta = bp_tinta_paleta(doc, arena, base_cs, &info->base_cs, &base_comps, &alt_comps, &cal);

    int hival = (int)bp_val_int(bp_resolve(doc, arena, cs->u.arr.items[2]), 255);
    if (hival < 0) hival = 0;
    if (hival > 255) hival = 255;
    info->hival = hival;

    bp_val *lookup = bp_resolve(doc, arena, cs->u.arr.items[3]);
    const uint8_t *tbl = NULL;
    size_t tbl_len = 0;
    uint8_t *decoded = NULL;

    if (lookup && lookup->type == BP_VAL_STR) {
        tbl = (const uint8_t *)lookup->u.str.s;
        tbl_len = lookup->u.str.len;
    } else if (lookup && lookup->type == BP_VAL_STREAM) {
        decoded = bp_decode_stream(doc, arena, lookup, &tbl_len);
        tbl = decoded;
    }

    double rango[4] = {0};
    if (info->base_cs == BP_CS_LAB) bp_lab_rango(doc, arena, base_cs, rango);
    if (tbl && tbl_len > 0) {
        for (int idx = 0; idx <= hival; idx++) {
            size_t off = (size_t)idx * (size_t)base_comps;
            if (off + (size_t)base_comps > tbl_len) break;
            uint8_t r = 0, g = 0, b = 0;
            if (tinta) {
                bp_color_de_tintas(tinta, tbl + off, base_comps, info->base_cs, alt_comps, &cal,
                                   info->palette + idx * 3);
                continue;
            }
            if (info->base_cs == BP_CS_GRAY) {
                r = g = b = tbl[off];
            } else if (info->base_cs == BP_CS_RGB) {
                r = tbl[off]; g = tbl[off + 1]; b = tbl[off + 2];
            } else if (info->base_cs == BP_CS_CMYK) {
                float fr, fg, fb;
                bp_cmyk_to_rgb(tbl[off] / 255.0f, tbl[off + 1] / 255.0f,
                               tbl[off + 2] / 255.0f, tbl[off + 3] / 255.0f, &fr, &fg, &fb);
                r = (uint8_t)(fr * 255.0f + 0.5f);
                g = (uint8_t)(fg * 255.0f + 0.5f);
                b = (uint8_t)(fb * 255.0f + 0.5f);
            } else if (info->base_cs == BP_CS_LAB) {
                float fr, fg, fb;
                float L = tbl[off] * (100.0f / 255.0f);
                float a = (float)(rango[0] + tbl[off + 1] / 255.0 * (rango[1] - rango[0]));
                float b_ch = (float)(rango[2] + tbl[off + 2] / 255.0 * (rango[3] - rango[2]));
                bp_lab_to_rgb(L, a, b_ch, &fr, &fg, &fb);
                r = (uint8_t)(fr * 255.0f + 0.5f);
                g = (uint8_t)(fg * 255.0f + 0.5f);
                b = (uint8_t)(fb * 255.0f + 0.5f);
            }
            if (cal.hay) {
                float c[3] = {r / 255.0f, g / 255.0f, b / 255.0f};
                kripta_cal_rgb(&cal, c);
                r = (uint8_t)(c[0] * 255.0f + 0.5f);
                g = (uint8_t)(c[1] * 255.0f + 0.5f);
                b = (uint8_t)(c[2] * 255.0f + 0.5f);
            }
            info->palette[idx * 3 + 0] = r;
            info->palette[idx * 3 + 1] = g;
            info->palette[idx * 3 + 2] = b;
        }
    }
    /* Un índice que pasa de /hival es el último (8.6.6.3), también para quien lee la paleta sin mirar el tope. */
    for (int idx = hival + 1; idx < 256; idx++) memcpy(info->palette + idx * 3, info->palette + hival * 3, 3);
    bp_func_free(tinta);
    free(decoded);
}

static bool bp_parse_image_info(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_image_info *info) {
    memset(info, 0, sizeof(*info));
    if (!img_stm || img_stm->type != BP_VAL_STREAM || !img_stm->u.stream.dict) return false;
    const bp_val *dict = img_stm->u.stream.dict;

    info->img_w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    info->img_h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    if (info->img_w <= 0 || info->img_h <= 0 || info->img_w > BP_IMG_MAX_LADO || info->img_h > BP_IMG_MAX_LADO) {
        return false;
    }

    bp_val *im_val = bp_dict_get_resolved(doc, arena, dict, "ImageMask");
    info->is_mask = (im_val && im_val->type == BP_VAL_BOOL && im_val->u.b != 0);
    const bp_val *suave = bp_dict_get_resolved(doc, arena, dict, "Interpolate");
    info->suave = suave && suave->type == BP_VAL_BOOL && suave->u.b != 0;

    bp_val *filter_val = bp_dict_get_resolved(doc, arena, dict, "Filter");
    const bp_val *ultimo = filter_val && filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len > 0
        ? bp_resolve(doc, arena, filter_val->u.arr.items[filter_val->u.arr.len - 1]) : filter_val;
    info->is_jpx = bp_name_eq(ultimo, "JPXDecode", NULL);

    info->bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"),
                                info->is_mask ? 1 : 8);
    if (info->is_mask) info->bpc = 1;
    if (info->is_jpx) info->bpc = 8; /* los bits los dice el JPX, y sale a 8 (kripta_jpx.c) */
    /* Estos dos dan siempre muestras de 1 bit, diga lo que diga el diccionario (tabla 89). */
    if (bp_name_eq(ultimo, "JBIG2Decode", NULL) || bp_name_eq(ultimo, "CCITTFaxDecode", "CCF")) info->bpc = 1;
    if (info->bpc != 1 && info->bpc != 2 && info->bpc != 4 && info->bpc != 8 && info->bpc != 16) {
        return false;
    }

    /* Filter inspection */
    bp_val *dp_val = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!dp_val) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    if (!filter_val) {
        info->is_raw = true;
    } else if (filter_val->type == BP_VAL_NAME) {
        if (bp_name_eq(filter_val, "DCTDecode", "DCT")) info->is_dct = true;
        else if (bp_name_eq(filter_val, "FlateDecode", "Fl")) info->is_flate = true;
    } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len > 0) {
        int last = filter_val->u.arr.len - 1;
        bp_val *last_f = bp_resolve(doc, arena, filter_val->u.arr.items[last]);
        if (bp_name_eq(last_f, "DCTDecode", "DCT")) info->is_dct = true;
        if (filter_val->u.arr.len == 1 && bp_name_eq(last_f, "FlateDecode", "Fl")) {
            info->is_flate = true;
        }
        if (dp_val && dp_val->type == BP_VAL_ARRAY && dp_val->u.arr.len > 0) {
            dp_val = bp_resolve(doc, arena, dp_val->u.arr.items[0]);
        }
    }

    if (info->is_mask) {
        info->cs_type = BP_CS_GRAY;
        info->comps = 1;
    } else {
        bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
        info->sin_cs = cs == NULL;
        if (cs && cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0) {
            bp_val *head = bp_resolve(doc, arena, cs->u.arr.items[0]);
            if (bp_name_eq(head, "Indexed", "I")) {
                bp_parse_indexed_cs(doc, arena, cs, info);
            } else if (!bp_tintas_imagen(doc, arena, cs, head, info)) {
                bp_parse_base_cs(doc, arena, cs, &info->cs_type, &info->comps, &info->cal);
            }
        } else {
            bp_parse_base_cs(doc, arena, cs, &info->cs_type, &info->comps, &info->cal);
        }
    }

    /* Decode array */
    for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
        info->dmin[c] = 0.0;
        if (info->cs_type == BP_CS_INDEXED) {
            info->dmax[c] = (double)((1u << info->bpc) - 1u);
        } else if (info->cs_type == BP_CS_LAB && !info->transformacion) {
            /* La tabla 90 dice el /Range del espacio; MuPDF, PDFium y PDFKit leen de -128 a 127, y así se queda. */
            info->dmin[0] = 0.0; info->dmax[0] = 100.0;
            info->dmin[1] = -128.0; info->dmax[1] = 127.0;
            info->dmin[2] = -128.0; info->dmax[2] = 127.0;
        } else {
            info->dmax[c] = 1.0;
        }
    }
    info->is_default_decode = true;
    bp_val *dec_val = bp_dict_get_resolved(doc, arena, dict, "Decode");
    if (dec_val && dec_val->type == BP_VAL_ARRAY && dec_val->u.arr.len >= info->comps * 2) {
        info->is_default_decode = false;
        for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
            info->dmin[c] = bp_val_num(bp_resolve(doc, arena, dec_val->u.arr.items[c * 2]), info->dmin[c]);
            info->dmax[c] = bp_val_num(bp_resolve(doc, arena, dec_val->u.arr.items[c * 2 + 1]), info->dmax[c]);
        }
        /* Check if explicitly specified decode happens to be identity [0 1 ...] */
        if (info->cs_type != BP_CS_INDEXED && info->cs_type != BP_CS_LAB) {
            bool ident = true;
            for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
                if (fabs(info->dmin[c] - 0.0) > 1e-6 || fabs(info->dmax[c] - 1.0) > 1e-6) {
                    ident = false;
                    break;
                }
            }
            info->is_default_decode = ident;
        }
    }

    info->predictor = 1;
    info->pred_colors = info->comps;
    info->pred_bpc = info->bpc;
    info->pred_cols = info->img_w;
    if (dp_val && dp_val->type == BP_VAL_DICT) {
        info->predictor = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Predictor"), 1);
        info->pred_colors = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Colors"), info->comps);
        info->pred_bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "BitsPerComponent"), info->bpc);
        info->pred_cols = bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Columns"), info->img_w);
    }

    return true;
}

/* La parte de una imagen que se ve en los píxeles [dx0, dx1) x [dy0, dy1): u0, v0, u1 y v1 de 0 a 1, con v hacia abajo.
 * inv lleva de los píxeles al cuadrado unidad. Cuenta con lo que abarca la media de un píxel a cada lado. */
static void bp_caja_vista(bp_mat inv, int dx0, int dy0, int dx1, int dy1, double caja[4]) {
    const double x = 0.5 * ((double)dx0 + dx1), y = 0.5 * ((double)dy0 + dy1);
    const double mx = 0.5 * ((double)dx1 - dx0), my = 0.5 * ((double)dy1 - dy0);
    double u, v;
    bp_mat_apply(inv, x, y, &u, &v);
    const double mu = fabs(inv.a) * mx + fabs(inv.c) * my + hypot(inv.a, inv.c);
    const double mv = fabs(inv.b) * mx + fabs(inv.d) * my + hypot(inv.b, inv.d);
    const double c[4] = {u - mu, 1.0 - v - mv, u + mu, 1.0 - v + mv};
    for (int i = 0; i < 4; i++) caja[i] = c[i] > 0.0 ? (c[i] < 1.0 ? c[i] : 1.0) : 0.0;
}

/* Unidades de trabajo de kripta_jpx.c por byte de lo que puede dar la página: son coeficientes por pasada, y una foto muy
 * poco comprimida gasta unas quince por muestra. */
#define BP_JPX_POR_BYTE 2

/* Descodifica los n bytes JPXDecode de la imagen que describe info y la deja como sale: a 8 bits, con sus medidas (al
 * menos min_w x min_h si las tenía) y, si el PDF no da /ColorSpace o da uno con más componentes de las que hay, con su
 * espacio. Si alfa no es NULL, deja en *alfa la opacidad de /SMaskInData. Solo valen las muestras de caja (bp_caja_vista)
 * y sus vecinas. NULL si no se puede. */
static uint8_t *bp_jpx(bp_doc *doc, bp_arena *arena, const bp_val *dict, const uint8_t *datos, size_t n,
                       bp_image_info *info, uint32_t min_w, uint32_t min_h, const double caja[4], int hilos,
                       uint8_t **alfa) {
    const kripta_jpx_op op = {
        .min_w = min_w, .min_h = min_h, .comps = info->sin_cs ? 0 : info->comps,
        .indices = info->cs_type == BP_CS_INDEXED,
        .opacidad = alfa != NULL,
        .parte = true, .u0 = caja[0], .v0 = caja[1], .u1 = caja[2], .v1 = caja[3],
        .hilos = hilos,
        .mem = doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 4u < BP_DEC_FLUJO ? doc->mem_budget_bytes / 4u : BP_DEC_FLUJO
    };
    const int64_t queda = (int64_t)bp_dec_tope(doc) - __atomic_load_n(&doc->dec_pagina, __ATOMIC_RELAXED);
    if (queda <= 0) return NULL;
    int64_t trabajo = queda * BP_JPX_POR_BYTE;
    kripta_jpx_img img;
    const bool ok = kripta_jpx(datos, n, &op, &trabajo, &img);
    __atomic_add_fetch(&doc->dec_pagina, queda - trabajo / BP_JPX_POR_BYTE, __ATOMIC_RELAXED);
    if (!ok) return NULL;
    info->img_w = img.w;
    info->img_h = img.h;
    info->jpx_bits = img.bits;
    if (info->sin_cs || info->comps != img.comps) {
        info->comps = img.comps;
        info->cs_type = img.comps == 1 ? BP_CS_GRAY : img.comps == 3 ? BP_CS_RGB : BP_CS_CMYK;
        info->transformacion = NULL; /* la de Separation o DeviceN es para otras componentes */
        info->sin_tinta = false;
        info->cal.hay = false;
        info->is_default_decode = true;
        const bp_val *dec = bp_dict_get_resolved(doc, arena, dict, "Decode");
        const bool hay = info->sin_cs && dec && dec->type == BP_VAL_ARRAY && dec->u.arr.len >= 2 * img.comps;
        for (int c = 0; c < img.comps; c++) {
            info->dmin[c] = hay ? bp_val_num(bp_resolve(doc, arena, dec->u.arr.items[2 * c]), 0.0) : 0.0;
            info->dmax[c] = hay ? bp_val_num(bp_resolve(doc, arena, dec->u.arr.items[2 * c + 1]), 1.0) : 1.0;
            if (info->dmin[c] != 0.0 || info->dmax[c] != 1.0) info->is_default_decode = false;
        }
    }
    if (alfa) *alfa = img.alfa;
    else free(img.alfa);
    if (img.alfa && img.premultiplicada) {
        const size_t k = (size_t)img.comps, m = (size_t)img.w * (size_t)img.h;
        for (size_t i = 0; i < m; i++) {
            const uint32_t a = img.alfa[i];
            for (size_t c = 0; a > 0 && c < k; c++) {
                const uint32_t v = (img.px[i * k + c] * 255u + a / 2u) / a;
                img.px[i * k + c] = v > 255u ? 255 : (uint8_t)v;
            }
        }
    }
    return img.px;
}

/* ==================== Giant-Image Multi-Thread Streaming Fast Path ==================== */

#define BP_MAX_RING_SLOTS 6
#define BP_READ_SLOTS     4
#define BP_READ_BUF_SZ    (1024u * 1024u)

typedef struct bp_chunk_slot {
    uint8_t *data;
    int64_t row_count;
} bp_chunk_slot;

typedef struct bp_row_ring {
    bp_chunk_slot slots[BP_MAX_RING_SLOTS];
    int num_slots;
    int64_t chunk_rows;
    size_t row_bytes;
    int64_t total_rows;
    int64_t head;
    int64_t tail;
    bool producer_done;
    int error;
    pthread_mutex_t mu;
    pthread_cond_t can_push;
    pthread_cond_t can_pop;
} bp_row_ring;

typedef struct bp_file_reader {
    int fd;
    size_t file_off;
    size_t total_len;
    uint8_t *bufs[BP_READ_SLOTS];
    size_t lens[BP_READ_SLOTS];
    int64_t head;
    int64_t tail;
    bool done;
    bool abort_flag;
    int error;
    pthread_mutex_t mu;
    pthread_cond_t can_push;
    pthread_cond_t can_pop;
} bp_file_reader;

typedef struct bp_producer_args {
    bp_row_ring *ring;
    const uint8_t *src;
    int fd;
    size_t file_off;
    size_t src_len;
    bool use_pread;
    bool is_flate;
    int predictor;
    int comps;
} bp_producer_args;

static void *bp_reader_thread(void *arg) {
    bp_file_reader *r = (bp_file_reader *)arg;
    size_t rem = r->total_len;
    size_t cur_off = r->file_off;

    while (rem > 0) {
        pthread_mutex_lock(&r->mu);
        while ((r->head - r->tail) >= BP_READ_SLOTS && !r->abort_flag) {
            pthread_cond_wait(&r->can_push, &r->mu);
        }
        if (r->abort_flag) {
            pthread_mutex_unlock(&r->mu);
            return NULL;
        }
        int idx = (int)(r->head % BP_READ_SLOTS);
        pthread_mutex_unlock(&r->mu);

        size_t want = rem > BP_READ_BUF_SZ ? BP_READ_BUF_SZ : rem;
        int64_t got = bp_pread_fd(r->fd, r->bufs[idx], want, cur_off);
        if (got <= 0) {
            pthread_mutex_lock(&r->mu);
            r->error = (got < 0) ? -1 : 0;
            r->done = true;
            pthread_cond_broadcast(&r->can_pop);
            pthread_mutex_unlock(&r->mu);
            return NULL;
        }
#ifdef POSIX_FADV_DONTNEED
        if (r->total_len > 32u * 1024u * 1024u) {
            (void)posix_fadvise(r->fd, (off_t)cur_off, (off_t)got, POSIX_FADV_DONTNEED);
        }
#endif
        cur_off += (size_t)got;
        rem -= (size_t)got;

        pthread_mutex_lock(&r->mu);
        r->lens[idx] = (size_t)got;
        r->head++;
        if ((r->head - r->tail) == 1) {
            pthread_cond_signal(&r->can_pop);
        }
        pthread_mutex_unlock(&r->mu);
    }

    pthread_mutex_lock(&r->mu);
    r->done = true;
    pthread_cond_broadcast(&r->can_pop);
    pthread_mutex_unlock(&r->mu);
    return NULL;
}

typedef struct bp_producer_input {
    bool use_reader;
    bool use_pread;
    int fd;
    size_t file_off;
    const uint8_t *mem_src;
    size_t total_len;
    size_t pos;
    bp_file_reader reader;
    pthread_t reader_tid;
    bool reader_started;
    bool reader_inited;
    bool has_held_slot;
    uint8_t *sync_buf;
    size_t sync_cap;
    bool eof;
    int err;
} bp_producer_input;

static inline void bp_pin_free_reader(bp_producer_input *pin) {
    for (int i = 0; i < BP_READ_SLOTS; i++) {
        free(pin->reader.bufs[i]);
        pin->reader.bufs[i] = NULL;
    }
    pthread_mutex_destroy(&pin->reader.mu);
    pthread_cond_destroy(&pin->reader.can_push);
    pthread_cond_destroy(&pin->reader.can_pop);
    pin->reader_inited = false;
}

static void bp_pin_stop_reader(bp_producer_input *pin) {
    if (!pin->reader_started) return;
    pthread_mutex_lock(&pin->reader.mu);
    pin->reader.abort_flag = true;
    pthread_cond_broadcast(&pin->reader.can_push);
    pthread_cond_broadcast(&pin->reader.can_pop);
    pthread_mutex_unlock(&pin->reader.mu);
    pthread_join(pin->reader_tid, NULL);
    pin->reader_started = false;
    pin->has_held_slot = false;
}

static int bp_pin_init(bp_producer_input *pin, const bp_producer_args *p) {
    memset(pin, 0, sizeof(*pin));
    pin->fd = p->fd;
    pin->file_off = p->file_off;
    pin->mem_src = p->src;
    pin->total_len = p->src_len;
    pin->use_pread = p->use_pread;

    if (!p->use_pread || !p->is_flate) return 0;

    if (p->src_len > 16u * 1024u * 1024u) {
        pin->reader.fd = p->fd;
        pin->reader.file_off = p->file_off;
        pin->reader.total_len = p->src_len;
        pthread_mutex_init(&pin->reader.mu, NULL);
        pthread_cond_init(&pin->reader.can_push, NULL);
        pthread_cond_init(&pin->reader.can_pop, NULL);
        pin->reader_inited = true;

        bool alloc_ok = true;
        for (int i = 0; i < BP_READ_SLOTS; i++) {
            pin->reader.bufs[i] = (uint8_t *)malloc(BP_READ_BUF_SZ);
            if (!pin->reader.bufs[i]) { alloc_ok = false; break; }
        }
        if (alloc_ok && bp_hilo_crear(&pin->reader_tid, NULL, bp_reader_thread, &pin->reader) == 0) {
            pin->use_reader = true;
            pin->reader_started = true;
            return 0;
        }
        /* Fallback to synchronous pread if thread/buffer creation fails */
        bp_pin_free_reader(pin);
    }

    pin->sync_cap = p->src_len < BP_READ_BUF_SZ ? (p->src_len ? p->src_len : 1u) : BP_READ_BUF_SZ;
    pin->sync_buf = (uint8_t *)malloc(pin->sync_cap);
    return pin->sync_buf ? 0 : -1;
}

static void bp_pin_destroy(bp_producer_input *pin) {
    bp_pin_stop_reader(pin);
    if (pin->reader_inited) {
        for (int i = 0; i < BP_READ_SLOTS; i++) {
            free(pin->reader.bufs[i]);
        }
        pthread_mutex_destroy(&pin->reader.mu);
        pthread_cond_destroy(&pin->reader.can_push);
        pthread_cond_destroy(&pin->reader.can_pop);
        pin->reader_inited = false;
    }
    free(pin->sync_buf);
    pin->sync_buf = NULL;
}

static void bp_pin_reset(bp_producer_input *pin) {
    pin->pos = 0;
    pin->eof = false;
    pin->err = 0;
    if (pin->use_reader) {
        bp_pin_stop_reader(pin);
        pin->reader.head = 0;
        pin->reader.tail = 0;
        pin->reader.done = false;
        pin->reader.abort_flag = false;
        pin->reader.error = 0;
        if (bp_hilo_crear(&pin->reader_tid, NULL, bp_reader_thread, &pin->reader) == 0) {
            pin->reader_started = true;
        } else {
            pin->use_reader = false;
            if (!pin->sync_buf) {
                pin->sync_cap = pin->total_len < BP_READ_BUF_SZ ? (pin->total_len ? pin->total_len : 1u) : BP_READ_BUF_SZ;
                pin->sync_buf = (uint8_t *)malloc(pin->sync_cap);
            }
        }
    }
}

static void bp_pin_fill(bp_producer_input *pin, bp_zstream *zs) {
    if (pin->use_reader) {
        bp_file_reader *r = &pin->reader;
        if (pin->has_held_slot) {
            pthread_mutex_lock(&r->mu);
            bool was_full = (r->head - r->tail) >= BP_READ_SLOTS;
            r->tail++;
            if (was_full) pthread_cond_signal(&r->can_push);
            pthread_mutex_unlock(&r->mu);
            pin->has_held_slot = false;
        }

        pthread_mutex_lock(&r->mu);
        while (r->tail == r->head && !r->done && !r->abort_flag) {
            pthread_cond_wait(&r->can_pop, &r->mu);
        }
        if (r->tail == r->head) {
            if (r->error) pin->err = -1;
            pin->eof = true;
            pthread_mutex_unlock(&r->mu);
            return;
        }
        int idx = (int)(r->tail % BP_READ_SLOTS);
        zs->next_in = (Bytef *)r->bufs[idx];
        zs->avail_in = (uInt)r->lens[idx];
        pin->has_held_slot = true;
        pthread_mutex_unlock(&r->mu);
        return;
    }

    if (pin->pos >= pin->total_len) {
        pin->eof = true;
        return;
    }

    if (pin->use_pread) {
        size_t rem = pin->total_len - pin->pos;
        size_t want = rem > pin->sync_cap ? pin->sync_cap : rem;
        int64_t got = bp_pread_fd(pin->fd, pin->sync_buf, want, pin->file_off + pin->pos);
        if (got < 0) {
            pin->err = -1;
            pin->eof = true;
            return;
        }
        if (got == 0) {
            pin->eof = true;
            return;
        }
        pin->pos += (size_t)got;
        zs->next_in = (Bytef *)pin->sync_buf;
        zs->avail_in = (uInt)got;
        return;
    }

    size_t rem = pin->total_len - pin->pos;
    uint32_t chunk = rem > 0x40000000u ? 0x40000000u : (uint32_t)rem;
    zs->next_in = (Bytef *)(uintptr_t)(pin->mem_src + pin->pos);
    zs->avail_in = chunk;
    pin->pos += chunk;
}

/* Espera a que haya un hueco libre. No hay aviso de abandono: el consumidor vacía el anillo hasta que el productor
 * acaba, así que siempre lo habrá. */
static bp_chunk_slot *bp_ring_acquire_slot(bp_row_ring *ring) {
    pthread_mutex_lock(&ring->mu);
    while ((ring->head - ring->tail) >= ring->num_slots) {
        pthread_cond_wait(&ring->can_push, &ring->mu);
    }
    bp_chunk_slot *slot = &ring->slots[ring->head % ring->num_slots];
    pthread_mutex_unlock(&ring->mu);
    return slot;
}

static void bp_ring_commit_slot(bp_row_ring *ring) {
    pthread_mutex_lock(&ring->mu);
    ring->head++;
    if ((ring->head - ring->tail) == 1) {
        pthread_cond_signal(&ring->can_pop);
    }
    pthread_mutex_unlock(&ring->mu);
}

static void bp_ring_finish_producer(bp_row_ring *ring, int error) {
    pthread_mutex_lock(&ring->mu);
    ring->error = error;
    ring->producer_done = true;
    pthread_cond_broadcast(&ring->can_pop);
    pthread_mutex_unlock(&ring->mu);
}

static void *bp_stream_producer_thread(void *arg) {
    bp_producer_args *p = (bp_producer_args *)arg;
    bp_row_ring *ring = p->ring;
    size_t row_bytes = ring->row_bytes;

    if (!p->is_flate) {
        /* Raw uncompressed stream read in chunks directly into ring slots */
        size_t pos = 0;
        int64_t rows_done = 0;
        while (rows_done < ring->total_rows) {
            int64_t rem_rows = ring->total_rows - rows_done;
            int64_t batch = rem_rows < ring->chunk_rows ? rem_rows : ring->chunk_rows;
            const size_t quedan = (p->src_len - pos) / row_bytes; /* filas enteras */
            if ((size_t)batch > quedan) batch = (int64_t)quedan;
            if (batch == 0) {
                bp_ring_finish_producer(ring, rows_done > 0 ? 0 : -1);
                return NULL;
            }
            size_t need = (size_t)batch * row_bytes;
            bp_chunk_slot *slot = bp_ring_acquire_slot(ring);
            if (p->use_pread) {
                if (bp_pread_fd(p->fd, slot->data, need, p->file_off + pos) != (int64_t)need) {
                    bp_ring_finish_producer(ring, -1);
                    return NULL;
                }
            } else {
                memcpy(slot->data, p->src + pos, need);
            }
            slot->row_count = batch;
            bp_ring_commit_slot(ring);
            pos += need;
            rows_done += batch;
        }
        bp_ring_finish_producer(ring, 0);
        return NULL;
    }

    /* FlateDecode streaming inflation */
    bp_producer_input pin;
    if (bp_pin_init(&pin, p) != 0) {
        bp_pin_destroy(&pin);
        bp_ring_finish_producer(ring, -1);
        return NULL;
    }

    bool use_png_pred = (p->predictor >= 10);
    size_t raw_stride = use_png_pred ? (row_bytes + 1u) : row_bytes;
    size_t stage_cap = 0;
    uint8_t *stage_buf = NULL;
    uint8_t *prev_row = NULL;
    if (use_png_pred) {
        stage_cap = raw_stride * (size_t)ring->chunk_rows;
        if (stage_cap < 2u * 1024u * 1024u) {
            size_t mult = (2u * 1024u * 1024u + raw_stride - 1u) / raw_stride;
            stage_cap = raw_stride * mult;
        }
        if (stage_cap < raw_stride) stage_cap = raw_stride;
        stage_buf = (uint8_t *)malloc(stage_cap);
        prev_row = (uint8_t *)malloc(row_bytes);
        if (!stage_buf || !prev_row) {
            free(stage_buf);
            free(prev_row);
            bp_pin_destroy(&pin);
            bp_ring_finish_producer(ring, -1);
            return NULL;
        }
    }

    int window_bits = 0;
    int err = 0;

retry_raw:
    {
        bp_zstream zs;
        memset(&zs, 0, sizeof(zs));
        int rc = (window_bits == 0) ? bp_inflateInit(&zs) : bp_inflateInit2(&zs, window_bits);
        if (rc != Z_OK) {
            free(stage_buf);
            free(prev_row);
            bp_pin_destroy(&pin);
            bp_ring_finish_producer(ring, -1);
            return NULL;
        }

        int64_t rows_done = 0;
        size_t stage_len = 0;
        bool has_prev = false;
        bp_chunk_slot *slot = NULL;
        size_t slot_fill = 0;
        size_t slot_cap_bytes = 0;
        bool need_retry = false;
        err = 0;

        while (rows_done < ring->total_rows) {
            if (zs.avail_in == 0 && !pin.eof) {
                bp_pin_fill(&pin, &zs);
                if (pin.err != 0) { err = -1; break; }
            }

            if (use_png_pred) {
                size_t avail_out = stage_cap - stage_len;
                uint32_t out_chunk = avail_out > 0x40000000u ? 0x40000000u : (uint32_t)avail_out;
                zs.next_out = (Bytef *)(stage_buf + stage_len);
                zs.avail_out = out_chunk;

                int ret = bp_inflate(&zs, Z_NO_FLUSH);
                size_t got = (size_t)(out_chunk - zs.avail_out);
                stage_len += got;

                int64_t avail_rows = (int64_t)(stage_len / raw_stride);
                int64_t rem_total = ring->total_rows - rows_done;
                if (avail_rows > rem_total) avail_rows = rem_total;

                size_t pos = 0;
                while (avail_rows > 0) {
                    bp_chunk_slot *pslot = bp_ring_acquire_slot(ring);
                    int64_t batch = avail_rows < ring->chunk_rows ? avail_rows : ring->chunk_rows;
                    for (int64_t i = 0; i < batch; i++) {
                        const uint8_t *prev = (i > 0)
                            ? (pslot->data + (size_t)(i - 1) * row_bytes)
                            : (has_prev ? prev_row : NULL);
                        bp_png_tramo(stage_buf[pos], stage_buf + pos + 1, prev,
                                     pslot->data + (size_t)i * row_bytes, 0, row_bytes, (size_t)p->comps);
                        pos += raw_stride;
                    }
                    memcpy(prev_row, pslot->data + (size_t)(batch - 1) * row_bytes, row_bytes);
                    has_prev = true;
                    pslot->row_count = batch;
                    bp_ring_commit_slot(ring);
                    rows_done += batch;
                    avail_rows -= batch;
                }
                if (pos > 0) {
                    size_t rem = stage_len - pos;
                    if (rem > 0) memmove(stage_buf, stage_buf + pos, rem);
                    stage_len = rem;
                }

                /* Con todas las filas, la imagen está completa aunque lo que sigue (el Adler-32) esté mal, como en
                 * las rutas con varios hilos. */
                if (ret == Z_STREAM_END || rows_done >= ring->total_rows) break;
                if (ret == Z_DATA_ERROR && window_bits == 0 && rows_done == 0 && stage_len == 0) {
                    need_retry = true;
                    break;
                }
                if (ret != Z_OK && ret != Z_BUF_ERROR) {
                    err = -1;
                    break;
                }
                if (ret == Z_BUF_ERROR && zs.avail_in == 0 && pin.eof && got == 0) {
                    err = (rows_done > 0) ? 0 : -1;
                    break;
                }
            } else {
                if (!slot) {
                    slot = bp_ring_acquire_slot(ring);
                    int64_t rem_rows = ring->total_rows - rows_done;
                    int64_t want_rows = rem_rows < ring->chunk_rows ? rem_rows : ring->chunk_rows;
                    slot_cap_bytes = (size_t)want_rows * row_bytes;
                    slot_fill = 0;
                }
                size_t need = slot_cap_bytes - slot_fill;
                uint32_t out_chunk = need > 0x40000000u ? 0x40000000u : (uint32_t)need;
                zs.next_out = (Bytef *)(slot->data + slot_fill);
                zs.avail_out = out_chunk;

                int ret = bp_inflate(&zs, Z_NO_FLUSH);
                size_t got = (size_t)(out_chunk - zs.avail_out);
                slot_fill += got;

                if (slot_fill == slot_cap_bytes) {
                    int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                    if (p->predictor == 2) {
                        size_t cols = row_bytes / (size_t)p->comps;
                        for (int64_t i = 0; i < n_rows; i++) {
                            bp_apply_tiff_row(slot->data + (size_t)i * row_bytes,
                                              row_bytes, cols, p->comps, 8);
                        }
                    }
                    slot->row_count = n_rows;
                    bp_ring_commit_slot(ring);
                    slot = NULL;
                    rows_done += n_rows;
                    slot_fill = 0;
                    if (rows_done >= ring->total_rows) break;
                }

                if (ret == Z_STREAM_END) {
                    if (slot && slot_fill >= row_bytes) {
                        int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                        if (p->predictor == 2) {
                            size_t cols = row_bytes / (size_t)p->comps;
                            for (int64_t i = 0; i < n_rows; i++) {
                                bp_apply_tiff_row(slot->data + (size_t)i * row_bytes,
                                                  row_bytes, cols, p->comps, 8);
                            }
                        }
                        slot->row_count = n_rows;
                        bp_ring_commit_slot(ring);
                        slot = NULL;
                        rows_done += n_rows;
                    }
                    break;
                }
                if (ret == Z_DATA_ERROR && window_bits == 0 && rows_done == 0 && slot_fill == 0) {
                    need_retry = true;
                    break;
                }
                const bool roto = ret != Z_OK && ret != Z_BUF_ERROR;
                if (roto || (ret == Z_BUF_ERROR && zs.avail_in == 0 && pin.eof && got == 0)) {
                    if (slot && slot_fill >= row_bytes) {
                        int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                        if (p->predictor == 2) {
                            size_t cols = row_bytes / (size_t)p->comps;
                            for (int64_t i = 0; i < n_rows; i++) {
                                bp_apply_tiff_row(slot->data + (size_t)i * row_bytes,
                                                  row_bytes, cols, p->comps, 8);
                            }
                        }
                        slot->row_count = n_rows;
                        bp_ring_commit_slot(ring);
                        slot = NULL;
                        rows_done += n_rows;
                    }
                    err = (rows_done > 0) ? 0 : -1;
                    break;
                }
            }
        }

        bp_inflateEnd(&zs);

        if (need_retry) {
            window_bits = -15;
            bp_pin_reset(&pin);
            goto retry_raw;
        }
    }

    bp_pin_destroy(&pin);
    free(stage_buf);
    free(prev_row);
    bp_ring_finish_producer(ring, err);
    return NULL;
}

static void bp_compute_axis_spans(int64_t img_len, double scale, double trans,
                                  int dst0, int dst_len, int *span_s, int *span_e) {
    /* px(col) = scale * ((col + 0.5) / img_len) + trans */
    double inv_scale = 1.0 / scale;
    int *bounds = (int *)malloc((size_t)(dst_len + 1) * sizeof(int));
    if (!bounds) {
        for (int i = 0; i < dst_len; i++) { span_s[i] = 0; span_e[i] = 0; }
        return;
    }

    if (scale > 0.0) {
        for (int b = 0; b <= dst_len; b++) {
            double target = (double)(dst0 + b);
            double est = ceil((target - trans) * inv_scale * (double)img_len - 0.5);
            int64_t c = (int64_t)est;
            if (c < 0) c = 0;
            if (c > img_len) c = img_len;
            while (c > 0 && floor(scale * (((double)(c - 1) + 0.5) / (double)img_len) + trans) >= target) c--;
            while (c < img_len && floor(scale * (((double)c + 0.5) / (double)img_len) + trans) < target) c++;
            bounds[b] = (int)c;
        }
        for (int i = 0; i < dst_len; i++) {
            span_s[i] = bounds[i];
            span_e[i] = bounds[i + 1];
        }
    } else {
        for (int b = 0; b <= dst_len; b++) {
            double target = (double)(dst0 + b);
            double est = ceil((target - trans) * inv_scale * (double)img_len - 0.5);
            int64_t c = (int64_t)est;
            if (c < 0) c = 0;
            if (c > img_len) c = img_len;
            while (c > 0 && floor(scale * (((double)(c - 1) + 0.5) / (double)img_len) + trans) < target) c--;
            while (c < img_len && floor(scale * (((double)c + 0.5) / (double)img_len) + trans) >= target) c++;
            bounds[b] = (int)c;
        }
        for (int i = 0; i < dst_len; i++) {
            span_s[i] = bounds[i + 1];
            span_e[i] = bounds[i];
        }
    }

    /* Handle upscaling along this axis so no in-bounds pixel is left empty */
    if (fabs(scale) > (double)img_len) {
        for (int i = 0; i < dst_len; i++) {
            if (span_s[i] >= span_e[i]) {
                double center = (double)(dst0 + i) + 0.5;
                int64_t c = (int64_t)floor((center - trans) * inv_scale * (double)img_len);
                if (c >= 0 && c < img_len) {
                    span_s[i] = (int)c;
                    span_e[i] = (int)c + 1;
                }
            }
        }
    }
    free(bounds);
}

/* Deja x (float o vector) ya redondeado: el compilador no puede reasociarlo ni fundirlo con lo que sigue. */
#define BP_FILAS_FIJAR(x) ((void)0)
#if defined(__x86_64__)
#include <immintrin.h>
#undef BP_FILAS_FIJAR
#define BP_FILAS_FIJAR(x) __asm__("" : "+x"(x))
#elif defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#undef BP_FILAS_FIJAR
#define BP_FILAS_FIJAR(x) __asm__("" : "+w"(x))
#undef BP_MAS4
#define BP_MAS4(s, p, w) ((s) = (bp_v4f)vfmaq_n_f32((float32x4_t)(s), (float32x4_t)(p), (w)))
#endif

#if defined(KRIPTA_K40) && defined(__aarch64__) && !defined(__AVX2__)
#define BP_K40_SUMAR bp_k40_sum_rgb_neon
/* K40: suma exacta de los canales de n>=16 pixeles RGB8 contiguos en p[0 .. 3n).
 *  - Cada bloque de 16 px: LD3 + un UADALP por canal (u8 -> pares en u16); cada
 *    carril u16 recibe <= 2*255 = 510 por bloque.
 *  - Resto r = n & 15 (si r>0): se recarga el bloque [n-16, n) (siempre dentro del
 *    intervalo, pues n>=16) y se anulan con mascara exacta sus 16-r primeros
 *    carriles, ya sumados. Sin cola escalar ni salto dependiente de r.
 *  - Los acumuladores u16 se vacian a u64 (UADDLV) como mucho cada
 *    BP_K40_CHUNK_BLOCKS bloques completos + 1 bloque de resto: sin desbordamiento
 *    para cualquier n (limite general, no ligado a ningun ancho concreto). */
#define BP_K40_CHUNK_BLOCKS ((int)(65535 / (2 * 255)) - 1)
_Static_assert((BP_K40_CHUNK_BLOCKS + 1) * 2 * 255 <= 65535,
               "K40: acumuladores u16 desbordarian");
static inline void bp_k40_sum_rgb_neon(const uint8_t * restrict p, int n,
                                       uint64_t *out_r, uint64_t *out_g,
                                       uint64_t *out_b) {
    /* tail_mask[r + i] == 0xFF  <=>  i >= 16 - r  (carril aun no sumado) */
    static const uint8_t tail_mask[32] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
    };
    int nblk = n >> 4;
    const int rem = n & 15;
    const uint8_t * restrict q = p;
    uint64_t sr = 0, sg = 0, sb = 0;
    for (;;) {
        int nb = nblk < BP_K40_CHUNK_BLOCKS ? nblk : BP_K40_CHUNK_BLOCKS;
        nblk -= nb;
        /* Dos juegos de acumuladores para dos cadenas de dependencia
         * independientes; su suma tampoco desborda (<= 128 bloques en total). */
        uint16x8_t r0 = vdupq_n_u16(0), g0 = r0, b0 = r0;
        uint16x8_t r1 = r0, g1 = r0, b1 = r0;
        for (; nb >= 2; nb -= 2, q += 96) {
            uint8x16x3_t x = vld3q_u8(q);
            uint8x16x3_t y = vld3q_u8(q + 48);
            r0 = vpadalq_u8(r0, x.val[0]);
            g0 = vpadalq_u8(g0, x.val[1]);
            b0 = vpadalq_u8(b0, x.val[2]);
            r1 = vpadalq_u8(r1, y.val[0]);
            g1 = vpadalq_u8(g1, y.val[1]);
            b1 = vpadalq_u8(b1, y.val[2]);
        }
        if (nb) {
            uint8x16x3_t x = vld3q_u8(q);
            q += 48;
            r0 = vpadalq_u8(r0, x.val[0]);
            g0 = vpadalq_u8(g0, x.val[1]);
            b0 = vpadalq_u8(b0, x.val[2]);
        }
        if (nblk == 0) {
            if (rem) {
                const uint8x16_t m = vld1q_u8(tail_mask + rem);
                uint8x16x3_t t = vld3q_u8(p + (size_t)(n - 16) * 3u);
                r1 = vpadalq_u8(r1, vandq_u8(t.val[0], m));
                g1 = vpadalq_u8(g1, vandq_u8(t.val[1], m));
                b1 = vpadalq_u8(b1, vandq_u8(t.val[2], m));
            }
            sr += vaddlvq_u16(vaddq_u16(r0, r1));
            sg += vaddlvq_u16(vaddq_u16(g0, g1));
            sb += vaddlvq_u16(vaddq_u16(b0, b1));
            break;
        }
        sr += vaddlvq_u16(vaddq_u16(r0, r1));
        sg += vaddlvq_u16(vaddq_u16(g0, g1));
        sb += vaddlvq_u16(vaddq_u16(b0, b1));
    }
    *out_r += sr;
    *out_g += sg;
    *out_b += sb;
}
#elif defined(__x86_64__)
#define BP_K40_SUMAR bp_k40_sum_rgb_x86
static inline __m128i bp_k40_lee(const uint8_t *p, int t) { return _mm_loadu_si128((const __m128i *)(const void *)p + t); }
static inline uint64_t bp_k40_total(__m128i a) {
    return (uint64_t)_mm_cvtsi128_si64(a) + (uint64_t)_mm_cvtsi128_si64(_mm_unpackhi_epi64(a, a));
}
/* Suma en a[k] el canal k de los 16 píxeles RGB8 de v (3 vectores). m[r]: las posiciones j con j % 3 = r; las del canal k
 * en el vector t son las de r = (k + 2 * t) % 3. Cada canal se junta en un vector con máscaras disjuntas y psadbw lo suma. */
static inline __attribute__((always_inline)) void bp_k40_canales(__m128i a[3], __m128i v0, __m128i v1, __m128i v2,
                                                                 const __m128i m[3]) {
#define BP_K40_CANAL(k) a[k] = _mm_add_epi64(a[k], _mm_sad_epu8(_mm_or_si128(_mm_or_si128( \
        _mm_and_si128(v0, m[k]), _mm_and_si128(v1, m[((k) + 2) % 3])), \
        _mm_and_si128(v2, m[((k) + 4) % 3])), _mm_setzero_si128()))
    BP_K40_CANAL(0);
    BP_K40_CANAL(1);
    BP_K40_CANAL(2);
#undef BP_K40_CANAL
}
/* Lo mismo que bp_k40_sum_rgb_neon con SSE2 (n >= 16). Los n % 16 del final, con los 16 últimos y los ya sumados a cero
 * (sin_sumar + 3 * r: solo los r últimos píxeles). */
static inline void bp_k40_sum_rgb_x86(const uint8_t * restrict p, int n, uint64_t *out_r, uint64_t *out_g, uint64_t *out_b) {
    static const uint8_t sin_sumar[96] = {
        [48] = 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    const __m128i m0 = _mm_setr_epi8(-1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1);
    const __m128i m[3] = {m0, _mm_slli_si128(m0, 1), _mm_slli_si128(m0, 2)};
    __m128i a[3] = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128()};
    const uint8_t *q = p;
    for (int k = n >> 4; k > 0; k--, q += 48) bp_k40_canales(a, bp_k40_lee(q, 0), bp_k40_lee(q, 1), bp_k40_lee(q, 2), m);
    if (n & 15) {
        const uint8_t *t = sin_sumar + 3 * (n & 15);
        q = p + (size_t)(n - 16) * 3u;
        bp_k40_canales(a, _mm_and_si128(bp_k40_lee(q, 0), bp_k40_lee(t, 0)),
                       _mm_and_si128(bp_k40_lee(q, 1), bp_k40_lee(t, 1)),
                       _mm_and_si128(bp_k40_lee(q, 2), bp_k40_lee(t, 2)), m);
    }
    *out_r += bp_k40_total(a[0]);
    *out_g += bp_k40_total(a[1]);
    *out_b += bp_k40_total(a[2]);
}
#endif

static inline void bp_accum_span_rgb(const uint8_t * restrict row_ptr, int sx0, int sx1,
                                       uint64_t * restrict dst_acc, bp_cs_type cs,
                                       const uint8_t * restrict palette, kripta_cmyk8 *cmyk) {
    int n = sx1 - sx0;
    uint64_t sr64 = 0, sg64 = 0, sb64 = 0;

    if (cs == BP_CS_RGB) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0 * 3u;
        int sx = 0;
#if defined(BP_K40_SUMAR)
        if (n >= 16) {
            BP_K40_SUMAR(p, n, &sr64, &sg64, &sb64);
            sx = n; /* la cola escalar de abajo queda vacia */
        }
#elif defined(__ARM_NEON) || defined(__aarch64__)
        if (n >= 16) {
            uint64x2_t acc_r = vdupq_n_u64(0);
            uint64x2_t acc_g = vdupq_n_u64(0);
            uint64x2_t acc_b = vdupq_n_u64(0);
            while (sx + 16 <= n) {
                int chunk_end = n - ((n - sx) & 15);
                if (chunk_end - sx > 1048576) chunk_end = sx + 1048576;
                uint32x4_t r32 = vdupq_n_u32(0);
                uint32x4_t g32 = vdupq_n_u32(0);
                uint32x4_t b32 = vdupq_n_u32(0);
                for (; sx < chunk_end; sx += 16, p += 48) {
                    uint8x16x3_t rgb = vld3q_u8(p);
                    r32 = vpadalq_u16(r32, vpaddlq_u8(rgb.val[0]));
                    g32 = vpadalq_u16(g32, vpaddlq_u8(rgb.val[1]));
                    b32 = vpadalq_u16(b32, vpaddlq_u8(rgb.val[2]));
                }
                acc_r = vpadalq_u32(acc_r, r32);
                acc_g = vpadalq_u32(acc_g, g32);
                acc_b = vpadalq_u32(acc_b, b32);
            }
            sr64 = vaddvq_u64(acc_r);
            sg64 = vaddvq_u64(acc_g);
            sb64 = vaddvq_u64(acc_b);
        }
#endif
        if (n - sx <= 16000000) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (; sx < n; sx++, p += 3) {
                sr += p[0];
                sg += p[1];
                sb += p[2];
            }
            sr64 += sr; sg64 += sg; sb64 += sb;
        } else {
            for (; sx < n; sx++, p += 3) {
                sr64 += p[0];
                sg64 += p[1];
                sb64 += p[2];
            }
        }
    } else if (cs == BP_CS_GRAY) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0;
        if (n <= 16000000) {
            uint32_t sr = 0;
            for (int sx = 0; sx < n; sx++) sr += p[sx];
            sr64 = sg64 = sb64 = sr;
        } else {
            for (int sx = 0; sx < n; sx++) sr64 += p[sx];
            sg64 = sb64 = sr64;
        }
    } else if (cs == BP_CS_CMYK) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0 * 4u;
        for (int sx = 0; sx < n; sx++, p += 4) {
            const uint32_t rgb = kripta_cmyk8_rgb(cmyk, p);
            sr64 += rgb & 255u;
            sg64 += rgb >> 8 & 255u;
            sb64 += rgb >> 16 & 255u;
        }
    } else if (cs == BP_CS_INDEXED) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0;
        for (int sx = 0; sx < n; sx++) {
            const uint8_t *rgb = palette + (size_t)p[sx] * 3u;
            sr64 += rgb[0];
            sg64 += rgb[1];
            sb64 += rgb[2];
        }
    }

    dst_acc[0] += sr64;
    dst_acc[1] += sg64;
    dst_acc[2] += sb64;
    dst_acc[3] += (uint64_t)n;
}

/* El color de una muestra de la imagen info, de sus componentes calibradas a RGB. */
static inline void bp_imagen_cal(const bp_image_info *info, float *r, float *g, float *b) {
    float c[3] = {*r, *g, *b};
    if (info->cal_tabla) kripta_cal_tabla_rgb(info->cal_tabla, c);
    else kripta_cal_rgb(&info->cal, c);
    *r = c[0];
    *g = c[1];
    *b = c[2];
}

/* Compone una fila de celdas {r, g, b, peso}: el color es la suma entre el peso. Con cob > 0, el peso por cob es la
 * parte del píxel que cubre la imagen (menos de 1 en sus bordes) y multiplica al alfa; con 0, el píxel es entero. */
static inline void bp_composite_accum_row(bp_surface *surf, int sy, int dx0, int dst_w,
                                          const uint64_t * restrict row_acc,
                                          const bp_image_info *info, float alpha,
                                          bp_blend_mode bm, bool apply_decode, double cob) {
    int base = sy * surf->w + dx0;
    for (int dx = 0; dx < dst_w; dx++) {
        const uint64_t *cell = row_acc + (size_t)dx * 4u;
        uint64_t cnt = cell[3];
        if (cnt == 0) continue;
        /* Los pesos van redondeados: a menos de un cuarto de nivel de 8 bits del píxel entero, es entero. */
        float cubierto = (float)((double)cnt * cob);
        float a = (cob > 0.0 && cubierto < 0.999f) ? alpha * cubierto : alpha;

        float inv = 1.0f / ((float)cnt * 255.0f);
        float r = (float)cell[0] * inv;
        float g = (float)cell[1] * inv;
        float b = (float)cell[2] * inv;

        if (apply_decode) {
            if (info->cs_type == BP_CS_GRAY) {
                float v = (float)(info->dmin[0] + (double)r * (info->dmax[0] - info->dmin[0]));
                r = g = b = bp_clampf(v, 0.0f, 1.0f);
            } else {
                r = bp_clampf((float)(info->dmin[0] + (double)r * (info->dmax[0] - info->dmin[0])), 0.0f, 1.0f);
                g = bp_clampf((float)(info->dmin[1] + (double)g * (info->dmax[1] - info->dmin[1])), 0.0f, 1.0f);
                b = bp_clampf((float)(info->dmin[2] + (double)b * (info->dmax[2] - info->dmin[2])), 0.0f, 1.0f);
            }
        }
        if (info->cal.hay) bp_imagen_cal(info, &r, &g, &b); /* a la media de lo que cae en el píxel */

        if (surf->rgba8_direct && !surf->rgba) {
            uint8_t *d = surf->rgba8_direct + (size_t)(base + dx) * 4u;
            if (a >= 0.9999f && bm == BP_BM_NORMAL) {
                d[0] = bp_canal8(r);
                d[1] = bp_canal8(g);
                d[2] = bp_canal8(b);
                d[3] = 255u;
            } else {
                float inv_a = 1.0f - a;
                d[0] = bp_canal8(r * a + ((float)d[0] / 255.0f) * inv_a);
                d[1] = bp_canal8(g * a + ((float)d[1] / 255.0f) * inv_a);
                d[2] = bp_canal8(b * a + ((float)d[2] / 255.0f) * inv_a);
                d[3] = 255u;
            }
        } else {
            bp_composite_pixel(surf, base + dx, r, g, b, a, bm);
        }
    }
}

/* ==================== Reparto por área ==================== */

/* Bits del peso de una fila o columna entera de la imagen en la media por área (menos si las sumas no cabrían). */
#define BP_REPARTO_BITS 15

/* Lo que cae en una columna de celdas: las columnas enteras [s, e) de la imagen y las partidas con la celda anterior
 * y con la siguiente (-1 si no hay), cada una con la parte de su peso que toca aquí. */
typedef struct bp_reparto_col {
    int s, e;
    int izq, der;
    uint32_t peso_izq, peso_der;
} bp_reparto_col;

/* Cómo se reparte una imagen alineada con los ejes entre los píxeles (celdas). Si está reducida en los dos ejes, cada
 * fila y cada columna pesa 1 << bits y se divide entre las dos celdas que pisa según lo que cae en cada una: la celda
 * recibe la media por área exacta. Si no, bits = 0 y cada una va entera a la celda de su centro. */
typedef struct bp_reparto {
    int bits;
    double cob;              /* píxeles que cubre una unidad de peso; 0 con bits = 0 */
    bp_mat ctm;
    int64_t img_h;
    int dy0;
    bp_reparto_col *cols;    /* una por celda */
    int sumas;               /* las sumas {r, g, b, peso} de una fila: una por celda o, estrecha, una por columna */
    bool estrecha;           /* bp_reparto_estrechar */
    uint64_t *celdas;        /* estrecha, sitio para una fila de celdas */
} bp_reparto;

/* Celda en la que empieza la muestra i de n, que ocupa de trans + escala * i / n a trans + escala * (i + 1) / n (a lo
 * sumo un píxel), y en *sig la parte de su peso `uno` que cae en la celda siguiente. */
static inline int bp_reparto_muestra(double escala, double trans, int64_t n, int64_t i, uint32_t uno, uint32_t *sig) {
    double a = escala * ((double)i / (double)n) + trans;
    double b = escala * ((double)(i + 1) / (double)n) + trans;
    if (a > b) {
        double t = a;
        a = b;
        b = t;
    }
    double c = floor(a), corte = c + 1.0;
    *sig = 0;
    if (b > corte) {
        uint32_t p = (uint32_t)((b - corte) / (b - a) * (double)uno + 0.5);
        if (p >= uno) return bp_ent(corte);
        *sig = p;
    }
    return bp_ent(c);
}

/* Celda (relativa a dy0) de la fila r y, en *sig, el peso que va a la siguiente. Fuera de línea: todas las rutas y
 * todos los hilos reparten cada fila con las mismas operaciones. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static int bp_reparto_fila(const bp_reparto *rp, int64_t r, uint32_t *sig) {
    const bp_mat *m = &rp->ctm;
    if (rp->bits > 0) return bp_reparto_muestra(-m->d, m->d + m->f, rp->img_h, r, 1u << rp->bits, sig) - rp->dy0;
    double v = 1.0 - ((double)r + 0.5) / (double)rp->img_h;
    *sig = 0;
    return bp_ent(floor(m->d * v + m->f)) - rp->dy0;
}

/* Prepara el reparto de la imagen (alineada con los ejes) entre dst_w celdas desde (dx0, dy0). false: sin memoria. */
static bool bp_reparto_iniciar(bp_reparto *rp, const bp_image_info *info, bp_mat ctm, int dx0, int dy0, int dst_w) {
    const int64_t w = info->img_w, h = info->img_h;
    memset(rp, 0, sizeof(*rp));
    rp->ctm = ctm;
    rp->img_h = h;
    rp->dy0 = dy0;
    rp->sumas = dst_w;
    rp->cols = (bp_reparto_col *)malloc((size_t)dst_w * sizeof(bp_reparto_col));
    if (!rp->cols) return false;
    for (int dx = 0; dx < dst_w; dx++) rp->cols[dx] = (bp_reparto_col){0, 0, -1, -1, 0, 0};

    if (fabs(ctm.a) <= (double)w && fabs(ctm.d) <= (double)h) {
        /* La suma de una celda, a lo sumo 255 por sus muestras por 4^bits, cabe en 64 bits. */
        double nx = fmin((double)w, (double)w / fabs(ctm.a) + 2.0), ny = fmin((double)h, (double)h / fabs(ctm.d) + 2.0);
        rp->bits = BP_REPARTO_BITS;
        while (rp->bits > 1 && 255.0 * nx * ny * ldexp(1.0, 2 * rp->bits) >= 9e18) rp->bits--;
        const uint32_t uno = 1u << rp->bits;
        rp->cob = fabs(ctm.a) / (double)w * (fabs(ctm.d) / (double)h) / ((double)uno * (double)uno);
        for (int64_t col = 0; col < w; col++) {
            uint32_t sig;
            int dx = bp_reparto_muestra(ctm.a, ctm.e, w, col, uno, &sig) - dx0;
            if (sig) {
                if (dx >= 0 && dx < dst_w) {
                    rp->cols[dx].der = (int)col;
                    rp->cols[dx].peso_der = uno - sig;
                }
                if (dx + 1 >= 0 && dx + 1 < dst_w) {
                    rp->cols[dx + 1].izq = (int)col;
                    rp->cols[dx + 1].peso_izq = sig;
                }
            } else if (dx >= 0 && dx < dst_w) {
                if (rp->cols[dx].s >= rp->cols[dx].e) rp->cols[dx].s = (int)col;
                rp->cols[dx].e = (int)col + 1;
            }
        }
        return true;
    }

    int *s = (int *)malloc((size_t)dst_w * 2u * sizeof(int));
    if (!s) return false;
    bp_compute_axis_spans(w, ctm.a, ctm.e, dx0, dst_w, s, s + dst_w);
    for (int dx = 0; dx < dst_w; dx++) {
        rp->cols[dx].s = s[dx];
        rp->cols[dx].e = s[dst_w + dx];
    }
    free(s);
    return true;
}

/* Suma cada una de las n primeras columnas de la fila en su {r, g, b, cuántas}. */
static void bp_sumar_columnas(const uint8_t *fila, int n, const bp_image_info *info, uint64_t *sumas) {
    kripta_cmyk8 cmyk = {0};
    for (int c = 0; c < n; c++) bp_accum_span_rgb(fila, c, c + 1, sumas + (size_t)c * 4u, info->cs_type, info->palette, &cmyk);
}

/* Con menos columnas que celdas, las filas de la imagen se suman por columnas, y a las celdas pasa solo la suma: son enteros
 * y sale lo mismo, pero una imagen de tres columnas y millones de filas no recorre la página en cada una. */
static bool bp_reparto_estrechar(bp_reparto *rp, int64_t img_w, int dst_w) {
    if (img_w >= dst_w) return true;
    rp->celdas = (uint64_t *)malloc((size_t)dst_w * 4u * sizeof(uint64_t));
    if (!rp->celdas) return false;
    rp->estrecha = true;
    rp->sumas = (int)img_w;
    return true;
}

static void bp_reparto_soltar(bp_reparto *rp) {
    free(rp->cols);
    free(rp->celdas);
    rp->cols = NULL;
    rp->celdas = NULL;
}

/* Las celdas de una fila de salida, de sus sumas. De un hilo a la vez. */
static const uint64_t *bp_reparto_celdas(const bp_reparto *rp, const uint64_t *sumas, int dst_w) {
    if (!rp->estrecha) return sumas;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        uint64_t *d = rp->celdas + (size_t)dx * 4u;
        for (int k = 0; k < 4; k++) {
            uint64_t t = 0;
            for (int i = c->s; i < c->e; i++) t += sumas[(size_t)i * 4u + (size_t)k];
            t <<= rp->bits;
            if (c->izq >= 0) t += sumas[(size_t)c->izq * 4u + (size_t)k] * c->peso_izq;
            if (c->der >= 0) t += sumas[(size_t)c->der * 4u + (size_t)k] * c->peso_der;
            d[k] = t;
        }
    }
    return rp->celdas;
}

/* Suma la fila de la imagen en sus celdas {r, g, b, peso}, con el peso horizontal de cada columna; estrecha, por columnas. */
static void bp_reparto_sumar(const bp_reparto *rp, const uint8_t *fila, int dst_w, const bp_image_info *info,
                             uint64_t * restrict celdas) {
    if (rp->estrecha) {
        bp_sumar_columnas(fila, rp->sumas, info, celdas);
        return;
    }
    kripta_cmyk8 cmyk = {0};
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        uint64_t t[4] = {0, 0, 0, 0}, borde[4] = {0, 0, 0, 0}, *d = celdas + (size_t)dx * 4u;
        if (c->s < c->e) bp_accum_span_rgb(fila, c->s, c->e, t, info->cs_type, info->palette, &cmyk);
        for (int k = 0; k < 4; k++) t[k] <<= rp->bits;
        if (c->izq >= 0) {
            bp_accum_span_rgb(fila, c->izq, c->izq + 1, borde, info->cs_type, info->palette, &cmyk);
            for (int k = 0; k < 4; k++) t[k] += borde[k] * c->peso_izq;
        }
        if (c->der >= 0) {
            memset(borde, 0, sizeof(borde));
            bp_accum_span_rgb(fila, c->der, c->der + 1, borde, info->cs_type, info->palette, &cmyk);
            for (int k = 0; k < 4; k++) t[k] += borde[k] * c->peso_der;
        }
        for (int k = 0; k < 4; k++) d[k] += t[k];
    }
}

/* Las celdas de salida (visibles) de la fila r en el orden en que las recorre la imagen, con su peso; devuelve cuántas
 * (0, 1 o 2). Así una fila de salida no se vuelve a tocar después de pasar a otra. */
static int bp_reparto_filas(const bp_reparto *rp, int64_t r, int dst_h, int dy[2], uint32_t peso[2]) {
    uint32_t sig;
    const int c = bp_reparto_fila(rp, r, &sig);
    const int primera = rp->ctm.d > 0.0;   /* la imagen baja: antes la celda siguiente */
    int n = 0;
    for (int k = 0; k < 2; k++) {
        const int siguiente = k ^ primera;
        const uint32_t p = siguiente ? sig : (1u << rp->bits) - sig;
        if (p == 0 || c + siguiente < 0 || c + siguiente >= dst_h) continue;
        dy[n] = c + siguiente;
        peso[n++] = p;
    }
    return n;
}

static void bp_reparto_acumular(uint64_t * restrict acc, const uint64_t * restrict fila, size_t n, uint32_t peso) {
    for (size_t i = 0; i < n; i++) acc[i] += fila[i] * peso;
}

/* La imagen girada un cuarto y sin ampliar: cada fila es una columna de celdas, y las que caen en la misma se suman antes de
 * pasar a accum; por celdas o, si tiene menos columnas, por columnas. */
typedef struct bp_girada {
    const bp_image_info *info;
    const int *s, *e;        /* de cada celda, sus columnas */
    int dst_w, dst_h, sumas;
    uint64_t *accum;
    pthread_mutex_t *mu;     /* 64, por filas de celdas; NULL con un hilo */
} bp_girada;

static void bp_girada_volcar(const bp_girada *g, int dx, uint64_t *sumas) {
    for (int dy = 0; dy < g->dst_h; dy++) {
        if (g->s[dy] >= g->e[dy]) continue;
        uint64_t t[4] = {0, 0, 0, 0};
        if (g->sumas < g->dst_h) {
            for (int i = g->s[dy]; i < g->e[dy]; i++)
                for (int k = 0; k < 4; k++) t[k] += sumas[(size_t)i * 4u + (size_t)k];
        } else {
            memcpy(t, sumas + (size_t)dy * 4u, sizeof(t));
        }
        if (g->mu) pthread_mutex_lock(&g->mu[dy & 63]);
        uint64_t *d = g->accum + ((size_t)dy * (size_t)g->dst_w + (size_t)dx) * 4u;
        for (int k = 0; k < 4; k++) d[k] += t[k];
        if (g->mu) pthread_mutex_unlock(&g->mu[dy & 63]);
    }
    memset(sumas, 0, (size_t)g->sumas * 4u * sizeof(uint64_t));
}

/* La fila de la columna de celdas px; en *cur, la que hay en sumas (-1, ninguna). */
static void bp_girada_fila(const bp_girada *g, double px, const uint8_t *fila, int *cur, uint64_t *sumas) {
    if (!(px >= 0.0 && px < (double)g->dst_w)) return;
    const int dx = (int)px;
    if (*cur != dx) {
        if (*cur >= 0) bp_girada_volcar(g, *cur, sumas);
        *cur = dx;
    }
    if (g->sumas < g->dst_h) {
        bp_sumar_columnas(fila, g->sumas, g->info, sumas);
        return;
    }
    kripta_cmyk8 cmyk = {0};
    for (int dy = 0; dy < g->dst_h; dy++)
        if (g->s[dy] < g->e[dy])
            bp_accum_span_rgb(fila, g->s[dy], g->e[dy], sumas + (size_t)dy * 4u, g->info->cs_type, g->info->palette, &cmyk);
}

/* ==================== Parallel Flate Giant-Image Fast Path ==================== */

/* La imagen va alineada con los ejes, o girada 90 grados (sus filas, en vertical). */
#define BP_CTM_ALINEADA(m) (fabs((m).b) < 1e-6 && fabs((m).c) < 1e-6 && fabs((m).a) > 1e-9 && fabs((m).d) > 1e-9)
#define BP_CTM_TRASPUESTA(m) (fabs((m).a) < 1e-6 && fabs((m).d) < 1e-6 && fabs((m).b) > 1e-9 && fabs((m).c) > 1e-9)

/* ==================== Imágenes enormes ampliadas, por filas ==================== */

/* Cada muestra de una imagen enorme va a la celda donde cae. Ampliada, hay celdas donde no cae ninguna, y hay que ir al
 * revés: de cada celda a sus muestras. Las filas siguen llegando de una en una y en cualquier orden, sin guardar la imagen,
 * y las sumas son de enteros: sale lo mismo con un hilo que con ocho, y con recorte que sin él.
 *  - Alineada o girada un cuarto, con la fila de más de un píxel: cada línea de celdas (una fila; girada, una columna)
 *    toma la fila de la imagen de su centro o, suave, las dos vecinas, cada una con su peso. A lo largo de la línea, la
 *    media de las muestras que caen en la celda o, si también está ampliada, igual que entre filas.
 *  - Oblicua, con muestras a más de medio píxel: cada muestra se parte en puntos a medio píxel como mucho, y así en todo
 *    píxel cae alguno. Si en el otro eje sobran, se suman antes en bloques: cuentan todas, y los puntos van con el tamaño
 *    de lo que se pinta. */
enum { BP_AMP_NO = 0, BP_AMP_ALINEADA, BP_AMP_TRASPUESTA, BP_AMP_OBLICUA };
#define BP_AMP_UNO 256          /* el peso de una fila o columna entera */
#define BP_AMP_SUAVE 2.0        /* desde esta ampliación, cada muestra es un rectángulo plano: como MuPDF; PDFium, algo después */
#define BP_AMP_DENSA 8.0        /* bloques de filas (o de columnas) por píxel si en el otro eje hay que partir las muestras... */
#define BP_AMP_BLOQUES 16.0     /* ...y, si la imagen es más fina que eso, en toda ella */
#define BP_AMP_PUNTOS 64.0      /* los puntos por píxel que se admiten para que el sesgo no se note */

typedef struct bp_ampliada {
    int modo;
    const bp_image_info *info;
    bp_mat ctm, inv;
    float alpha;
    bp_blend_mode bm;
    bool apply_decode, fallo;
    bp_surface *surf;
    int dx0, dy0, dst_w, dst_h;
    uint64_t *accum;            /* todas las celdas; alineada no hace falta */
    pthread_mutex_t mu[64];     /* por filas de celdas */
    int n;                      /* líneas; oblicua, bloques de filas que se ven */
    int largo;                  /* celdas de cada línea; oblicua, los bloques de columnas que caben en tmp */
    uint64_t **pend;            /* lo que espera más filas: una línea alineada o un bloque */
    int *hecho;                 /* el peso, o las filas, que ya tiene */
    bool *pintadas;             /* bp_fila_sin_pintar */
    /* alineada y traspuesta */
    int64_t *fila;              /* de cada línea, en el orden de la imagen, su primera fila... */
    int *sig;                   /* ...y lo que pesa la siguiente */
    int *cols;                  /* de cada celda, [s, e) y, si es suave, lo que pesa la columna s + 1 */
    /* oblicua */
    int64_t ka, kc;             /* partes de cada columna y de cada fila */
    int64_t junta_c, junta_f;   /* columnas y filas de cada bloque: 1, o su parte es 1 */
    int64_t nb;                 /* bloques de columnas de la imagen */
    int64_t f0;                 /* el primer bloque de filas que se ve */
    double s0, s1;              /* filas de la imagen que se ven */
} bp_ampliada;

/* Una fila de la superficie se compone una vez, aunque la imagen se quede a medias con varios hilos y se repita en serie:
 * true la primera vez que se pide la fila dy. */
static inline bool bp_fila_sin_pintar(bool *pintadas, int dy) {
    if (pintadas[dy]) return false;
    pintadas[dy] = true;
    return true;
}

static void bp_ampliada_soltar(bp_ampliada *A) {
    if (A->modo == BP_AMP_NO) return;
    for (int i = 0; A->pend && i < A->n; i++) free(A->pend[i]);
    free(A->pend);
    free(A->hecho);
    free(A->fila);
    free(A->sig);
    free(A->cols);
    free(A->accum);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&A->mu[i]);
    A->modo = BP_AMP_NO;
}

/* De la coordenada s (en muestras, de n) a la muestra primera y, si es suave, el peso de la siguiente. */
static inline int64_t bp_amp_muestra(double s, int64_t n, bool suave, int *sig) {
    *sig = 0;
    if (suave) s -= 0.5;
    if (!(s > 0.0)) return 0;
    if (s >= (double)(n - 1)) return n - 1;
    int64_t i = (int64_t)s;
    if (suave) *sig = (int)((s - (double)i) * BP_AMP_UNO + 0.5);
    if (*sig == BP_AMP_UNO) {
        *sig = 0;
        i++;
    }
    return i;
}

static bool bp_amp_lineas(bp_ampliada *A) {
    const bp_image_info *info = A->info;
    const bool tras = A->modo == BP_AMP_TRASPUESTA;
    const bp_mat m = A->ctm;
    const double ef = tras ? m.c : m.d, tf = tras ? m.e : m.f, ec = tras ? m.b : m.a, tc = tras ? m.f : m.e;
    const int o_lin = tras ? A->dx0 : A->dy0, o_cel = tras ? A->dy0 : A->dx0;
    const double w = (double)info->img_w, h = (double)info->img_h;
    const int n = A->n = tras ? A->dst_w : A->dst_h, largo = A->largo = tras ? A->dst_h : A->dst_w;
    const bool suave = info->cs_type != BP_CS_INDEXED && fmax(fabs(ef) / h, fabs(ec) / w) < BP_AMP_SUAVE;

    A->fila = (int64_t *)malloc((size_t)n * sizeof(int64_t));
    A->sig = (int *)malloc((size_t)n * sizeof(int));
    A->cols = (int *)malloc((size_t)largo * 3u * sizeof(int));
    int *se = (int *)malloc((size_t)largo * 2u * sizeof(int));
    if (tras) {
        A->accum = (uint64_t *)calloc((size_t)A->dst_w * (size_t)A->dst_h * 4u, sizeof(uint64_t));
    } else {
        A->pend = (uint64_t **)calloc((size_t)n, sizeof(uint64_t *));
        A->hecho = (int *)calloc((size_t)n, sizeof(int));
    }
    if (!A->fila || !A->sig || !A->cols || !se || (tras ? !A->accum : !A->pend || !A->hecho)) {
        free(se);
        return false;
    }
    for (int i = 0; i < n; i++) {
        const int k = ef < 0.0 ? i : n - 1 - i;
        const double v = ((double)(o_lin + k) + 0.5 - tf) / ef;
        A->fila[i] = bp_amp_muestra((1.0 - v) * h, info->img_h, suave, &A->sig[i]);
    }
    bp_compute_axis_spans(info->img_w, ec, tc, o_cel, largo, se, se + largo);
    for (int j = 0; j < largo; j++) {
        int *c = A->cols + 3 * j;
        c[0] = se[j];
        c[1] = se[largo + j];
        c[2] = 0;
        const double s = ((double)(o_cel + j) + 0.5 - tc) / ec * w;
        if (suave && fabs(ec) > w && s >= 0.0 && s < w) {
            c[0] = (int)bp_amp_muestra(s, info->img_w, true, &c[2]);
            c[1] = c[0] + 1;
        }
    }
    free(se);
    return true;
}

/* ancho, lo que mide una fila de la imagen, en píxeles, y alto, lo que mide ella en perpendicular. */
static bool bp_amp_puntos(bp_ampliada *A, double ancho, double alto) {
    const double w = (double)A->info->img_w, h = (double)A->info->img_h;
    const double diagonal = hypot((double)A->dst_w, (double)A->dst_h);
    A->accum = (uint64_t *)calloc((size_t)A->dst_w * (size_t)A->dst_h * 4u, sizeof(uint64_t));
    if (!A->accum) return false;
    /* Las filas que se ven, con un punto de margen: una parte de fila, y no una fila, que puede tener millones. */
    double s0 = h, s1 = 0.0;
    for (int i = 0; i < 4; i++) {
        double u, v;
        bp_mat_apply(A->inv, (double)A->dx0 + (i & 1 ? (double)A->dst_w : 0.0), (double)A->dy0 + (i & 2 ? (double)A->dst_h : 0.0), &u, &v);
        s0 = fmin(s0, (1.0 - v) * h);
        s1 = fmax(s1, (1.0 - v) * h);
    }

    const double jc = A->ka == 1 ? w / fmax(ancho * BP_AMP_DENSA, BP_AMP_BLOQUES) : 1.0;
    if (jc >= 2.0) A->junta_c = (int64_t)jc;
    A->nb = (A->info->img_w + A->junta_c - 1) / A->junta_c;
    /* De una línea se ve como mucho la diagonal, y de un bloque al siguiente hay más de un dieciseisavo de píxel, salvo que
     * toda la fila sean unos pocos. En tmp cabe el doble: las partes de una fila sesgada se corren, y así se suman menos veces. */
    const double ven = 2.0 * BP_AMP_DENSA * diagonal + 40.0;
    A->largo = (int)fmin((double)A->nb, 2.0 * ven);

    /* Con sesgo, de una línea a la siguiente la imagen se corre: que sea poco también a lo largo de su columna, partiendo
     * más las filas o juntando menos, mientras los puntos no sean demasiados. Se cuentan por píxel, y no los que caben en la
     * superficie, para que un trozo de la página salga como la página. */
    const double largo_col = hypot(A->ctm.c, A->ctm.d), puntos = (double)A->nb * (double)A->ka / fmax(ancho, 1.0);
    const double caben = BP_AMP_PUNTOS / puntos * fmax(alto, 1.0); /* líneas en toda la imagen */
    const double kc = fmin(fmin(ceil(2.0 * largo_col / h), floor(caben / h)), 1e12);
    if (kc > (double)A->kc) A->kc = (int64_t)kc;
    A->s0 = s0 - 2.0 / (double)A->kc;
    A->s1 = s1 + 2.0 / (double)A->kc;
    s0 = fmin(fmax(floor(A->s0), 0.0), h);
    s1 = fmin(fmax(ceil(A->s1), s0), h);
    if (A->kc == 1) {
        const double jf = h / fmin(fmax(largo_col * BP_AMP_DENSA, BP_AMP_BLOQUES), caben);
        if (jf >= 2.0) A->junta_f = (int64_t)jf;
    }
    A->f0 = (int64_t)s0 / A->junta_f;
    if (A->junta_f > 1) {
        A->n = (int)(((int64_t)s1 + A->junta_f - 1) / A->junta_f - A->f0);
        if (A->n < 0) A->n = 0;
        A->pend = (uint64_t **)calloc((size_t)A->n + 1u, sizeof(uint64_t *));
        A->hecho = (int *)calloc((size_t)A->n + 1u, sizeof(int));
        if (!A->pend || !A->hecho) return false;
    }
    return true;
}

/* Deja en A lo que hace falta para pintar por filas la imagen ampliada: 1; 0 si no lo está (A->modo, BP_AMP_NO) y -1 sin
 * memoria. */
static int bp_ampliada_iniciar(bp_ampliada *A, const bp_image_info *info, bp_mat ctm, float alpha, bp_blend_mode bm,
                               bp_surface *surf, int dx0, int dy0, int dst_w, int dst_h, bool *pintadas) {
    memset(A, 0, sizeof(*A));
    const double w = (double)info->img_w, h = (double)info->img_h;
    double ancho = 0.0, alto = 0.0;
    int modo = BP_AMP_NO;
    int64_t ka = 1, kc = 1;
    if (BP_CTM_ALINEADA(ctm)) {
        if (fabs(ctm.d) > h) modo = BP_AMP_ALINEADA;
    } else if (BP_CTM_TRASPUESTA(ctm)) {
        if (fabs(ctm.c) > h) modo = BP_AMP_TRASPUESTA;
    } else {
        /* El ancho de la imagen y su alto en perpendicular, en píxeles. */
        ancho = hypot(ctm.a, ctm.b);
        alto = ancho > 0.0 ? fabs(ctm.a * ctm.d - ctm.b * ctm.c) / ancho : 0.0;
        if ((ancho > 0.5 * w || alto > 0.5 * h) && ancho < 1e12 && alto < 1e12 && bp_mat_invert(ctm, &A->inv)) {
            modo = BP_AMP_OBLICUA;
            if (ancho > 0.5 * w) ka = (int64_t)ceil(2.0 * ancho / w);
            if (alto > 0.5 * h) kc = (int64_t)ceil(2.0 * alto / h);
        }
    }
    if (modo == BP_AMP_NO) return 0;
    A->modo = modo;
    A->info = info;
    A->ctm = ctm;
    A->alpha = alpha;
    A->bm = bm;
    A->apply_decode = !info->is_default_decode && (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY);
    A->surf = surf;
    A->pintadas = pintadas;
    A->dx0 = dx0;
    A->dy0 = dy0;
    A->dst_w = dst_w;
    A->dst_h = dst_h;
    A->ka = ka;
    A->kc = kc;
    A->junta_c = A->junta_f = 1;
    for (int i = 0; i < 64; i++) pthread_mutex_init(&A->mu[i], NULL);
    if (modo == BP_AMP_OBLICUA ? bp_amp_puntos(A, ancho, alto) : bp_amp_lineas(A)) return 1;
    bp_ampliada_soltar(A);
    return -1;
}

static void bp_amp_componer(const bp_ampliada *A, int dy, const uint64_t *celdas) {
    if (!bp_fila_sin_pintar(A->pintadas, dy)) return;
    bp_composite_accum_row(A->surf, A->dy0 + dy, A->dx0, A->dst_w, celdas, A->info, A->alpha, A->bm, A->apply_decode, 0.0);
}

/* Los puntos t de [*t0, *t1) que pueden caer en [0, largo) si t está en x0 + (t + 0,5) * paso. */
static inline void bp_amp_recorta(double x0, double paso, int largo, double *t0, double *t1) {
    if (fabs(paso) < 1e-12) {
        if (x0 < -1.0 || x0 > (double)largo + 1.0) *t1 = *t0;
        return;
    }
    const double p = -x0 / paso - 0.5, q = ((double)largo - x0) / paso - 0.5;
    *t0 = fmax(*t0, floor(fmin(p, q)) - 1.0);
    *t1 = fmin(*t1, ceil(fmax(p, q)) + 2.0);
}

/* Lo que se ve de la línea de la imagen de altura v: sus puntos [t0, t1), que salen de los bloques de columnas [c0, c1). */
typedef struct bp_amp_linea {
    double x0, y0;
    int64_t t0, t1, c0, c1;
} bp_amp_linea;

static bool bp_amp_ver(const bp_ampliada *A, double v, bp_amp_linea *l) {
    /* De un punto al siguiente: una parte de columna o un bloque de columnas. */
    const double paso = (double)A->junta_c / ((double)A->info->img_w * (double)A->ka);
    l->x0 = A->ctm.c * v + A->ctm.e;
    l->y0 = A->ctm.d * v + A->ctm.f;
    double t0 = 0.0, t1 = (double)(A->nb * A->ka);
    bp_amp_recorta(l->x0 - (double)A->dx0, A->ctm.a * paso, A->dst_w, &t0, &t1);
    bp_amp_recorta(l->y0 - (double)A->dy0, A->ctm.b * paso, A->dst_h, &t0, &t1);
    if (!(t0 < t1)) return false;
    l->t0 = (int64_t)t0;
    l->t1 = (int64_t)t1;
    l->c0 = l->t0 / A->ka;
    l->c1 = (l->t1 - 1) / A->ka + 1;
    if (l->c1 - l->c0 > A->largo) { /* no pasa: caben (bp_amp_puntos) */
        l->c1 = l->c0 + A->largo;
        l->t1 = l->c1 * A->ka;
    }
    return true;
}

/* El bloque de filas que un hilo está sumando en su tmp: a los demás les llega de una vez. */
typedef struct bp_amp_mano {
    int i;                   /* -1, ninguno */
    int filas, total;        /* las que lleva y las que tiene el bloque; 0 si no se ve */
    bp_amp_linea l;
} bp_amp_mano;
#define BP_AMP_MANO {-1, 0, 0, {0.0, 0.0, 0, 0, 0, 0}}

/* Añade las sumas de los bloques de columnas [c0, c1) de una fila. */
static void bp_amp_bloques(const bp_ampliada *A, const uint8_t *fila, int64_t c0, int64_t c1, uint64_t *tmp) {
    const bp_image_info *info = A->info;
    kripta_cmyk8 cmyk = {0};
    for (int64_t c = c0; c < c1; c++) {
        const int64_t a = c * A->junta_c, b = a + A->junta_c < info->img_w ? a + A->junta_c : info->img_w;
        bp_accum_span_rgb(fila, (int)a, (int)b, tmp + (size_t)(c - c0) * 4u, info->cs_type, info->palette, &cmyk);
    }
}

/* Reparte entre las celdas los puntos de la línea l; bloques, las sumas de sus columnas desde el bloque c0. */
static void bp_amp_puntear(bp_ampliada *A, const bp_amp_linea *l, const uint64_t *bloques, int64_t c0) {
    const double paso = (double)A->junta_c / ((double)A->info->img_w * (double)A->ka), sx = A->ctm.a * paso, sy = A->ctm.b * paso;
    /* El último bloque puede tener menos columnas, y su centro va antes. */
    const int64_t ultimo = A->junta_c > 1 ? A->nb - 1 : -1;
    const double medio = 0.5 * ((double)ultimo + (double)A->info->img_w / (double)A->junta_c);
    int cerrada = -1;
    for (int64_t t = l->t0; t < l->t1; t++) {
        const double p = t == ultimo ? medio : (double)t + 0.5;
        const int dx = bp_ent(floor(l->x0 + p * sx)) - A->dx0, dy = bp_ent(floor(l->y0 + p * sy)) - A->dy0;
        if ((unsigned)dx >= (unsigned)A->dst_w || (unsigned)dy >= (unsigned)A->dst_h) continue;
        const uint64_t *c = bloques + (size_t)((A->ka == 1 ? t : t / A->ka) - c0) * 4u;
        if ((dy & 63) != cerrada) {
            if (cerrada >= 0) pthread_mutex_unlock(&A->mu[cerrada]);
            cerrada = dy & 63;
            pthread_mutex_lock(&A->mu[cerrada]);
        }
        uint64_t *d = A->accum + ((size_t)dy * (size_t)A->dst_w + (size_t)dx) * 4u;
        for (int k = 0; k < 4; k++) d[k] += c[k];
    }
    if (cerrada >= 0) pthread_mutex_unlock(&A->mu[cerrada]);
}

/* Suma los n_u64 de tmp, con el peso p, a lo que espera en i, que lleva hechos otros `mas`; si con eso llega a total, lo
 * devuelve y ya no espera. */
static uint64_t *bp_amp_esperar(bp_ampliada *A, int i, const uint64_t *tmp, size_t n_u64, uint32_t p, int mas, int total) {
    uint64_t *listo = NULL;
    pthread_mutex_lock(&A->mu[i & 63]);
    if (!A->pend[i]) A->pend[i] = (uint64_t *)calloc(n_u64, sizeof(uint64_t));
    if (A->pend[i]) {
        bp_reparto_acumular(A->pend[i], tmp, n_u64, p);
        A->hecho[i] += mas;
        if (A->hecho[i] == total) {
            listo = A->pend[i];
            A->pend[i] = NULL;
        }
    } else {
        __atomic_store_n(&A->fallo, true, __ATOMIC_RELAXED);
    }
    pthread_mutex_unlock(&A->mu[i & 63]);
    return listo;
}

/* Las filas del bloque i, y su línea en l, la del medio. 0 si no se ve. */
static int bp_amp_bloque_filas(const bp_ampliada *A, int i, bp_amp_linea *l) {
    const int64_t r = (A->f0 + i) * A->junta_f, h = A->info->img_h, n = h - r < A->junta_f ? h - r : A->junta_f;
    return bp_amp_ver(A, 1.0 - ((double)r + 0.5 * (double)n) / (double)h, l) ? (int)n : 0;
}

/* Entrega el bloque que hay en tmp, si lo hay. */
static void bp_amp_entregar(bp_ampliada *A, const uint64_t *tmp, bp_amp_mano *m) {
    if (m->filas > 0 && m->filas == m->total) {
        bp_amp_puntear(A, &m->l, tmp, m->l.c0);
    } else if (m->filas > 0) {
        uint64_t *listo = bp_amp_esperar(A, m->i, tmp, (size_t)(m->l.c1 - m->l.c0) * 4u, 1, m->filas, m->total);
        if (listo) bp_amp_puntear(A, &m->l, listo, m->l.c0);
        free(listo);
    }
    m->i = -1;
    m->filas = 0;
}

static void bp_amp_fila_oblicua(bp_ampliada *A, int64_t r, const uint8_t *fila, uint64_t *tmp, bp_amp_mano *m) {
    bp_amp_linea l, o;
    if (A->junta_f > 1) {
        const int64_t i = r / A->junta_f - A->f0;
        if (i < 0 || i >= A->n) return;
        if (m->i != (int)i) {
            bp_amp_entregar(A, tmp, m);
            m->i = (int)i;
            m->total = bp_amp_bloque_filas(A, (int)i, &m->l);
            if (m->total > 0) memset(tmp, 0, (size_t)(m->l.c1 - m->l.c0) * 4u * sizeof(uint64_t));
        }
        if (m->total == 0) return;
        bp_amp_bloques(A, fila, m->l.c0, m->l.c1, tmp);
        m->filas++;
        return;
    }
    if ((double)(r + 1) < A->s0 || (double)r > A->s1) return;
    const double kc = (double)A->kc, h = (double)A->info->img_h;
    const int64_t j0 = (int64_t)fmax(0.0, floor((A->s0 - (double)r) * kc) - 1.0);
    const int64_t j1 = (int64_t)fmin(kc, ceil((A->s1 - (double)r) * kc) + 1.0);
    int64_t c0 = 0, c1 = 0; /* los bloques que hay en tmp */
#define BP_AMP_V(j) (1.0 - ((double)r + ((double)(j) + 0.5) / kc) / h)
    for (int64_t j = j0; j < j1; j++) {
        if (!bp_amp_ver(A, BP_AMP_V(j), &l)) continue;
        if (l.c0 < c0 || l.c1 > c1) { /* los suyos y los de las partes siguientes, hasta que no quepan */
            c0 = l.c0;
            c1 = l.c1;
            for (int64_t k = j + 1; k < j1; k++) {
                if (!bp_amp_ver(A, BP_AMP_V(k), &o)) continue;
                const int64_t a = o.c0 < c0 ? o.c0 : c0, b = o.c1 > c1 ? o.c1 : c1;
                if (b - a > A->largo) break;
                c0 = a;
                c1 = b;
            }
            memset(tmp, 0, (size_t)(c1 - c0) * 4u * sizeof(uint64_t));
            bp_amp_bloques(A, fila, c0, c1, tmp);
        }
        bp_amp_puntear(A, &l, tmp, c0);
    }
#undef BP_AMP_V
}

/* Reparte la fila r de la imagen; tmp, 4 enteros por cada uno de A->largo. Se puede llamar desde varios hilos, cada uno con
 * su tmp y su mano, y después de la última, bp_amp_entregar. */
static void bp_ampliada_fila(bp_ampliada *A, int64_t r, const uint8_t *fila, uint64_t *tmp, bp_amp_mano *mano) {
    if (A->modo == BP_AMP_OBLICUA) {
        bp_amp_fila_oblicua(A, r, fila, tmp, mano);
        return;
    }
    /* Las líneas [i0, i1) que llevan la fila r, como primera o como siguiente. */
    int i0 = 0, i1 = A->n;
    while (i0 < i1) {
        const int m = i0 + (i1 - i0) / 2;
        if (A->fila[m] < r - 1) i0 = m + 1;
        else i1 = m;
    }
    while (i0 < A->n && A->fila[i0] == r - 1 && A->sig[i0] == 0) i0++;
    for (i1 = i0; i1 < A->n && A->fila[i1] <= r;) i1++;
    if (i0 >= i1) return;

    const bp_image_info *info = A->info;
    kripta_cmyk8 cmyk = {0};
    memset(tmp, 0, (size_t)A->largo * 4u * sizeof(uint64_t));
    for (int j = 0; j < A->largo; j++) {
        const int *c = A->cols + 3 * j;
        uint64_t *d = tmp + (size_t)j * 4u;
        if (c[0] >= c[1]) continue;
        bp_accum_span_rgb(fila, c[0], c[1], d, info->cs_type, info->palette, &cmyk);
        if (c[2] == 0) continue;
        uint64_t s[4] = {0, 0, 0, 0};
        bp_accum_span_rgb(fila, c[0] + 1, c[0] + 2, s, info->cs_type, info->palette, &cmyk);
        for (int k = 0; k < 4; k++) d[k] = d[k] * (uint64_t)(BP_AMP_UNO - c[2]) + s[k] * (uint64_t)c[2];
    }

#define BP_AMP_PESO(i) (uint32_t)(A->fila[i] == r ? BP_AMP_UNO - A->sig[i] : A->sig[i])
    if (A->modo == BP_AMP_TRASPUESTA) {
        for (int j = 0; j < A->largo; j++) {
            const uint64_t *s = tmp + (size_t)j * 4u;
            if (s[3] == 0) continue;
            uint64_t *linea = A->accum + (size_t)j * (size_t)A->dst_w * 4u;
            pthread_mutex_lock(&A->mu[j & 63]);
            for (int i = i0; i < i1; i++) {
                uint64_t *d = linea + (size_t)(A->ctm.c < 0.0 ? i : A->n - 1 - i) * 4u;
                const uint32_t p = BP_AMP_PESO(i);
                for (int k = 0; k < 4; k++) d[k] += s[k] * p;
            }
            pthread_mutex_unlock(&A->mu[j & 63]);
        }
        return;
    }
    for (int i = i0; i < i1; i++) {
        const uint32_t p = BP_AMP_PESO(i);
        const int dy = A->ctm.d < 0.0 ? i : A->n - 1 - i;
        if (p == 0) continue;
        if (p == BP_AMP_UNO) { /* no le falta nada */
            bp_amp_componer(A, dy, tmp);
            continue;
        }
        uint64_t *lista = bp_amp_esperar(A, i, tmp, (size_t)A->largo * 4u, p, (int)p, BP_AMP_UNO);
        if (lista) bp_amp_componer(A, dy, lista);
        free(lista);
    }
#undef BP_AMP_PESO
}

/* Ya han llegado todas las filas que hay: pinta lo que queda y suelta A. false si faltó memoria. */
static bool bp_ampliada_acabar(bp_ampliada *A) {
    const bool bien = !A->fallo;
    if (A->modo == BP_AMP_ALINEADA) {
        for (int i = 0; i < A->n; i++) /* a un flujo cortado le falta la fila siguiente */
            if (A->pend[i]) bp_amp_componer(A, A->ctm.d < 0.0 ? i : A->n - 1 - i, A->pend[i]);
    } else {
        for (int i = 0; A->junta_f > 1 && i < A->n; i++) /* y al último bloque, filas */
            if (A->pend[i]) {
                bp_amp_linea l;
                if (bp_amp_bloque_filas(A, i, &l)) bp_amp_puntear(A, &l, A->pend[i], l.c0);
            }
        /* Oblicua, un píxel del borde es de la imagen si lo es su centro; si es más fina que eso, todo lo que toca. */
        const double det = fabs(A->ctm.a * A->ctm.d - A->ctm.b * A->ctm.c);
        const bool borde = A->modo == BP_AMP_OBLICUA && det >= 2.0 * hypot(A->ctm.a, A->ctm.b) && det >= 2.0 * hypot(A->ctm.c, A->ctm.d);
        for (int dy = 0; dy < A->dst_h; dy++) {
            uint64_t *linea = A->accum + (size_t)dy * (size_t)A->dst_w * 4u;
            for (int dx = 0; borde && dx < A->dst_w; dx++) {
                double u, v;
                bp_mat_apply(A->inv, (double)(A->dx0 + dx) + 0.5, (double)(A->dy0 + dy) + 0.5, &u, &v);
                if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) linea[(size_t)dx * 4u + 3u] = 0;
            }
            bp_amp_componer(A, dy, linea);
        }
    }
    bp_ampliada_soltar(A);
    return bien;
}

typedef struct bp_par_row_frag {
    bool     active;
    int64_t  row_idx;
    size_t   filled;
    uint8_t *buf;
} bp_par_row_frag;

typedef struct bp_par_render_ctx {
    const bp_image_info *info;
    bp_mat        ctm;
    float         alpha;
    bp_blend_mode bm;
    bp_surface   *surf;
    int           dx0, dy0, dst_w, dst_h;
    size_t        row_bytes;
    uint64_t      total_img_bytes;
    bool          axis_aligned;
    bool          transposed;
    bool          single_row_accum;
    bool          apply_decode;
    bp_ampliada  *amp;       /* NULL si no está ampliada */
    bool         *pintadas;  /* bp_fila_sin_pintar */
    int64_t       r_vis_min;
    int64_t       r_vis_max;
    uint64_t      stop_out_bytes;
    bp_girada     girada;    /* transposed */
    bp_reparto    reparto;   /* single_row_accum */

    /* single_row_accum streaming row table (low memory) */
    uint64_t    **dy_rows;
    uint64_t    **free_rows;
    int           free_count;
    int           free_cap;
    int           composited_lo;
    int           composited_hi;
    uint64_t     *thread_row_acc[32];   /* fila de salida en curso y, con single_row_accum, detrás la de la imagen */
    pthread_mutex_t acc_mu;

    /* Non-single_row_accum fallback */
    uint64_t     *accum;
    pthread_mutex_t row_mu[64];

    /* Partial-row boundary fragments */
    bp_par_row_frag *frags;
    int              frag_cap;
    uint8_t        **frag_free;
    int              frag_free_count;
    int              frag_free_cap;
    pthread_mutex_t  frag_mu;
} bp_par_render_ctx;

static void bp_par_flush_local_row(bp_par_render_ctx *c, int dy, const uint64_t *local_acc) {
    size_t n_u64 = (size_t)c->reparto.sumas * 4u;
    pthread_mutex_lock(&c->acc_mu);
    uint64_t *dst = c->dy_rows[dy];
    if (!dst) {
        if (c->free_count > 0) {
            dst = c->free_rows[--c->free_count];
            memset(dst, 0, n_u64 * sizeof(uint64_t));
        } else {
            dst = (uint64_t *)calloc(n_u64, sizeof(uint64_t));
        }
        c->dy_rows[dy] = dst;
    }
    if (dst) {
        for (size_t i = 0; i < n_u64; i++) {
            dst[i] += local_acc[i];
        }
    }
    pthread_mutex_unlock(&c->acc_mu);
}

static void bp_par_release_dy_row(bp_par_render_ctx *c, int dy) {
    uint64_t *row_acc = c->dy_rows[dy];
    if (!row_acc) return;
    c->dy_rows[dy] = NULL;
    c->pintadas[dy] = true;
    bp_composite_accum_row(c->surf, c->dy0 + dy, c->dx0, c->dst_w, bp_reparto_celdas(&c->reparto, row_acc, c->dst_w),
                           c->info, c->alpha, c->bm, c->apply_decode, c->reparto.cob);
    if (c->free_count >= c->free_cap) {
        int ncap = c->free_cap ? c->free_cap * 2 : 32;
        uint64_t **nf = (uint64_t **)realloc(c->free_rows, (size_t)ncap * sizeof(uint64_t *));
        if (nf) { c->free_rows = nf; c->free_cap = ncap; }
    }
    if (c->free_count < c->free_cap) {
        c->free_rows[c->free_count++] = row_acc;
    } else {
        free(row_acc);
    }
}

/* Lo que un hilo lleva sumado en su thread_row_acc: la línea de celdas en curso (-1, ninguna) o el bloque de la ampliada. */
typedef struct bp_par_curso {
    int cur;
    bp_amp_mano mano;
} bp_par_curso;
#define BP_PAR_CURSO {-1, BP_AMP_MANO}

/* Entrega lo que haya en curso. */
static void bp_par_vaciar(bp_par_render_ctx *c, bp_par_curso *q, uint64_t *local_row_acc) {
    if (c->amp) {
        bp_amp_entregar(c->amp, local_row_acc, &q->mano);
    } else if (q->cur >= 0 && c->single_row_accum) {
        bp_par_flush_local_row(c, q->cur, local_row_acc);
        memset(local_row_acc, 0, (size_t)c->reparto.sumas * 4u * sizeof(uint64_t));
    } else if (q->cur >= 0) {
        bp_girada_volcar(&c->girada, q->cur, local_row_acc);
    }
    q->cur = -1;
}

static void bp_par_process_row(bp_par_render_ctx *c, int64_t r, const uint8_t *row_ptr,
                               bp_par_curso *q, uint64_t *local_row_acc) {
    if (c->amp) {
        bp_ampliada_fila(c->amp, r, row_ptr, local_row_acc, &q->mano);
        return;
    }
    double v = 1.0 - ((double)r + 0.5) / (double)c->info->img_h;
    int dst_w = c->dst_w;
    int dst_h = c->dst_h;
    kripta_cmyk8 cmyk = {0};

    if (c->single_row_accum) {
        const size_t n_u64 = (size_t)c->reparto.sumas * 4u;
        uint64_t *fila = local_row_acc + n_u64;
        int dy[2];
        uint32_t peso[2];
        const int n = bp_reparto_filas(&c->reparto, r, dst_h, dy, peso);
        if (n == 0) return;
        memset(fila, 0, n_u64 * sizeof(uint64_t));
        bp_reparto_sumar(&c->reparto, row_ptr, dst_w, c->info, fila);
        for (int k = 0; k < n; k++) {
            if (dy[k] != q->cur) {
                bp_par_vaciar(c, q, local_row_acc);
                q->cur = dy[k];
            }
            bp_reparto_acumular(local_row_acc, fila, n_u64, peso[k]);
        }
        return;
    }

    if (c->transposed) {
        bp_girada_fila(&c->girada, floor(c->ctm.c * v + c->ctm.e) - (double)c->dx0, row_ptr, &q->cur, local_row_acc);
    } else {
        double px = c->ctm.c * v + c->ctm.e;
        double py = c->ctm.d * v + c->ctm.f;
        double dpx = c->ctm.a / (double)c->info->img_w;
        double dpy = c->ctm.b / (double)c->info->img_w;
        px += 0.5 * dpx;
        py += 0.5 * dpy;
        int64_t w = c->info->img_w;
        for (int64_t col = 0; col < w; col++) {
            int dx = (int)floor(px) - c->dx0;
            int dy = (int)floor(py) - c->dy0;
            if ((unsigned)dx < (unsigned)dst_w && (unsigned)dy < (unsigned)dst_h) {
                uint64_t r0 = 0, g0 = 0, b0 = 0;
                if (c->info->cs_type == BP_CS_RGB) {
                    const uint8_t *p = row_ptr + (size_t)col * 3u;
                    r0 = p[0]; g0 = p[1]; b0 = p[2];
                } else if (c->info->cs_type == BP_CS_GRAY) {
                    r0 = g0 = b0 = row_ptr[col];
                } else if (c->info->cs_type == BP_CS_CMYK) {
                    const uint32_t rgb = kripta_cmyk8_rgb(&cmyk, row_ptr + (size_t)col * 4u);
                    r0 = rgb & 255u; g0 = rgb >> 8 & 255u; b0 = rgb >> 16 & 255u;
                } else if (c->info->cs_type == BP_CS_INDEXED) {
                    const uint8_t *rgb = c->info->palette + (size_t)row_ptr[col] * 3u;
                    r0 = rgb[0]; g0 = rgb[1]; b0 = rgb[2];
                }
                pthread_mutex_lock(&c->row_mu[dy & 63]);
                uint64_t *cell = c->accum + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 4u;
                cell[0] += r0; cell[1] += g0; cell[2] += b0; cell[3] += 1;
                pthread_mutex_unlock(&c->row_mu[dy & 63]);
            }
            px += dpx;
            py += dpy;
        }
    }
}

static int bp_par_submit_frag(bp_par_render_ctx *c, int64_t row_idx, size_t off_in_row,
                              const uint8_t *src, size_t frag_len, uint8_t **completed_out) {
    *completed_out = NULL;
    pthread_mutex_lock(&c->frag_mu);

    int match = -1;
    int empty = -1;
    for (int i = 0; i < c->frag_cap; i++) {
        if (c->frags[i].active) {
            if (c->frags[i].row_idx == row_idx) { match = i; break; }
        } else if (empty < 0) {
            empty = i;
        }
    }

    int slot_idx = match;
    if (slot_idx < 0) {
        if (empty < 0) {
            int ncap = c->frag_cap ? c->frag_cap * 2 : 16;
            bp_par_row_frag *nf = (bp_par_row_frag *)realloc(c->frags, (size_t)ncap * sizeof(bp_par_row_frag));
            if (!nf) { pthread_mutex_unlock(&c->frag_mu); return -1; }
            for (int i = c->frag_cap; i < ncap; i++) {
                memset(&nf[i], 0, sizeof(nf[i]));
            }
            c->frags = nf;
            slot_idx = c->frag_cap;
            c->frag_cap = ncap;
        } else {
            slot_idx = empty;
        }
        bp_par_row_frag *s = &c->frags[slot_idx];
        s->active = true;
        s->row_idx = row_idx;
        s->filled = 0;
        if (!s->buf) {
            if (c->frag_free_count > 0) {
                s->buf = c->frag_free[--c->frag_free_count];
            } else {
                s->buf = (uint8_t *)malloc(c->row_bytes);
                if (!s->buf) {
                    s->active = false;
                    pthread_mutex_unlock(&c->frag_mu);
                    return -1;
                }
            }
        }
    }

    bp_par_row_frag *s = &c->frags[slot_idx];
    memcpy(s->buf + off_in_row, src, frag_len);
    s->filled += frag_len;
    if (s->filled == c->row_bytes) {
        *completed_out = s->buf;
        s->buf = NULL;
        s->active = false;
        s->filled = 0;
    }

    pthread_mutex_unlock(&c->frag_mu);
    return 0;
}

static void bp_par_recycle_frag_buf(bp_par_render_ctx *c, uint8_t *buf) {
    if (!buf) return;
    pthread_mutex_lock(&c->frag_mu);
    if (c->frag_free_count >= c->frag_free_cap) {
        int ncap = c->frag_free_cap ? c->frag_free_cap * 2 : 16;
        uint8_t **nf = (uint8_t **)realloc(c->frag_free, (size_t)ncap * sizeof(uint8_t *));
        if (nf) { c->frag_free = nf; c->frag_free_cap = ncap; }
    }
    if (c->frag_free_count < c->frag_free_cap) {
        c->frag_free[c->frag_free_count++] = buf;
    } else {
        free(buf);
    }
    pthread_mutex_unlock(&c->frag_mu);
}

static int bp_par_on_chunk(int thread_idx, uint64_t global_off,
                           const uint8_t *data, size_t len, void *user_ctx) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user_ctx;
    if (global_off >= c->total_img_bytes || len == 0) return 0;
    uint64_t rem_img = c->total_img_bytes - global_off;
    if ((uint64_t)len > rem_img) len = (size_t)rem_img;

    if (c->axis_aligned) {
        uint64_t min_byte = (uint64_t)c->r_vis_min * (uint64_t)c->row_bytes;
        uint64_t max_byte = c->stop_out_bytes;
        if (global_off + (uint64_t)len <= min_byte || global_off >= max_byte) {
            return 0;
        }
    }

    uint64_t *local_row_acc = c->thread_row_acc[thread_idx];
    bp_par_curso q = BP_PAR_CURSO;

    size_t row_bytes = c->row_bytes;
    size_t pos = 0;

    size_t mod = (size_t)(global_off % (uint64_t)row_bytes);
    if (mod != 0) {
        int64_t lead_row = (int64_t)(global_off / (uint64_t)row_bytes);
        size_t need = row_bytes - mod;
        size_t take = len < need ? len : need;
        uint8_t *full_row = NULL;
        if (bp_par_submit_frag(c, lead_row, mod, data, take, &full_row) != 0) return -1;
        if (full_row) {
            bp_par_process_row(c, lead_row, full_row, &q, local_row_acc);
            bp_par_recycle_frag_buf(c, full_row);
        }
        pos += take;
        global_off += (uint64_t)take;
    }

    size_t rem = len - pos;
    size_t full_rows = rem / row_bytes;
    int64_t r = (int64_t)(global_off / (uint64_t)row_bytes);
    const uint8_t *rp = data + pos;

    for (size_t i = 0; i < full_rows; i++, r++, rp += row_bytes) {
        bp_par_process_row(c, r, rp, &q, local_row_acc);
    }

    size_t tail = rem % row_bytes;
    if (tail > 0) {
        uint8_t *full_row = NULL;
        if (bp_par_submit_frag(c, r, 0, rp, tail, &full_row) != 0) return -1;
        if (full_row) {
            bp_par_process_row(c, r, full_row, &q, local_row_acc);
            bp_par_recycle_frag_buf(c, full_row);
        }
    }

    bp_par_vaciar(c, &q, local_row_acc);
    return 0;
}

static int bp_par_on_wave(uint64_t total_out_so_far, void *user_ctx) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user_ctx;
    if (c->single_row_accum && total_out_so_far < c->total_img_bytes) {
        int64_t next_full_row = (int64_t)(total_out_so_far / (uint64_t)c->row_bytes);
        if (next_full_row > 0 && next_full_row < c->info->img_h) {
            /* Las filas que faltan solo tocan de esta celda (y la siguiente, si está partida) en adelante. */
            uint32_t sig;
            int dy_bound = bp_reparto_fila(&c->reparto, next_full_row, &sig);

            if (c->ctm.d < 0.0) {
                int lim = dy_bound;
                if (lim < 0) lim = 0;
                if (lim > c->dst_h) lim = c->dst_h;
                for (int dy = c->composited_lo; dy < lim; dy++) {
                    bp_par_release_dy_row(c, dy);
                }
                if (lim > c->composited_lo) c->composited_lo = lim;
            } else {
                int lim = dy_bound + (sig > 0);
                if (lim >= c->dst_h) lim = c->dst_h - 1;
                if (lim < -1) lim = -1;
                for (int dy = c->composited_hi; dy > lim; dy--) {
                    bp_par_release_dy_row(c, dy);
                }
                if (lim < c->composited_hi) c->composited_hi = lim;
            }
        }
    }
    if (c->axis_aligned && c->stop_out_bytes > 0 && total_out_so_far >= c->stop_out_bytes) {
        return 2; /* Clean early stop: all visible rows have been decoded and composited */
    }
    return 0;
}

#if defined(KRIPTA_G60)
#include "kripta_imagen_gigante.inc"
#endif

static int bp_render_giant_par_flate(bp_doc *doc, size_t off, size_t src_len,
                                     const bp_image_info *info, bp_mat ctm,
                                     float alpha, bp_blend_mode bm,
                                     bp_surface *surf, int dx0, int dy0, int dx1, int dy1,
                                     int num_threads, bool *pintadas) {
    int dst_w = dx1 - dx0;
    int dst_h = dy1 - dy0;
    size_t row_bytes = (size_t)info->img_w * (size_t)info->comps;

    bool axis_aligned = BP_CTM_ALINEADA(ctm);
    bool transposed = !axis_aligned && BP_CTM_TRASPUESTA(ctm);
    bool single_row_accum = (axis_aligned && fabs(ctm.d) <= (double)info->img_h);

    int max_pf_threads = 24;
    if (doc->mem_budget_bytes > 0) {
        if (doc->mem_budget_bytes <= 64u * 1024u * 1024u) max_pf_threads = 2;
        else if (doc->mem_budget_bytes <= 160u * 1024u * 1024u) max_pf_threads = 4;
        else if (doc->mem_budget_bytes <= 512u * 1024u * 1024u) max_pf_threads = 8;
    }
    int nthreads = num_threads > max_pf_threads ? max_pf_threads : num_threads;
    if (nthreads < 2) return 1;

    bp_par_render_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.info = info;
    ctx.ctm = ctm;
    ctx.alpha = alpha;
    ctx.bm = bm;
    ctx.surf = surf;
    ctx.pintadas = pintadas;
    ctx.dx0 = dx0;
    ctx.dy0 = dy0;
    ctx.dst_w = dst_w;
    ctx.dst_h = dst_h;
    ctx.row_bytes = row_bytes;
    ctx.total_img_bytes = (uint64_t)info->img_h * (uint64_t)row_bytes;
    ctx.axis_aligned = axis_aligned;
    ctx.transposed = transposed;
    ctx.single_row_accum = single_row_accum;
    ctx.apply_decode = (!info->is_default_decode &&
                        (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY));
    ctx.composited_lo = 0;
    ctx.composited_hi = dst_h - 1;
    if (axis_aligned) {
        double v0 = ((double)dy0 - ctm.f) / ctm.d;
        double v1 = ((double)dy1 - ctm.f) / ctm.d;
        double ra = (1.0 - v0) * (double)info->img_h;
        double rb = (1.0 - v1) * (double)info->img_h;
        double rlo = ra < rb ? ra : rb;
        double rhi = ra > rb ? ra : rb;
        int64_t rmin = (int64_t)floor(rlo) - 1;
        int64_t rmax = (int64_t)ceil(rhi) + 1;
        if (rmin < 0) rmin = 0;
        if (rmax > info->img_h) rmax = info->img_h;
        if (rmin >= rmax) return 0;
        ctx.r_vis_min = rmin;
        ctx.r_vis_max = rmax;
        ctx.stop_out_bytes = (uint64_t)rmax * (uint64_t)row_bytes;
    } else {
        ctx.r_vis_min = 0;
        ctx.r_vis_max = info->img_h;
        ctx.stop_out_bytes = ctx.total_img_bytes;
    }

    pthread_mutex_init(&ctx.acc_mu, NULL);
    pthread_mutex_init(&ctx.frag_mu, NULL);
    for (int i = 0; i < 64; i++) pthread_mutex_init(&ctx.row_mu[i], NULL);

    int *span_s = NULL, *span_e = NULL;
    bp_ampliada amp;
    const int hay = bp_ampliada_iniciar(&amp, info, ctm, alpha, bm, surf, dx0, dy0, dst_w, dst_h, pintadas);
    if (hay < 0) goto oom;
    if (hay > 0) {
        ctx.amp = &amp;
        if (info->predictor > 1) goto oom; /* devuelve -1, y con predictor eso es seguir en serie */
    } else if (single_row_accum) {
        if (!bp_reparto_iniciar(&ctx.reparto, info, ctm, dx0, dy0, dst_w) ||
            !bp_reparto_estrechar(&ctx.reparto, info->img_w, dst_w))
            goto oom;
    } else if (transposed) {
        span_s = (int *)malloc((size_t)dst_h * sizeof(int));
        span_e = (int *)malloc((size_t)dst_h * sizeof(int));
        if (!span_s || !span_e) goto oom;
        bp_compute_axis_spans(info->img_w, ctm.b, ctm.f, dy0, dst_h, span_s, span_e);
    }

    if (single_row_accum) {
        ctx.dy_rows = (uint64_t **)calloc((size_t)dst_h, sizeof(uint64_t *));
        if (!ctx.dy_rows) goto oom;
    } else if (!ctx.amp) {
        ctx.accum = (uint64_t *)calloc((size_t)dst_w * (size_t)dst_h * 4u, sizeof(uint64_t));
        if (!ctx.accum) goto oom;
        ctx.girada = (bp_girada){info, span_s, span_e, dst_w, dst_h, info->img_w < dst_h ? (int)info->img_w : dst_h, ctx.accum,
                                 ctx.row_mu};
    }

    const size_t tmp_celdas = (size_t)(ctx.amp ? amp.largo > 0 ? amp.largo : 1 : transposed ? dst_h : dst_w);
    for (int t = 0; t < nthreads; t++) {
        ctx.thread_row_acc[t] = (uint64_t *)calloc(tmp_celdas * (single_row_accum ? 8u : 4u), sizeof(uint64_t));
        if (!ctx.thread_row_acc[t]) goto oom;
    }

    bool use_pread = (doc->owns_mmap && doc->fd >= 0);
#ifdef POSIX_FADV_SEQUENTIAL
    if (use_pread && src_len > 1024u * 1024u) {
        (void)posix_fadvise(doc->fd, (off_t)off, (off_t)src_len, POSIX_FADV_SEQUENTIAL);
    }
#endif

    size_t par_chunk = 0;
    if (src_len >= 64u * 1024u * 1024u && doc->mem_budget_bytes >= (size_t)2u * 1024u * 1024u * 1024u) {
        par_chunk = (nthreads <= 8) ? (1536u * 1024u) : (1024u * 1024u);
    }

    bp_par_flate_opts pf_opts = {
        .src = use_pread ? NULL : (doc->data + off),
        .fd = doc->fd,
        .file_off = off,
        .src_len = src_len,
        .use_pread = use_pread,
        .work_steal = true,
        .num_threads = nthreads,
        .chunk_comp_bytes = par_chunk,
        .on_chunk = bp_par_on_chunk,
        .on_wave = axis_aligned ? bp_par_on_wave : NULL,
        .ctx = &ctx,
#ifdef KRIPTA_K25
        /* K25: solo la ruta single_row_accum admite subtramos alineados a fila global (acumulacion entera uint64
         * por dy, conmutativa; filas completas sin fragmentos nuevos; thread_row_acc se vacia al final de cada
         * llamada). */
        .split_row_bytes = single_row_accum ? row_bytes : 0u,
#endif
    };

    uint64_t total_out = 0;
#if defined(KRIPTA_G60)
    /* Devuelve 1 si no aplica, sin haber leído ni compuesto nada: entonces decodifica bp_par_flate_run. */
    int rc = bp_g60_intentar(&ctx, doc, off, src_len, use_pread, nthreads);
    if (rc == 1 && info->predictor <= 1) rc = bp_par_flate_run(&pf_opts, &total_out);
#else
    int rc = info->predictor <= 1 ? bp_par_flate_run(&pf_opts, &total_out) : 1;
#endif

    if (rc == 0) {
        if (single_row_accum) {
            if (ctm.d < 0.0) {
                for (int dy = ctx.composited_lo; dy < dst_h; dy++) {
                    bp_par_release_dy_row(&ctx, dy);
                }
            } else {
                for (int dy = ctx.composited_hi; dy >= 0; dy--) {
                    bp_par_release_dy_row(&ctx, dy);
                }
            }
        } else if (ctx.amp) {
            if (!bp_ampliada_acabar(&amp)) rc = -1;
        } else {
            for (int dy = 0; dy < dst_h; dy++) {
                bp_composite_accum_row(surf, dy0 + dy, dx0, dst_w,
                                       ctx.accum + (size_t)dy * (size_t)dst_w * 4u,
                                       info, alpha, bm, ctx.apply_decode, 0.0);
            }
        }
    }

    /* Cortada o rota: en serie sale lo que haya, en las filas que no están en pintadas. */
    if (rc < 0) rc = 1;

    for (int t = 0; t < nthreads; t++) free(ctx.thread_row_acc[t]);
    if (ctx.dy_rows) {
        for (int dy = 0; dy < dst_h; dy++) free(ctx.dy_rows[dy]);
        free(ctx.dy_rows);
    }
    for (int i = 0; i < ctx.free_count; i++) free(ctx.free_rows[i]);
    free(ctx.free_rows);
    free(ctx.accum);
    for (int i = 0; i < ctx.frag_cap; i++) free(ctx.frags[i].buf);
    free(ctx.frags);
    for (int i = 0; i < ctx.frag_free_count; i++) free(ctx.frag_free[i]);
    free(ctx.frag_free);
    bp_reparto_soltar(&ctx.reparto);
    bp_ampliada_soltar(&amp);
    free(span_s);
    free(span_e);
    pthread_mutex_destroy(&ctx.acc_mu);
    pthread_mutex_destroy(&ctx.frag_mu);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&ctx.row_mu[i]);
    return rc;

oom:
    for (int t = 0; t < nthreads; t++) free(ctx.thread_row_acc[t]);
    free(ctx.dy_rows);
    free(ctx.accum);
    bp_reparto_soltar(&ctx.reparto);
    bp_ampliada_soltar(&amp);
    free(span_s);
    free(span_e);
    pthread_mutex_destroy(&ctx.acc_mu);
    pthread_mutex_destroy(&ctx.frag_mu);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&ctx.row_mu[i]);
    return -1;
}

/* La imagen, de fila en fila con un hilo que la infla. amp, si está ampliada; si no, NULL. decode, 256 bytes por componente
 * con lo que vale cada muestra, o NULL. Si el flujo está roto, sale lo que haya antes. */
static int bp_render_giant_serie(bp_doc *doc, size_t off, size_t src_len, const bp_image_info *info,
                                 bp_mat ctm, float alpha, bp_blend_mode bm,
                                 bp_surface *surf, int dx0, int dy0, int dst_w, int dst_h, bp_ampliada *amp, bool *pintadas,
                                 const uint8_t *decode) {
    size_t row_bytes = (size_t)info->img_w * (size_t)info->comps;

    /* Geometry classification for O(1) span lookup */
    bool axis_aligned = BP_CTM_ALINEADA(ctm);
    bool transposed = !axis_aligned && BP_CTM_TRASPUESTA(ctm);

    uint64_t *accum = NULL;
    uint64_t *row_acc_buf = NULL;
    bp_reparto reparto = {0};
    const int girada_n = info->img_w < dst_h ? (int)info->img_w : dst_h;
    if (amp) {
        row_acc_buf = (uint64_t *)calloc((size_t)(amp->largo > 0 ? amp->largo : 1) * 4u, sizeof(uint64_t));
        if (!row_acc_buf) return -1;
    } else if (axis_aligned) {
        /* La fila de salida en curso y, detrás, la de la imagen. */
        row_acc_buf = (uint64_t *)calloc((size_t)dst_w * 8u, sizeof(uint64_t));
        if (!row_acc_buf || !bp_reparto_iniciar(&reparto, info, ctm, dx0, dy0, dst_w) ||
            !bp_reparto_estrechar(&reparto, info->img_w, dst_w)) {
            bp_reparto_soltar(&reparto);
            free(row_acc_buf);
            return -1;
        }
    } else {
        size_t accum_pixels = (size_t)dst_w * (size_t)dst_h;
        accum = (uint64_t *)calloc(accum_pixels * 4u, sizeof(uint64_t));
        if (accum && transposed) row_acc_buf = (uint64_t *)calloc((size_t)girada_n * 4u, sizeof(uint64_t));
        if (!accum || (transposed && !row_acc_buf)) {
            free(accum);
            return -1;
        }
    }

    /* Chunked ring sizing: ultra-tight <= 32 MiB uses <= 1 MiB; tight <= 128 MiB uses <= 2 MiB; normal <= 8 MiB */
    bool ultra_tight = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 32u * 1024u * 1024u);
    bool tight_mem = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 128u * 1024u * 1024u);
    size_t target_slot_bytes = ultra_tight ? (256u * 1024u) : (tight_mem ? (512u * 1024u) : (1024u * 1024u));
    size_t max_ring_bytes = ultra_tight ? (1u * 1024u * 1024u) : (tight_mem ? (2u * 1024u * 1024u) : (8u * 1024u * 1024u));
    int64_t chunk_rows = (int64_t)(target_slot_bytes / row_bytes);
    if (chunk_rows < 1) chunk_rows = 1;
    if (chunk_rows > 512) chunk_rows = 512;
    if (chunk_rows > info->img_h) chunk_rows = info->img_h;
    size_t slot_bytes = (size_t)chunk_rows * row_bytes;

    int num_slots = ultra_tight ? 2 : (tight_mem ? 3 : BP_MAX_RING_SLOTS);
    while (num_slots > 2 && (size_t)num_slots * slot_bytes > max_ring_bytes) {
        num_slots--;
    }

    bp_row_ring ring;
    memset(&ring, 0, sizeof(ring));
    ring.num_slots = num_slots;
    ring.chunk_rows = chunk_rows;
    ring.row_bytes = row_bytes;
    ring.total_rows = info->img_h;
    pthread_mutex_init(&ring.mu, NULL);
    pthread_cond_init(&ring.can_push, NULL);
    pthread_cond_init(&ring.can_pop, NULL);

    uint8_t *ring_mem = (uint8_t *)malloc((size_t)num_slots * slot_bytes);
    if (!ring_mem) {
        free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
        pthread_mutex_destroy(&ring.mu);
        pthread_cond_destroy(&ring.can_push);
        pthread_cond_destroy(&ring.can_pop);
        return -1;
    }
    for (int i = 0; i < num_slots; i++) {
        ring.slots[i].data = ring_mem + (size_t)i * slot_bytes;
    }

    int *span_s = NULL, *span_e = NULL;
    if (transposed && !amp) {
        span_s = (int *)malloc((size_t)dst_h * sizeof(int));
        span_e = (int *)malloc((size_t)dst_h * sizeof(int));
        if (!span_s || !span_e) {
            free(span_s); free(span_e); free(ring_mem); free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
            pthread_mutex_destroy(&ring.mu);
            pthread_cond_destroy(&ring.can_push);
            pthread_cond_destroy(&ring.can_pop);
            return -1;
        }
        bp_compute_axis_spans(info->img_w, ctm.b, ctm.f, dy0, dst_h, span_s, span_e);
    }

    bool use_pread = (doc->owns_mmap && doc->fd >= 0);
#ifdef POSIX_FADV_SEQUENTIAL
    if (use_pread && src_len > 1024u * 1024u) {
        (void)posix_fadvise(doc->fd, (off_t)off, (off_t)src_len, POSIX_FADV_SEQUENTIAL);
    }
#endif

    bp_producer_args pargs = {
        .ring = &ring,
        .src = use_pread ? NULL : (doc->data + off),
        .fd = doc->fd,
        .file_off = off,
        .src_len = src_len,
        .use_pread = use_pread,
        .is_flate = info->is_flate,
        .predictor = info->predictor,
        .comps = info->comps
    };

    pthread_t prod_tid;
    if (bp_hilo_crear(&prod_tid, NULL, bp_stream_producer_thread, &pargs) != 0) {
        free(span_s); free(span_e); free(ring_mem); free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
        pthread_mutex_destroy(&ring.mu);
        pthread_cond_destroy(&ring.can_push);
        pthread_cond_destroy(&ring.can_pop);
        return -1;
    }

    bool apply_decode = (!info->is_default_decode &&
                         (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY));
    int cur_dy = -1;
    int64_t r = 0;
    bp_amp_mano mano = BP_AMP_MANO;
    const bp_girada girada = {info, span_s, span_e, dst_w, dst_h, girada_n, accum, NULL};

    /* Consumer loop on calling thread */
    for (;;) {
        pthread_mutex_lock(&ring.mu);
        while (ring.tail == ring.head && !ring.producer_done) {
            pthread_cond_wait(&ring.can_pop, &ring.mu);
        }
        int64_t avail_tail = ring.tail;
        int64_t avail_head = ring.head;
        bool done = ring.producer_done;
        pthread_mutex_unlock(&ring.mu);

        if (avail_tail == avail_head) {
            if (done) break;
            continue;
        }

        for (int64_t c = avail_tail; c < avail_head; c++) {
            const bp_chunk_slot *slot = &ring.slots[c % num_slots];
            int64_t slot_rows = slot->row_count;

            for (int64_t sr_idx = 0; sr_idx < slot_rows; sr_idx++, r++) {
                uint8_t *row_ptr = slot->data + (size_t)sr_idx * row_bytes;
                for (size_t i = 0; decode && i < row_bytes; i++) /* la ranura es suya: quien la llena no vuelve a leerla */
                    row_ptr[i] = decode[i % (size_t)info->comps * 256u + row_ptr[i]];
                if (amp) {
                    bp_ampliada_fila(amp, r, row_ptr, row_acc_buf, &mano);
                    continue;
                }
                double v = 1.0 - ((double)r + 0.5) / (double)info->img_h;
                kripta_cmyk8 cmyk = {0};

                if (axis_aligned) {
                    const size_t n_u64 = (size_t)reparto.sumas * 4u;
                    int dy[2];
                    uint32_t peso[2];
                    const int n = bp_reparto_filas(&reparto, r, dst_h, dy, peso);
                    if (n == 0) continue;
                    memset(row_acc_buf + n_u64, 0, n_u64 * sizeof(uint64_t));
                    bp_reparto_sumar(&reparto, row_ptr, dst_w, info, row_acc_buf + n_u64);
                    for (int k = 0; k < n; k++) {
                        if (dy[k] != cur_dy) {
                            if (cur_dy >= 0) {
                                if (bp_fila_sin_pintar(pintadas, cur_dy))
                                    bp_composite_accum_row(surf, dy0 + cur_dy, dx0, dst_w,
                                                           bp_reparto_celdas(&reparto, row_acc_buf, dst_w), info, alpha, bm,
                                                           apply_decode, reparto.cob);
                                memset(row_acc_buf, 0, n_u64 * sizeof(uint64_t));
                            }
                            cur_dy = dy[k];
                        }
                        bp_reparto_acumular(row_acc_buf, row_acc_buf + n_u64, n_u64, peso[k]);
                    }
                } else if (transposed) {
                    bp_girada_fila(&girada, floor(ctm.c * v + ctm.e) - (double)dx0, row_ptr, &cur_dy, row_acc_buf);
                } else {
                    /* General affine CTM */
                    double px = ctm.c * v + ctm.e;
                    double py = ctm.d * v + ctm.f;
                    double dpx = ctm.a / (double)info->img_w;
                    double dpy = ctm.b / (double)info->img_w;
                    px += 0.5 * dpx;
                    py += 0.5 * dpy;
                    int64_t w = info->img_w;
                    for (int64_t col = 0; col < w; col++) {
                        int dx = (int)floor(px) - dx0;
                        int dy = (int)floor(py) - dy0;
                        if ((unsigned)dx < (unsigned)dst_w && (unsigned)dy < (unsigned)dst_h) {
                            uint64_t *cell = accum + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 4u;
                            if (info->cs_type == BP_CS_RGB) {
                                const uint8_t *p = row_ptr + (size_t)col * 3u;
                                cell[0] += p[0]; cell[1] += p[1]; cell[2] += p[2]; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_GRAY) {
                                uint64_t g = row_ptr[col];
                                cell[0] += g; cell[1] += g; cell[2] += g; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_CMYK) {
                                const uint32_t rgb = kripta_cmyk8_rgb(&cmyk, row_ptr + (size_t)col * 4u);
                                cell[0] += rgb & 255u; cell[1] += rgb >> 8 & 255u; cell[2] += rgb >> 16 & 255u; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_INDEXED) {
                                const uint8_t *rgb = info->palette + (size_t)row_ptr[col] * 3u;
                                cell[0] += rgb[0]; cell[1] += rgb[1]; cell[2] += rgb[2]; cell[3] += 1;
                            }
                        }
                        px += dpx;
                        py += dpy;
                    }
                }
            }
        }

        pthread_mutex_lock(&ring.mu);
        bool was_full = (ring.head - ring.tail) >= num_slots;
        ring.tail = avail_head;
        if (was_full) pthread_cond_signal(&ring.can_push);
        pthread_mutex_unlock(&ring.mu);
    }

    pthread_join(prod_tid, NULL);
    int prod_err = ring.error;

    if (transposed && !amp && cur_dy >= 0) bp_girada_volcar(&girada, cur_dy, row_acc_buf);
    if (amp) bp_amp_entregar(amp, row_acc_buf, &mano);
    free(span_s);
    free(span_e);
    free(ring_mem);
    pthread_mutex_destroy(&ring.mu);
    pthread_cond_destroy(&ring.can_push);
    pthread_cond_destroy(&ring.can_pop);

    if (prod_err != 0 && r == 0) {
        free(accum);
        free(row_acc_buf);
        bp_reparto_soltar(&reparto);
        return -1;
    }

    if (amp) {
        free(row_acc_buf);
        return bp_ampliada_acabar(amp) ? 0 : -1;
    }
    if (axis_aligned) {
        if (cur_dy >= 0 && bp_fila_sin_pintar(pintadas, cur_dy)) {
            bp_composite_accum_row(surf, dy0 + cur_dy, dx0, dst_w, bp_reparto_celdas(&reparto, row_acc_buf, dst_w),
                                   info, alpha, bm, apply_decode, reparto.cob);
        }
        free(row_acc_buf);
        bp_reparto_soltar(&reparto);
    } else {
        for (int dy = 0; dy < dst_h; dy++) {
            bp_composite_accum_row(surf, dy0 + dy, dx0, dst_w,
                                   accum + (size_t)dy * (size_t)dst_w * 4u,
                                   info, alpha, bm, apply_decode, 0.0);
        }
        free(row_acc_buf);
        free(accum);
    }
    return 0;
}

/* El /Decode de una imagen que se lee por filas. En gris y RGB, si no se sale de [0, 1], conmuta con la media y va al
 * componer; en una indexada se cambia de sitio la paleta, con el redondeo de bp_pixel_con_tintas. En lo demás, tabla lleva lo
 * que vale cada muestra: true, y entonces info ya no tiene /Decode. */
static bool bp_decode_por_filas(bp_image_info *info, uint8_t *tabla) {
    if (info->is_default_decode) return false;
    if (info->cs_type == BP_CS_INDEXED) {
        uint8_t paleta[sizeof(info->palette)];
        memcpy(paleta, info->palette, sizeof(paleta));
        for (int s = 0; s < 256; s++) {
            int i = (int)floor(bp_clampd(info->dmin[0] + s / 255.0 * (info->dmax[0] - info->dmin[0]), 0.0, 255.0) + 0.5);
            if (i > info->hival) i = info->hival;
            memcpy(info->palette + 3 * s, paleta + 3 * (i < 0 ? 0 : i), 3);
        }
        return false;
    }
    bool dentro = info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY;
    for (int c = 0; c < info->comps; c++)
        dentro = dentro && info->dmin[c] >= 0.0 && info->dmin[c] <= 1.0 && info->dmax[c] >= 0.0 && info->dmax[c] <= 1.0;
    if (dentro) return false;
    for (int c = 0; c < info->comps; c++)
        for (int s = 0; s < 256; s++)
            tabla[c * 256 + s] = (uint8_t)(bp_clampd(info->dmin[c] + s / 255.0 * (info->dmax[c] - info->dmin[c]), 0.0, 1.0) * 255.0 + 0.5);
    info->is_default_decode = true;
    return true;
}

/* Pinta de fila en fila una imagen de más de 16 MiB, sin guardarla entera. 0, pintada; -1, no se puede leer. Cambia info. */
static int bp_render_giant_streaming(bp_doc *doc, const bp_val *img_stm, bp_image_info *info,
                                     bp_mat ctm, float alpha, bp_blend_mode bm,
                                     bp_surface *surf, int dx0, int dy0, int dx1, int dy1,
                                     int num_threads) {
    size_t off = img_stm->u.stream.data_off;
    size_t src_len = img_stm->u.stream.data_len;
    if (off > doc->data_len || src_len > doc->data_len - off) return -1;
    /* Deflate no da más de 1032 bytes por byte: si de src_len no puede salir ni una fila entera, no hay nada que
     * pintar, y no se reservan las tablas por columna y por fila (W y H de hasta 2^24) ni el anillo de filas. */
    if ((uint64_t)src_len * (info->is_flate ? 1032u : 1u) < (uint64_t)info->img_w * (uint64_t)info->comps) return 0;

    uint8_t tabla[4 * 256];
    if (info->comps > 4) return -1;
    const uint8_t *decode = bp_decode_por_filas(info, tabla) ? tabla : NULL; /* con ella, en serie */
    bool *pintadas = (bool *)calloc((size_t)(dy1 - dy0), sizeof(bool));
    if (!pintadas) return -1;
    int rc = 1;
    /* Con predictor (los píxeles ya son más de 16 MiB) compensa desde mucho menos: en serie, además, se deshace. */
    if (info->is_flate && src_len >= (info->predictor <= 1 ? 16u : 1u) * 1024u * 1024u && num_threads >= 2 && !decode) {
        rc = bp_render_giant_par_flate(doc, off, src_len, info, ctm, alpha, bm,
                                       surf, dx0, dy0, dx1, dy1, num_threads, pintadas);
        if (rc < 0 && info->predictor > 1) rc = 1;
        /* rc == 1: el flujo no se puede partir, o está roto; sigue un solo hilo */
    }
    if (rc == 1) {
        bp_ampliada amp;
        const int hay = bp_ampliada_iniciar(&amp, info, ctm, alpha, bm, surf, dx0, dy0, dx1 - dx0, dy1 - dy0, pintadas);
        rc = hay < 0 ? -1 : bp_render_giant_serie(doc, off, src_len, info, ctm, alpha, bm, surf, dx0, dy0, dx1 - dx0,
                                                  dy1 - dy0, hay > 0 ? &amp : NULL, pintadas, decode);
        bp_ampliada_soltar(&amp);
    }
    free(pintadas);
    return rc;
}

/* ==================== Normal-Sized Image Sampling & Rendering ==================== */

/* La muestra i de una fila de n bytes, sin decodificar; 0 si no llega. */
static inline double bp_muestra_cruda(const uint8_t *fila, size_t n, int bpc, size_t i) {
    if (bpc == 8) return i < n ? fila[i] : 0.0;
    if (bpc == 16) return 2 * i + 1 < n ? (double)((fila[2 * i] << 8) | fila[2 * i + 1]) : 0.0;
    const size_t bit = i * (size_t)bpc;
    return bit / 8 < n ? (double)((fila[bit / 8] >> (8 - bpc - (int)(bit % 8))) & ((1 << bpc) - 1)) : 0.0;
}

/* Las concentraciones de un píxel de DeviceN con más de cuatro tintas, por su función, en el espacio alternativo. */
static void bp_pixel_muchas_tintas(const uint8_t *fila, size_t n, const bp_image_info *info, int64_t ix, const bp_ps_func *tinta,
                                   double alt[4]) {
    double v[BP_CS_ESPECIAL_MAX];
    const double tope = (double)((1u << info->bpc) - 1u);
    for (int c = 0; c < info->comps; c++) {
        const double m = bp_muestra_cruda(fila, n, info->bpc, (size_t)ix * (size_t)info->comps + (size_t)c);
        v[c] = info->dmin[c] + m / tope * (info->dmax[c] - info->dmin[c]);
    }
    bp_func_eval(tinta, v, info->comps, alt, info->n_alt);
}

static inline void bp_pixel_con_tintas(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                       const bp_image_info *info, int64_t ix, int64_t iy,
                                       float *out_r, float *out_g, float *out_b, float *out_a,
                                       const bp_ps_func *tinta) {
    if (ix < 0) ix = 0;
    if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= info->img_h) iy = info->img_h - 1;

    size_t row_off = (size_t)iy * row_bytes;
    if (row_off >= raw_len) {
        *out_r = *out_g = *out_b = *out_a = 0.0f;
        return;
    }
    const uint8_t *row = raw + row_off;
    size_t row_avail = raw_len - row_off;

    int comps = info->comps;
    int bpc = info->bpc;
    if (info->lut_tipo && tinta == info->lut_tinta) { /* los mismos floats, de la tabla (bp_lut_muestras) */
        if (info->lut_tipo == 1) {
            unsigned s = 0;
            if (bpc == 8) {
                if ((size_t)ix < row_avail) s = row[ix];
            } else {
                const int ppb = 8 / bpc;
                const size_t bi = (size_t)ix / (size_t)ppb;
                if (bi < row_avail) s = (row[bi] >> ((ppb - 1 - (int)((size_t)ix % (size_t)ppb)) * bpc)) & ((1u << bpc) - 1u);
            }
            const float *l = info->lut + 4u * s;
            *out_r = l[0];
            *out_g = l[1];
            *out_b = l[2];
            *out_a = l[3];
        } else {
            const size_t p = (size_t)ix * 3u;
            *out_r = info->lut[p < row_avail ? row[p] : 0];
            *out_g = info->lut[256 + (p + 1 < row_avail ? row[p + 1] : 0)];
            *out_b = info->lut[512 + (p + 2 < row_avail ? row[p + 2] : 0)];
            *out_a = 1.0f;
        }
        return;
    }

    double vals[4] = {0.0, 0.0, 0.0, 0.0};
    double max_sample = (double)((1u << bpc) - 1u);

    if (bpc == 8) {
        size_t p = (size_t)ix * (size_t)comps;
        if (info->lut_cmyk && !tinta) {
            float lugar[4], rgb[3];
            for (size_t c = 0; c < 4; c++) lugar[c] = info->lut[256u * c + (p + c < row_avail ? row[p + c] : 0)];
            kripta_cmyk_nodos_rgb(lugar, rgb);
            *out_r = rgb[0];
            *out_g = rgb[1];
            *out_b = rgb[2];
            *out_a = 1.0f;
            return;
        }
        for (int c = 0; c < comps && c < 4; c++) {
            double s = (p + (size_t)c < row_avail) ? (double)row[p + (size_t)c] : 0.0;
            vals[c] = info->dmin[c] + (s / 255.0) * (info->dmax[c] - info->dmin[c]);
        }
    } else if (bpc == 16) {
        size_t p = (size_t)ix * (size_t)comps * 2u;
        for (int c = 0; c < comps && c < 4; c++) {
            double s = 0.0;
            if (p + (size_t)c * 2u + 1u < row_avail) {
                uint16_t v = ((uint16_t)row[p + (size_t)c * 2u] << 8) | row[p + (size_t)c * 2u + 1u];
                s = (double)v;
            }
            vals[c] = info->dmin[c] + (s / 65535.0) * (info->dmax[c] - info->dmin[c]);
        }
    } else {
        int ppb = 8 / bpc;
        uint8_t mask = (uint8_t)((1u << bpc) - 1u);
        size_t base_s = (size_t)ix * (size_t)comps;
        for (int c = 0; c < comps && c < 4; c++) {
            size_t si = base_s + (size_t)c;
            size_t bi = si / (size_t)ppb;
            double s = 0.0;
            if (bi < row_avail) {
                int shift = (ppb - 1 - (int)(si % (size_t)ppb)) * bpc;
                s = (double)((row[bi] >> shift) & mask);
            }
            vals[c] = info->dmin[c] + (s / max_sample) * (info->dmax[c] - info->dmin[c]);
        }
    }

    if (info->is_mask) {
        *out_r = info->mask_rgb[0];
        *out_g = info->mask_rgb[1];
        *out_b = info->mask_rgb[2];
        *out_a = 1.0f - bp_clampf((float)vals[0], 0.0f, 1.0f);
        return;
    }

    *out_a = 1.0f;
    if (tinta) {
        double alt[4] = {0};
        if (comps > 4) bp_pixel_muchas_tintas(row, row_avail, info, ix, tinta, alt);
        else bp_func_eval(tinta, vals, comps, alt, info->n_alt);
        memcpy(vals, alt, sizeof(vals));
    }
    switch (info->cs_type) {
        case BP_CS_GRAY:
            *out_r = *out_g = *out_b = bp_clampf((float)vals[0], 0.0f, 1.0f);
            break;
        case BP_CS_RGB:
            *out_r = bp_clampf((float)vals[0], 0.0f, 1.0f);
            *out_g = bp_clampf((float)vals[1], 0.0f, 1.0f);
            *out_b = bp_clampf((float)vals[2], 0.0f, 1.0f);
            break;
        case BP_CS_CMYK:
            bp_cmyk_to_rgb(bp_clampf((float)vals[0], 0.0f, 1.0f),
                           bp_clampf((float)vals[1], 0.0f, 1.0f),
                           bp_clampf((float)vals[2], 0.0f, 1.0f),
                           bp_clampf((float)vals[3], 0.0f, 1.0f),
                           out_r, out_g, out_b);
            break;
        case BP_CS_LAB:
            bp_lab_to_rgb((float)vals[0], (float)vals[1], (float)vals[2], out_r, out_g, out_b);
            break;
        case BP_CS_INDEXED: {
            int idx = (int)floor(bp_clampd(vals[0], 0.0, 255.0) + 0.5);
            if (idx < 0) idx = 0;
            if (idx > info->hival) idx = info->hival;
            const uint8_t *rgb = info->palette + (size_t)idx * 3u;
            *out_r = rgb[0] / 255.0f;
            *out_g = rgb[1] / 255.0f;
            *out_b = rgb[2] / 255.0f;
            break;
        }
    }
    if (info->cal.hay) bp_imagen_cal(info, out_r, out_g, out_b);
}

static inline void bp_sample_decoded_pixel(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                           const bp_image_info *info, int64_t ix, int64_t iy,
                                           float *out_r, float *out_g, float *out_b, float *out_a) {
    bp_pixel_con_tintas(raw, raw_len, row_bytes, info, ix, iy, out_r, out_g, out_b, out_a, NULL);
}

/* El sitio en los nodos de la muestra s de la tinta c, con 8 bits. Sin integrar: en un bucle, -ffast-math ordena de otra
 * forma la cuenta de /Decode. */
static __attribute__((noinline)) float bp_lut_tinta(const bp_image_info *info, int c, double s) {
    const double v = info->dmin[c] + (s / 255.0) * (info->dmax[c] - info->dmin[c]);
    return kripta_cmyk_lugar(c, bp_clampf((float)v, 0.0f, 1.0f));
}

/* Si cada tinta va de 0 a 1 o de 1 a 0. Con otro /Decode, una muestra puede caer justo entre dos float; entonces se ve el
 * orden de las cuentas, y cada compilador tiene el suyo: esas imágenes van sin tabla. */
static bool bp_decode_corriente(const bp_image_info *info) {
    for (int c = 0; c < info->comps; c++) {
        const double a = info->dmin[c], b = info->dmax[c];
        if (!((a == 0.0 && b == 1.0) || (a == 1.0 && b == 0.0))) return false;
    }
    return true;
}

/* Llena la tabla de info para muestras leídas con tinta: con 1, 2, 4 u 8 bits y una componente, el píxel es función
 * de esa muestra (2^bpc valores); en RGB de 8 bits sin tinta ni Cal, cada canal lo es de la suya, y en CMYK, el sitio
 * de cada tinta en los nodos (de ahí al color va kripta_cmyk_nodos_rgb, como en la cuenta). Las demás entradas salen
 * de bp_pixel_con_tintas con una fila de una muestra, así que la tabla da los mismos floats que la cuenta. Sin al menos
 * cuatro lecturas por valor no se llena: en una imagen diminuta costaría más que pintarla. */
static void bp_lut_muestras(bp_image_info *info, const bp_ps_func *tinta, double lecturas) {
    info->lut_tipo = 0;
    info->lut_cmyk = false;
    const int bpc = info->bpc;
    if (bpc > 8 || lecturas < 4.0 * (double)(1u << bpc)) return;
    float r, g, b, a;
    if (info->comps == 1 && (bpc == 1 || bpc == 2 || bpc == 4 || bpc == 8)) {
        for (unsigned s = 0; s < (1u << bpc); s++) {
            const uint8_t fila[1] = {(uint8_t)(bpc == 8 ? s : s << (8 - bpc))};
            bp_pixel_con_tintas(fila, 1, 1, info, 0, 0, &r, &g, &b, &a, tinta);
            info->lut[4 * s] = r;
            info->lut[4 * s + 1] = g;
            info->lut[4 * s + 2] = b;
            info->lut[4 * s + 3] = a;
        }
        info->lut_tipo = 1;
    } else if (info->comps == 3 && bpc == 8 && info->cs_type == BP_CS_RGB && !tinta && !info->cal.hay && !info->is_mask) {
        for (unsigned s = 0; s < 256; s++) {
            const uint8_t fila[3] = {(uint8_t)s, (uint8_t)s, (uint8_t)s};
            bp_pixel_con_tintas(fila, 3, 3, info, 0, 0, &r, &g, &b, &a, NULL);
            info->lut[s] = r;
            info->lut[256 + s] = g;
            info->lut[512 + s] = b;
        }
        info->lut_tipo = 3;
    } else if (info->comps == 4 && bpc == 8 && info->cs_type == BP_CS_CMYK && !tinta && !info->cal.hay && !info->is_mask &&
               bp_decode_corriente(info)) {
        for (int c = 0; c < 4; c++) {
            for (int s = 0; s < 256; s++) info->lut[256 * c + s] = bp_lut_tinta(info, c, (double)s);
        }
        info->lut_cmyk = true;
    }
    info->lut_tinta = tinta;
}

/* Muestras que lee bp_caja_de en un eje con ese paso: todas hasta 15, y desde 16, saltando, de 8 a 9. */
static double bp_caja_lecturas(double paso) {
    if (!(paso < 64.0)) return 8.0;
    const int n = (int)paso + 1, salto = n > 8 ? n / 8 : 1;
    return (double)((n + salto - 1) / salto);
}

/* Muestras que se leen, más o menos, para pintar mw x mh píxeles de una imagen con pasos (step_x, step_y). */
static double bp_imagen_lecturas(int mw, int mh, double step_x, double step_y) {
    const double por_px = step_x > 1.5 || step_y > 1.5 ? bp_caja_lecturas(step_x) * bp_caja_lecturas(step_y) : 1.0;
    return (double)mw * (double)mh * por_px;
}

/* Muestras que se convierten: con tabla de muestras (bp_tabla_bytes), cada una una vez, se lea las que se lea. */
static size_t bp_tabla_bytes(const bp_doc *doc, int64_t img_w, int64_t img_h, double step_x, double step_y, uint64_t dst_px);
static double bp_imagen_conversiones(const bp_doc *doc, const bp_image_info *info, int mw, int mh, double step_x,
                                     double step_y, double lecturas) {
    const bool tabla = bp_tabla_bytes(doc, info->img_w, info->img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh) > 0;
    return tabla ? (double)info->img_w * (double)info->img_h : lecturas;
}

/* Hilos para pintar mh filas que leen ese número de muestras, que es lo que se reparte. */
static int bp_imagen_hilos(int num_threads, int mh, double lecturas) {
    int mt = num_threads > 0 ? num_threads : 1;
    if (mt > mh) mt = mh;
    if (lecturas < 65536.0) mt = 1;
    if (mt > 32) mt = 32;
    return mt < 1 ? 1 : mt;
}

typedef struct bp_norm_worker_args {
    const uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    const bp_image_info *info;
    float *tabla; /* bp_sample_decoded_pixel de cada muestra de la imagen (RGBA, por filas), o NULL */
    bp_mat inv_ctm;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int dx0, dx1;
    int y_start, y_end;
    double step_x, step_y;
} bp_norm_worker_args;

/* bp_sample_decoded_pixel, leído de la tabla si la hay: la misma sujeción de (ix, iy) y los mismos valores. */
static inline void bp_norm_sample(const bp_norm_worker_args *w, int64_t ix, int64_t iy,
                                  float *out_r, float *out_g, float *out_b, float *out_a) {
    const bp_image_info *info = w->info;
    if (!w->tabla) {
        bp_sample_decoded_pixel(w->raw, w->raw_len, w->row_bytes, info, ix, iy, out_r, out_g, out_b, out_a);
        return;
    }
    if (ix < 0) ix = 0;
    if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= info->img_h) iy = info->img_h - 1;
    const float *t = w->tabla + ((size_t)iy * (size_t)info->img_w + (size_t)ix) * 4u;
    *out_r = t[0];
    *out_g = t[1];
    *out_b = t[2];
    *out_a = t[3];
}

/* Las filas [y_start, y_end) de la tabla de muestras de w->tabla. */
static void *bp_norm_tabla_worker(void *arg) {
    bp_norm_worker_args *w = (bp_norm_worker_args *)arg;
    const bp_image_info *info = w->info;
    float *t = w->tabla + (size_t)w->y_start * (size_t)info->img_w * 4u;
    for (int64_t iy = w->y_start; iy < w->y_end; iy++) {
        for (int64_t ix = 0; ix < info->img_w; ix++, t += 4) {
            bp_sample_decoded_pixel(w->raw, w->raw_len, w->row_bytes, info, ix, iy, &t[0], &t[1], &t[2], &t[3]);
        }
    }
    return NULL;
}

/* Media de cnt muestras sumadas ya por su alfa; sin tinta, (r, g, b, a) se queda como estaba. */
static inline void bp_media(int cnt, float sr, float sg, float sb, float sa, float *r, float *g, float *b, float *a) {
    if (cnt > 0 && sa > 0.0f) {
        float inv_c = 1.0f / (float)cnt;
        *a = sa * inv_c;
        *r = sr / sa;
        *g = sg / sa;
        *b = sb / sa;
    }
}

/* Muestras que promedia un píxel de una imagen reducida: [x0, x1) x [y0, y1), a saltos que dejan 15 por eje como
 * mucho. */
typedef struct bp_caja_muestras {
    int64_t x0, x1, y0, y1, paso_x, paso_y;
} bp_caja_muestras;

/* Con saltos, lo que se corre la muestra k-ésima en un eje. Siempre las mismas columnas y filas confundirían una trama (rayas
 * o puntos de 2 o 4 muestras) con un color liso; así, ocho k seguidas pasan por todos los restos del salto. Quien llama forma
 * k con la fila y la columna, distinta en cada eje: ni la novena fila ni un ajedrez repiten el corrimiento de otra. */
static inline int64_t bp_corrimiento(int k, int64_t paso) { return (int64_t)((unsigned)k * 5u & 7u) * paso >> 3; }

static inline bp_caja_muestras bp_caja_de(double sx, double sy, double step_x, double step_y, int64_t w, int64_t h) {
    int64_t ix0 = (int64_t)floor(sx - 0.5 * step_x);
    int64_t ix1 = (int64_t)ceil(sx + 0.5 * step_x);
    int64_t iy0 = (int64_t)floor(sy - 0.5 * step_y);
    int64_t iy1 = (int64_t)ceil(sy + 0.5 * step_y);
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix0 >= ix1) ix1 = ix0 + 1 <= w ? ix0 + 1 : ix0;
    if (iy0 >= iy1) iy1 = iy0 + 1 <= h ? iy0 + 1 : iy0;
    return (bp_caja_muestras){ix0, ix1, iy0, iy1, (ix1 - ix0 > 8) ? (ix1 - ix0) / 8 : 1,
                              (iy1 - iy0 > 8) ? (iy1 - iy0) / 8 : 1};
}

/* ISO 32000-1, 8.9.5.3: con /Interpolate, el color de una muestra va pasando al de sus vecinas. Sin él, las plantillas y las
 * de paleta llevan el de la muestra en la que caen; las demás se reparten siempre. */
static inline bool bp_ampliada_nitida(const bp_image_info *info) {
    return !info->suave && (info->is_mask || info->cs_type == BP_CS_INDEXED);
}

/* La caja c a saltos: las muestras que lee, y su suma. Aparte, para que el bucle sin saltos siga siendo el corto. */
static __attribute__((noinline)) int bp_norm_saltos(const bp_norm_worker_args *w, const bp_caja_muestras *c,
                                                   float *psr, float *psg, float *psb, float *psa) {
    float sr = 0, sg = 0, sb = 0, sa = 0;
    int cnt = 0, fila = 0;
    for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
        int col = 0;
        for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++) {
            const int64_t ix = x + bp_corrimiento(fila + 2 * col, c->paso_x);
            const int64_t iy = y + bp_corrimiento(fila + 3 * col, c->paso_y);
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            bp_norm_sample(w, ix, iy, &pr, &pg, &pb, &pa);
            sr += pr * pa;
            sg += pg * pa;
            sb += pb * pa;
            sa += pa;
            cnt++;
        }
    }
    *psr = sr;
    *psg = sg;
    *psb = sb;
    *psa = sa;
    return cnt;
}

static void *bp_render_normal_worker(void *arg) {
    bp_norm_worker_args *w = (bp_norm_worker_args *)arg;
    const bp_image_info *info = w->info;
    bp_mat inv = w->inv_ctm;
    bool use_nearest = bp_ampliada_nitida(info);
    bool downsample = (w->step_x > 1.5 || w->step_y > 1.5);

    for (int dy = w->y_start; dy < w->y_end; dy++) {
        double py = (double)dy + 0.5;
        for (int dx = w->dx0; dx < w->dx1; dx++) {
            double px = (double)dx + 0.5;
            double u, v;
            bp_mat_apply(inv, px, py, &u, &v);
            if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;

            double sx = u * (double)info->img_w;
            double sy = (1.0 - v) * (double)info->img_h;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;

            if (downsample) {
                bp_caja_muestras c = bp_caja_de(sx, sy, w->step_x, w->step_y, info->img_w, info->img_h);
                float sr = 0, sg = 0, sb = 0, sa = 0;
                int cnt = 0;
                const bool salta = c.paso_x > 1 || c.paso_y > 1;
                if (salta) cnt = bp_norm_saltos(w, &c, &sr, &sg, &sb, &sa);
                for (int64_t iy = c.y0; !salta && iy < c.y1; iy++) {
                    for (int64_t ix = c.x0; ix < c.x1; ix++) {
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        bp_norm_sample(w, ix, iy, &pr, &pg, &pb, &pa);
                        sr += pr * pa;
                        sg += pg * pa;
                        sb += pb * pa;
                        sa += pa;
                        cnt++;
                    }
                }
                bp_media(cnt, sr, sg, sb, sa, &r, &g, &b, &a);
            } else if (use_nearest) {
                int64_t ix = (int64_t)floor(sx);
                int64_t iy = (int64_t)floor(sy);
                bp_norm_sample(w, ix, iy, &r, &g, &b, &a);
            } else {
                double fx = sx - 0.5;
                double fy = sy - 0.5;
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_norm_sample(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_norm_sample(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_norm_sample(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_norm_sample(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
                g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
                b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
                a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
            }

            float sa = a * w->alpha;
            if (sa > 0.0f) {
                bp_composite_pixel(w->surf, dy * w->surf->w + dx, r, g, b, sa, w->bm);
            }
        }
    }
    return NULL;
}

/* ==================== Máscaras de imagen: /SMask, /Mask plantilla y /Mask clave de color ====================
 * Procedencia: kret-pdf-engine, etiqueta arena-5f0974a (no0bie, AGPL-3.0), src/bp_stream.c: bp_image_mask,
 * bp_free_image_mask, bp_load_image_mask, bp_smask_alpha, bp_colorkey_masked y el bucle de
 * bp_render_normal_worker con máscara (aquí bp_render_masked_worker). Adaptación de Kripta Studios
 * (2026-12-20): sin ICC ni rejilla reducida (la rejilla de muestras es la decodificada); la máscara
 * suave sin /ColorSpace se lee como DeviceGray de una componente; las imágenes sin máscara van por
 * bp_render_normal_worker. */

typedef struct bp_image_mask {
    uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    bp_image_info info;
    bool free_stbi;
    bool stencil;      /* true for an /ImageMask stencil: alpha = 1 - sample */
} bp_image_mask;

static void bp_free_image_mask(bp_image_mask *mask) {
    if (!mask || !mask->raw) return;
    if (mask->free_stbi) stbi_image_free(mask->raw);
    else free(mask->raw);
    mask->raw = NULL;
}

/* Decode and normalize an image mask stream. Returns false (leaving the mask empty) if the stream is missing,
 * malformed or undecodable, in which case the image is rendered unmasked. Only the samples in caja are needed. */
static bool bp_load_image_mask(bp_doc *doc, bp_arena *arena, const bp_val *mask_stm,
                               bool stencil, const double caja[4], bp_image_mask *mask) {
    memset(mask, 0, sizeof(*mask));
    if (!mask_stm || mask_stm->type != BP_VAL_STREAM) return false;
    bp_image_info mi;
    if (!bp_parse_image_info(doc, arena, mask_stm, &mi)) return false;
    mi.cal.hay = false; /* una máscara no lleva color */
    bool use_stencil = stencil && mi.is_mask;
    size_t dlen = 0;
    uint8_t *dec = bp_decode_stream(doc, arena, mask_stm, &dlen);
    if (!dec) return false;
    uint8_t *pixels = dec;
    bool free_stbi = false;
    if (mi.is_dct) {
        int jw = 0, jh = 0, jch = 0;
        stbi_uc *gray = stbi_load_from_memory(dec, (int)dlen, &jw, &jh, &jch, 1);
        free(dec);
        if (!gray || jw <= 0 || jh <= 0) {
            if (gray) stbi_image_free(gray);
            return false;
        }
        mi.img_w = jw;
        mi.img_h = jh;
        mi.bpc = 8;
        pixels = gray;
        dlen = (size_t)jw * (size_t)jh;
        free_stbi = true;
    } else if (mi.is_jpx) {
        mi.sin_cs = false; /* una componente, diga lo que diga */
        mi.comps = 1;
        mi.cs_type = BP_CS_GRAY;
        pixels = bp_jpx(doc, arena, mask_stm->u.stream.dict, dec, dlen, &mi, UINT32_MAX, UINT32_MAX, caja, 1, NULL);
        free(dec);
        if (!pixels) return false;
        dlen = (size_t)mi.img_w * (size_t)mi.img_h;
    }
    if (!use_stencil) { /* soft masks are single-component DeviceGray images */
        mi.is_mask = false;
        mi.cs_type = BP_CS_GRAY;
        mi.comps = 1;
        mi.dmin[0] = 0.0;
        mi.dmax[0] = 1.0;
        bp_val *dv = bp_dict_get_resolved(doc, arena, mask_stm->u.stream.dict, "Decode");
        if (dv && dv->type == BP_VAL_ARRAY && dv->u.arr.len >= 2) {
            mi.dmin[0] = bp_val_num(bp_resolve(doc, arena, dv->u.arr.items[0]), 0.0);
            mi.dmax[0] = bp_val_num(bp_resolve(doc, arena, dv->u.arr.items[1]), 1.0);
        }
    }
    mask->raw = pixels;
    mask->raw_len = dlen;
    mask->row_bytes = ((size_t)mi.img_w * (size_t)mi.comps * (size_t)mi.bpc + 7u) / 8u;
    bp_lut_muestras(&mi, NULL, (double)mi.img_w * (double)mi.img_h); /* bp_smask_alpha la lee sin tinta */
    mask->info = mi;
    mask->free_stbi = free_stbi;
    mask->stencil = use_stencil;
    return true;
}

static inline float bp_smask_alpha(const bp_image_mask *mask,
                                   int64_t main_w, int64_t main_h,
                                   int64_t ix, int64_t iy) {
    if (!mask || !mask->raw || !mask->info.img_w || !mask->info.img_h) return 1.0f;
    if (main_w <= 0 || main_h <= 0) return 1.0f;
    if (ix < 0) ix = 0;
    else if (ix >= main_w) ix = main_w - 1;
    if (iy < 0) iy = 0;
    else if (iy >= main_h) iy = main_h - 1;
    int64_t mx = ix, my = iy;
    if (mask->info.img_w != main_w) {
        mx = (int64_t)floor(((double)ix + 0.5) * (double)mask->info.img_w / (double)main_w);
    }
    if (mask->info.img_h != main_h) {
        my = (int64_t)floor(((double)iy + 0.5) * (double)mask->info.img_h / (double)main_h);
    }
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    bp_sample_decoded_pixel(mask->raw, mask->raw_len, mask->row_bytes, &mask->info,
                            mx, my, &r, &g, &b, &a);
    return bp_clampf(mask->stencil ? a : r, 0.0f, 1.0f);
}

/* Una imagen cuya /SMask trae /Matte viene ya mezclada con ese color: c' = m + alfa * (c - m). Deja en sus muestras el color
 * sin mezclar (ISO 32000-1, 11.6.5.3), en 8 bits; *pixels cambia de memoria si venía en otros. m son las n componentes de
 * /Matte. La norma pide que imagen y máscara midan lo mismo: si no, no se toca, ni tampoco en Indexed, donde no se puede. */
static void bp_quitar_matte(bp_image_info *info, uint8_t **pixels, size_t *len, const bp_image_mask *mask, const double *m, int n) {
    const int64_t w = info->img_w, h = info->img_h;
    const int comps = info->comps;
    if (mask->info.img_w != w || mask->info.img_h != h || info->cs_type == BP_CS_INDEXED || (n != comps && n != 1)) return;
    if (info->bpc != 8) {
        const size_t fila = ((size_t)w * (size_t)comps * (size_t)info->bpc + 7u) / 8u, nueva = (size_t)w * (size_t)comps;
        uint8_t *q = (uint8_t *)calloc((size_t)h, nueva);
        if (!q) return;
        const double tope = (double)((1u << info->bpc) - 1u);
        for (size_t y = 0; y < (size_t)h && y * fila < *len; y++) {
            for (size_t i = 0; i < nueva; i++)
                q[y * nueva + i] = (uint8_t)(bp_muestra_cruda(*pixels + y * fila, *len - y * fila, info->bpc, i) / tope * 255.0 + 0.5);
        }
        free(*pixels);
        *pixels = q;
        *len = (size_t)h * nueva;
        info->bpc = 8;
    }
    double mezcla[BP_CS_ESPECIAL_MAX]; /* /Matte, en la escala de las muestras */
    for (int c = 0; c < comps; c++) {
        const double ancho = info->dmax[c] - info->dmin[c];
        if (ancho == 0.0) return;
        mezcla[c] = (m[n == 1 ? 0 : c] - info->dmin[c]) / ancho * 255.0;
    }
    uint8_t *p = *pixels;
    size_t queda = *len / (size_t)comps;
    for (int64_t y = 0; y < h; y++) {
        for (int64_t x = 0; x < w && queda > 0; x++, queda--, p += comps) {
            const float a = bp_smask_alpha(mask, w, h, x, y);
            if (a <= 0.0f || a >= 1.0f) continue;
            for (int c = 0; c < comps; c++)
                p[c] = (uint8_t)(bp_clampd(mezcla[c] + (p[c] - mezcla[c]) / a, 0.0, 255.0) + 0.5);
        }
    }
}

/* True when the source sample at (ix, iy) matches a colour-key /Mask array. Ranges are compared with raw
 * component sample values (before /Decode and colour conversion), as PDF colour key masking requires. */
static inline bool bp_colorkey_masked(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                      const bp_image_info *info, const double *ranges,
                                      int64_t ix, int64_t iy) {
    if (!ranges || !raw || info->comps <= 0 || info->comps > BP_CS_ESPECIAL_MAX) return false;
    if (ix < 0) ix = 0;
    else if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    else if (iy >= info->img_h) iy = info->img_h - 1;
    size_t row_off = (size_t)iy * row_bytes;
    if (row_off >= raw_len) return false;
    const uint8_t *row = raw + row_off;
    size_t row_avail = raw_len - row_off;
    int comps = info->comps;
    int bpc = info->bpc;
    if (bpc == 8) {
        size_t p = (size_t)ix * (size_t)comps;
        for (int c = 0; c < comps; c++) {
            double v = (p + (size_t)c < row_avail) ? (double)row[p + (size_t)c] : 0.0;
            if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
        }
        return true;
    }
    if (bpc == 16) {
        size_t p = (size_t)ix * (size_t)comps * 2u;
        for (int c = 0; c < comps; c++) {
            double v = 0.0;
            if (p + (size_t)c * 2u + 1u < row_avail) {
                v = (double)(((uint16_t)row[p + (size_t)c * 2u] << 8) |
                             row[p + (size_t)c * 2u + 1u]);
            }
            if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
        }
        return true;
    }
    int ppb = 8 / bpc;
    uint8_t mask = (uint8_t)((1u << bpc) - 1u);
    size_t base_s = (size_t)ix * (size_t)comps;
    for (int c = 0; c < comps; c++) {
        size_t si = base_s + (size_t)c;
        size_t bi = si / (size_t)ppb;
        double v = 0.0;
        if (bi < row_avail) {
            int shift = (ppb - 1 - (int)(si % (size_t)ppb)) * bpc;
            v = (double)((row[bi] >> shift) & mask);
        }
        if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
    }
    return true;
}

typedef struct bp_mask_worker_args {
    const uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    const bp_image_info *info;
    int64_t native_w, native_h;
    const bp_image_mask *smask;
    const bp_image_mask *fina; /* en vez de smask, si no mide lo mismo que la imagen (bp_mask_fina) */
    const double *colorkey;
    float *tabla; /* bp_mask_muestra de cada muestra de la imagen (RGBA, por filas), o NULL */
    bp_mat inv_ctm;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int dx0, dx1;
    int y_start, y_end;
    double step_x, step_y;
} bp_mask_worker_args;

static inline void bp_mask_sample(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                  float *r, float *g, float *b, float *a) {
    bp_pixel_con_tintas(w->raw, w->raw_len, w->row_bytes, w->info, ix, iy, r, g, b, a, w->info->tinta);
}

/* Una muestra con su máscara, como la usa el bilineal de bp_render_masked_worker: el alfa por el de /SMask o
 * /Mask plantilla, y a cero si la clave de color la enmascara. */
static inline void bp_mask_muestra(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                   float *r, float *g, float *b, float *a) {
    bp_mask_sample(w, ix, iy, r, g, b, a);
    if (w->smask && w->smask->raw) *a *= bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
    if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, w->info, w->colorkey, ix, iy))
        *a = 0.0f;
}

/* bp_mask_muestra leída de la tabla, con la misma sujeción de (ix, iy) a la imagen. */
static inline void bp_mask_tabla_leer(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                      float *r, float *g, float *b, float *a) {
    if (ix < 0) ix = 0;
    if (ix >= w->native_w) ix = w->native_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= w->native_h) iy = w->native_h - 1;
    const float *t = w->tabla + ((size_t)iy * (size_t)w->native_w + (size_t)ix) * 4u;
    *r = t[0];
    *g = t[1];
    *b = t[2];
    *a = t[3];
}

/* Las filas [y_start, y_end) de la tabla de w->tabla. */
static void *bp_mask_tabla_worker(void *arg) {
    bp_mask_worker_args *w = (bp_mask_worker_args *)arg;
    float *t = w->tabla + (size_t)w->y_start * (size_t)w->native_w * 4u;
    for (int64_t iy = w->y_start; iy < w->y_end; iy++) {
        for (int64_t ix = 0; ix < w->native_w; ix++, t += 4) bp_mask_muestra(w, ix, iy, &t[0], &t[1], &t[2], &t[3]);
    }
    return NULL;
}

/* El alfa en (u, v) de una máscara con otras medidas que la imagen, leída en su propia rejilla (8.9.6.3 y 11.6.5.3: las dos
 * llenan el mismo cuadrado unidad). Por las muestras de la imagen se perdería el detalle de una más fina, y los bordes de
 * una más basta caerían donde no son. */
static float bp_mask_fina(const bp_mask_worker_args *w, double u, double v) {
    const bp_image_mask *m = w->fina;
    const int64_t mw = m->info.img_w, mh = m->info.img_h;
    const double sx = u * (double)mw, sy = (1.0 - v) * (double)mh;
    const double paso_x = w->step_x * (double)mw / (double)w->native_w;
    const double paso_y = w->step_y * (double)mh / (double)w->native_h;
    if (paso_x > 1.5 || paso_y > 1.5) {
        const bp_caja_muestras c = bp_caja_de(sx, sy, paso_x, paso_y, mw, mh);
        float suma = 0.0f;
        const bool salta = c.paso_x > 1 || c.paso_y > 1;
        int cnt = 0, fila = 0;
        for (int64_t iy = c.y0; iy < c.y1; iy += c.paso_y, fila++) {
            int col = 0;
            for (int64_t ix = c.x0; ix < c.x1; ix += c.paso_x, cnt++, col++)
                suma += !salta ? bp_smask_alpha(m, mw, mh, ix, iy)
                               : bp_smask_alpha(m, mw, mh, ix + bp_corrimiento(fila + 2 * col, c.paso_x),
                                                iy + bp_corrimiento(fila + 3 * col, c.paso_y));
        }
        return cnt ? suma / (float)cnt : 0.0f;
    }
    /* una más basta que la imagen va a escalones, como cuando se leía por las muestras de la imagen */
    const bool basta = mw <= w->native_w && mh <= w->native_h && !m->info.suave;
    if (basta || bp_ampliada_nitida(&m->info)) return bp_smask_alpha(m, mw, mh, (int64_t)floor(sx), (int64_t)floor(sy));
    const double fx = sx - 0.5, fy = sy - 0.5;
    const int64_t x0 = (int64_t)floor(fx), y0 = (int64_t)floor(fy);
    const float tx = (float)(fx - (double)x0), ty = (float)(fy - (double)y0);
    const float a00 = bp_smask_alpha(m, mw, mh, x0, y0), a10 = bp_smask_alpha(m, mw, mh, x0 + 1, y0);
    const float a01 = bp_smask_alpha(m, mw, mh, x0, y0 + 1), a11 = bp_smask_alpha(m, mw, mh, x0 + 1, y0 + 1);
    return (1.0f - ty) * ((1.0f - tx) * a00 + tx * a10) + ty * ((1.0f - tx) * a01 + tx * a11);
}

/* El bilineal entre muestras que se pintan y muestras que no (ISO 32000-1, 8.9.6.4: con clave de color, la muestra cuyo
 * color cae en los rangos no se pinta). m[i] es una muestra con su peso por su alfa en m[i][3]. Lo que se reparte entre
 * unas y otras es cuánto se pinta, el alfa; el color es el de las que se pintan, cada una con su peso: una muestra
 * enmascarada no tiene color que dar a sus vecinas. */
static inline void bp_bilineal_pintadas(const float m[4][4], float *r, float *g, float *b, float *a) {
    const float s = m[0][3] + m[1][3] + m[2][3] + m[3][3];
    *a = s;
    if (!(s > 0.0f)) return;
    *r = (m[0][0] * m[0][3] + m[1][0] * m[1][3] + m[2][0] * m[2][3] + m[3][0] * m[3][3]) / s;
    *g = (m[0][1] * m[0][3] + m[1][1] * m[1][3] + m[2][1] * m[2][3] + m[3][1] * m[3][3]) / s;
    *b = (m[0][2] * m[0][3] + m[1][2] * m[1][3] + m[2][2] * m[2][3] + m[3][2] * m[3][3]) / s;
}

/* Como bp_norm_saltos, con su máscara. */
static __attribute__((noinline)) int bp_mask_saltos(const bp_mask_worker_args *w, const bp_caja_muestras *c,
                                                   float *psr, float *psg, float *psb, float *psa) {
    const bp_image_info *info = w->info;
    float sr = 0, sg = 0, sb = 0, sa = 0;
    int cnt = 0, fila = 0;
    for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
        int col = 0;
        for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++) {
            const int64_t ix = x + bp_corrimiento(fila + 2 * col, c->paso_x);
            const int64_t iy = y + bp_corrimiento(fila + 3 * col, c->paso_y);
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            bp_mask_sample(w, ix, iy, &pr, &pg, &pb, &pa);
            float ma = bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
            if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                  w->colorkey, ix, iy)) ma = 0.0f;
            sr += pr * pa * ma;
            sg += pg * pa * ma;
            sb += pb * pa * ma;
            sa += pa * ma;
            cnt++;
        }
    }
    *psr = sr;
    *psg = sg;
    *psb = sb;
    *psa = sa;
    return cnt;
}

/* Imágenes con /SMask, plantilla o clave de color; nunca una ImageMask, a la que quien llama no se las lee. */
static void *bp_render_masked_worker(void *arg) {
    bp_mask_worker_args *w = (bp_mask_worker_args *)arg;
    const bp_image_info *info = w->info;
    bp_mat inv = w->inv_ctm;
    bool use_nearest = bp_ampliada_nitida(info);
    bool downsample = (w->step_x > 1.5 || w->step_y > 1.5);

    for (int dy = w->y_start; dy < w->y_end; dy++) {
        double py = (double)dy + 0.5;
        for (int dx = w->dx0; dx < w->dx1; dx++) {
            double px = (double)dx + 0.5;
            double u, v;
            bp_mat_apply(inv, px, py, &u, &v);
            if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;

            double sx = u * (double)w->native_w;
            double sy = (1.0 - v) * (double)w->native_h;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;

            if (downsample) {
                bp_caja_muestras c = bp_caja_de(sx, sy, w->step_x, w->step_y, w->native_w, w->native_h);
                float sr = 0, sg = 0, sb = 0, sa = 0;
                int cnt = 0;
                const bool salta = c.paso_x > 1 || c.paso_y > 1;
                if (salta) cnt = bp_mask_saltos(w, &c, &sr, &sg, &sb, &sa);
                for (int64_t iy = c.y0; !salta && iy < c.y1; iy++) {
                    for (int64_t ix = c.x0; ix < c.x1; ix++) {
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        bp_mask_sample(w, ix, iy, &pr, &pg, &pb, &pa);
                        float ma = bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
                        if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                              w->colorkey, ix, iy)) ma = 0.0f;
                        sr += pr * pa * ma;
                        sg += pg * pa * ma;
                        sb += pb * pa * ma;
                        sa += pa * ma;
                        cnt++;
                    }
                }
                bp_media(cnt, sr, sg, sb, sa, &r, &g, &b, &a);
            } else if (use_nearest) {
                int64_t ix = (int64_t)floor(sx);
                int64_t iy = (int64_t)floor(sy);
                if (w->tabla) {
                    bp_mask_tabla_leer(w, ix, iy, &r, &g, &b, &a);
                } else {
                    bp_mask_sample(w, ix, iy, &r, &g, &b, &a);
                    a *= bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
                    if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                          w->colorkey, ix, iy)) a = 0.0f;
                }
            } else if (w->tabla) {
                double fx = sx - 0.5;
                double fy = sy - 0.5;
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_mask_tabla_leer(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_mask_tabla_leer(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_mask_tabla_leer(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_mask_tabla_leer(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                if (w->colorkey && (a00 == 0.0f || a10 == 0.0f || a01 == 0.0f || a11 == 0.0f)) {
                    const float m[4][4] = {{r00, g00, b00, a00 * w00}, {r10, g10, b10, a10 * w10},
                                           {r01, g01, b01, a01 * w01}, {r11, g11, b11, a11 * w11}};
                    bp_bilineal_pintadas(m, &r, &g, &b, &a);
                } else {
                    r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
                    g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
                    b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
                    a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
                }
            } else {
                double fx = sx - 0.5;
                double fy = sy - 0.5;
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_mask_sample(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_mask_sample(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_mask_sample(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_mask_sample(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);
                if (w->smask && w->smask->raw) {
                    a00 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0,     y0);
                    a10 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0 + 1, y0);
                    a01 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0,     y0 + 1);
                    a11 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0 + 1, y0 + 1);
                }
                if (w->colorkey) {
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0,     y0))     a00 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0 + 1, y0))     a10 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0,     y0 + 1)) a01 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0 + 1, y0 + 1)) a11 = 0.0f;
                }

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                if (w->colorkey && (a00 == 0.0f || a10 == 0.0f || a01 == 0.0f || a11 == 0.0f)) {
                    const float m[4][4] = {{r00, g00, b00, a00 * w00}, {r10, g10, b10, a10 * w10},
                                           {r01, g01, b01, a01 * w01}, {r11, g11, b11, a11 * w11}};
                    bp_bilineal_pintadas(m, &r, &g, &b, &a);
                } else {
                    r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
                    g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
                    b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
                    a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
                }
            }

            if (w->fina && a > 0.0f) a *= bp_mask_fina(w, u, v);
            float sa = a * w->alpha;
            if (sa > 0.0f) {
                bp_composite_pixel(w->surf, dy * w->surf->w + dx, r, g, b, sa, w->bm);
            }
        }
    }
    return NULL;
}

/* ==================== Public Image XObject Entry Point ==================== */

/* Tope de las tablas de muestras de los trabajadores de imagen: 4 Mpx de imagen (64 MiB). */
#define BP_TABLA_MAX_PX ((uint64_t)1 << 22)

/* Bytes de la tabla de muestras (RGBA float por muestra) de una imagen de img_w x img_h muestras que se pinta
 * en dst_px píxeles, o 0 si no compensa: con reducción (paso de más de 1,5 muestras; los trabajadores promedian
 * solo algunas), si la imagen tiene más de cuatro veces las muestras de los píxeles que se pintan, o si pasa del
 * tope o de un octavo del presupuesto de memoria del documento. */
static size_t bp_tabla_bytes(const bp_doc *doc, int64_t img_w, int64_t img_h, double step_x, double step_y,
                             uint64_t dst_px) {
    if (!(step_x <= 1.5 && step_y <= 1.5) || img_w <= 0 || img_h <= 0) return 0;
    uint64_t src_px = (uint64_t)img_w * (uint64_t)img_h;
    if (src_px > BP_TABLA_MAX_PX || src_px > 4u * dst_px) return 0;
    size_t bytes = (size_t)src_px * 4u * sizeof(float);
    if (doc->mem_budget_bytes > 0 && bytes > doc->mem_budget_bytes / 8u) return 0;
    return bytes;
}

/* Tareas de una tabla de img_h filas (a lo sumo nt, y una sola si la imagen es pequeña): reparte las filas en
 * [y0[t], y1[t]) y devuelve cuántas. */
static int bp_tabla_tareas(int img_h, int64_t src_px, int nt, int y0[32], int y1[32]) {
    if (nt > img_h) nt = img_h;
    if (nt > 32) nt = 32;
    if (src_px < 65536 || nt < 1) nt = 1;
    for (int t = 0; t < nt; t++) {
        y0[t] = (int)(((int64_t)img_h * t) / nt);
        y1[t] = (int)(((int64_t)img_h * (t + 1)) / nt);
    }
    return nt;
}

/* fn sobre las n tareas de base (tam bytes cada una): la 0 en quien llama y las demás en hilos, como los
 * trabajadores de imagen (en quien llama si no se puede crear el hilo). */
static void bp_tabla_lanzar(void *(*fn)(void *), void *base, size_t tam, int n) {
    pthread_t tids[32];
    bool tok[32] = {0};
    for (int t = 1; t < n; t++) {
        void *a = (char *)base + (size_t)t * tam;
        if (bp_pthread_create_small(&tids[t], fn, a) == 0) tok[t] = true;
        else fn(a);
    }
    fn(base);
    for (int t = 1; t < n; t++) {
        if (tok[t]) pthread_join(tids[t], NULL);
    }
}

#include "kripta_imagen_filas.inc"

/* La caja exacta de una imagen ya decodificada, alineada con los ejes y reducida en los dos: lo que hace
 * bp_render_giant_streaming con bp_reparto (cada muestra, con pesos enteros, a las celdas que pisa, y el color de la
 * media una vez por celda), pero con las filas en memoria y repartiendo entre hilos las de salida [y0, y1). Los bordes,
 * como en bp_render_normal_worker: la celda es de la imagen si lo es su centro, y entonces va entera; con la cobertura
 * de cada borde, dos imágenes que se tocan dejarían entre ellas una costura clara. */
typedef struct bp_caja_tarea {
    const uint8_t *pixels;
    size_t row_bytes;
    const bp_image_info *info;
    const bp_reparto *rp;
    bp_surface *surf;
    float alpha;
    bp_blend_mode bm;
    bool apply_decode;
    int dx0, dy0, dst_w, dst_h, y0, y1;
    int64_t r0, r1;    /* las filas de la imagen que caen en [y0, y1) */
    bp_mat inv;        /* la inversa del ctm: el píxel es de la imagen si su centro cae en ella, como en bp_render_normal_worker */
    const int *dy;     /* de cada fila de la imagen, sus celdas (bp_reparto_filas): n, dy[0], dy[1] */
    const uint32_t *peso;
    uint64_t *acc;     /* 8 dst_w: la fila de salida en curso y la de la imagen */
} bp_caja_tarea;

/* Pinta la fila de salida dy con la cobertura entera, solo en las celdas cuyo centro cae en la imagen. */
static void bp_caja_pintar(const bp_caja_tarea *t, int dy, uint64_t *acc) {
    const double py = (double)(t->dy0 + dy) + 0.5;
    for (int dx = 0; dx < t->dst_w; dx++) {
        double u, v;
        bp_mat_apply(t->inv, (double)(t->dx0 + dx) + 0.5, py, &u, &v);
        if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) acc[(size_t)dx * 4u + 3u] = 0;
    }
    bp_composite_accum_row(t->surf, t->dy0 + dy, t->dx0, t->dst_w, acc, t->info, t->alpha, t->bm, t->apply_decode, 0.0);
}

static void *bp_caja_obrero(void *arg) {
    bp_caja_tarea *t = (bp_caja_tarea *)arg;
    const size_t n_u64 = (size_t)t->dst_w * 4u;
    uint64_t *acc = t->acc;
    int cur = -1;
    for (int64_t r = t->r0; r < t->r1; r++) {
        const int n = t->dy[3 * r], *dy = t->dy + 3 * r + 1;
        const uint32_t *peso = t->peso + 2 * r;
        bool mia = false;
        for (int k = 0; k < n; k++) mia |= dy[k] >= t->y0 && dy[k] < t->y1;
        if (!mia) continue;
        memset(acc + n_u64, 0, n_u64 * sizeof(uint64_t));
        bp_reparto_sumar(t->rp, t->pixels + (size_t)r * t->row_bytes, t->dst_w, t->info, acc + n_u64);
        for (int k = 0; k < n; k++) {
            if (dy[k] < t->y0 || dy[k] >= t->y1) continue;
            if (dy[k] != cur) {
                if (cur >= 0) {
                    bp_caja_pintar(t, cur, acc);
                    memset(acc, 0, n_u64 * sizeof(uint64_t));
                }
                cur = dy[k];
            }
            bp_reparto_acumular(acc, acc + n_u64, n_u64, peso[k]);
        }
    }
    if (cur >= 0) bp_caja_pintar(t, cur, acc);
    return NULL;
}

/* Pinta con la caja exacta (bp_caja_obrero) la imagen de 8 bits reducida en los dos ejes y alineada con ellos, si su
 * color sale de cada muestra por separado (gris, RGB, CMYK o indexada, sin tinta, sin Cal, y con /Decode solo en gris
 * y RGB y dentro de [0, 1], donde conmuta con la media) y están todas sus filas. Devuelve false sin pintar nada si no. */
/* La imagen vale para la caja exacta: de 8 bits, en gris, RGB, CMYK o indexada, sin tinta ni Cal, con /Decode solo en gris
 * y RGB y dentro de [0, 1] (donde conmuta con la media), con todas sus filas y con BP_CAJA_MIN_MUESTRAS al menos. */
#define BP_CAJA_MIN_MUESTRAS 16384 /* por debajo, preparar el reparto cuesta más que lo que ahorra */
/* Con más de BP_CAJA_MAX_PASO muestras por píxel en un eje, la caja exacta lee más que bp_caja_de, que se queda en 15
 * por eje: una imagen grande dibujada muchas veces en unos pocos píxeles costaría todas sus muestras cada vez. */
#define BP_CAJA_MAX_PASO 16.0
static inline bool bp_caja_paso_vale(int64_t w, int64_t h, bp_mat ctm) {
    return (double)w <= BP_CAJA_MAX_PASO * fabs(ctm.a) && (double)h <= BP_CAJA_MAX_PASO * fabs(ctm.d);
}
static bool bp_imagen_caja_vale(const bp_image_info *info, size_t pixels_len, size_t row_bytes) {
    if (info->bpc != 8 || info->is_mask || info->transformacion || info->tinta || info->cal.hay) return false;
    if ((uint64_t)info->img_w * (uint64_t)info->img_h < BP_CAJA_MIN_MUESTRAS) return false;
    const int comps = info->cs_type == BP_CS_RGB ? 3 : info->cs_type == BP_CS_CMYK ? 4 : 1;
    if (!(info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY || info->cs_type == BP_CS_CMYK ||
          info->cs_type == BP_CS_INDEXED) || info->comps != comps)
        return false;
    if (!info->is_default_decode) {
        if (info->cs_type != BP_CS_RGB && info->cs_type != BP_CS_GRAY) return false;
        for (int c = 0; c < comps; c++)
            if (!(info->dmin[c] >= 0.0 && info->dmin[c] <= 1.0 && info->dmax[c] >= 0.0 && info->dmax[c] <= 1.0)) return false;
    }
    return row_bytes == (size_t)info->img_w * (size_t)comps && (uint64_t)info->img_h <= pixels_len / row_bytes;
}

/* Muestras de la imagen que caen en dst_w x dst_h píxeles. */
static double bp_caja_leidas(const bp_image_info *info, bp_mat ctm, int dst_w, int dst_h) {
    return (double)dst_w * ((double)info->img_w / fabs(ctm.a)) * (double)dst_h * ((double)info->img_h / fabs(ctm.d));
}

/* Desde cuántas compensa repartirlas en hilos: aquí cada una son unas sumas de enteros, y arrancarlos cuesta como leer
 * decenas de miles. */
#define BP_CAJA_MIN_HILOS (4.0 * 65536.0)

static bool bp_imagen_caja(const uint8_t *pixels, size_t pixels_len, size_t row_bytes, const bp_image_info *info,
                           bp_mat ctm, bp_mat inv, float alpha, bp_blend_mode bm, bp_surface *surf, int dx0, int dy0, int dx1,
                           int dy1, int hilos) {
    if (!BP_CTM_ALINEADA(ctm) || !(fabs(ctm.a) <= (double)info->img_w) || !(fabs(ctm.d) <= (double)info->img_h)) return false;
    if (!bp_caja_paso_vale(info->img_w, info->img_h, ctm) || !bp_imagen_caja_vale(info, pixels_len, row_bytes)) return false;
    const int dst_w = dx1 - dx0, dst_h = dy1 - dy0;
    if (dst_w <= 0 || dst_h <= 0) return true;
    bp_reparto rp;
    if (!bp_reparto_iniciar(&rp, info, ctm, dx0, dy0, dst_w)) {
        free(rp.cols);
        return false;
    }
    if (rp.bits <= 0) {
        free(rp.cols);
        return false;
    }
    int nt = hilos < 1 ? 1 : hilos > 32 ? 32 : hilos;
    if (bp_caja_leidas(info, ctm, dst_w, dst_h) < BP_CAJA_MIN_HILOS) nt = 1;
    if (nt > dst_h) nt = dst_h;
    const int64_t h = info->img_h;
    uint64_t *acc = (uint64_t *)calloc((size_t)nt * 8u * (size_t)dst_w, sizeof(uint64_t));
    int *dy = (int *)malloc((size_t)h * 3u * sizeof(int));
    uint32_t *peso = (uint32_t *)malloc((size_t)h * 2u * sizeof(uint32_t));
    if (!acc || !dy || !peso) {
        free(acc);
        free(dy);
        free(peso);
        free(rp.cols);
        return false;
    }
    for (int64_t r = 0; r < h; r++) dy[3 * r] = bp_reparto_filas(&rp, r, dst_h, dy + 3 * r + 1, peso + 2 * r);
    bp_caja_tarea ta[32];
    for (int t = 0; t < nt; t++)
        ta[t] = (bp_caja_tarea){pixels, row_bytes, info, &rp, surf, alpha, bm,
                                !info->is_default_decode && (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY),
                                dx0, dy0, dst_w, dst_h, (int)((int64_t)dst_h * t / nt), (int)((int64_t)dst_h * (t + 1) / nt),
                                0, 0, inv, dy, peso, acc + (size_t)t * 8u * (size_t)dst_w};
    /* Las filas de la imagen de cada tarea: de la primera a la última que toca alguna de sus filas de salida. */
    for (int t = 0; t < nt; t++) {
        int64_t r0 = h, r1 = 0;
        for (int64_t r = 0; r < h; r++)
            for (int k = 0; k < dy[3 * r]; k++)
                if (dy[3 * r + 1 + k] >= ta[t].y0 && dy[3 * r + 1 + k] < ta[t].y1) {
                    if (r < r0) r0 = r;
                    r1 = r + 1;
                }
        ta[t].r0 = r0;
        ta[t].r1 = r1 > r0 ? r1 : r0;
    }
    bp_tabla_lanzar(bp_caja_obrero, ta, sizeof(ta[0]), nt);
    free(acc);
    free(dy);
    free(peso);
    free(rp.cols);
    return true;
}

/* La caja exacta de una imagen con máscara (/SMask o /Mask plantilla) reducida y alineada, en dos pasadas por áreas como
 * bp_imagen_caja. Si la máscara va en la rejilla de la imagen o en una más gruesa (bp_smask_alpha, por muestra), cada
 * muestra pesa lo que cae en la celda por su alfa, como las que promedia bp_render_masked_worker: el color es el de las
 * que se ven y el alfa, su media. Si es más fina (bp_mask_fina), la imagen y la máscara se promedian cada una en su
 * rejilla y se encuentran en la celda: el color de la una y el alfa de la otra. Sumas en double. */
typedef struct bp_cajam_tarea {
    const uint8_t *raw;
    size_t raw_len, row_bytes;
    const bp_image_info *info;
    const bp_image_mask *mascara; /* la de la imagen: misma rejilla o más gruesa; o NULL */
    const bp_image_mask *fina;    /* la de otra medida, en la segunda pasada; o NULL */
    const bp_reparto *rp;
    const int *dy;
    const uint32_t *peso;
    int64_t r0, r1, filas;
    int dst_w, y0, y1, campos;    /* campos: 5 (r, g, b, alfa, peso) en la imagen, 2 (alfa, peso) en la máscara fina */
    double *fila, *celdas;        /* la fila de la imagen; las celdas de las filas de salida [y0, y1) */
    int64_t xa, xb;               /* las columnas de la imagen que usan las celdas */
    double *muestras;             /* bp_cajam_fila */
    float *rgba;
} bp_cajam_tarea;

/* Las muestras de la fila r de la imagen que usan las celdas, en t->muestras: {r, g, b, 1} por su alfa, o solo el alfa en la
 * máscara fina. Los productos de dos floats son exactos en double, y también por el peso (menos de 2^29): da lo mismo pesar
 * la muestra antes o después del alfa. */
static void bp_cajam_fila(const bp_cajam_tarea *t, int64_t r) {
    if (t->fina) {
        const bp_image_mask *m = t->fina;
        for (int64_t x = t->xa; x < t->xb; x++)
            t->muestras[x - t->xa] = (double)bp_smask_alpha(m, m->info.img_w, m->info.img_h, x, r);
        return;
    }
    const bp_mask_worker_args w = {.raw = t->raw, .raw_len = t->raw_len, .row_bytes = t->row_bytes, .info = t->info,
                                   .native_w = t->info->img_w, .native_h = t->info->img_h, .smask = t->mascara};
    bp_fila_rgba(&w, r, t->xa, t->xb, t->rgba);
    for (int64_t i = 0; i < t->xb - t->xa; i++) {
        const float *s = t->rgba + 4 * i;
        double *d = t->muestras + 4 * i;
        const double a = (double)s[3];
        d[0] = a * (double)s[0];
        d[1] = a * (double)s[1];
        d[2] = a * (double)s[2];
        d[3] = a;
    }
}

/* Suma a la celda d las n muestras desde p, de peso w cada una. */
static inline void bp_cajam_sumar(const bp_cajam_tarea *t, const double *p, int n, double w, double *d) {
    if (t->fina) {
        for (int i = 0; i < n; i++) {
            d[0] += w * p[i];
            d[1] += w;
        }
        return;
    }
    bp_v2d a, b, u, v;
    memcpy(&a, d, sizeof(a));
    memcpy(&b, d + 2, sizeof(b));
    for (int i = 0; i < n; i++, p += 4) {
        memcpy(&u, p, sizeof(u));
        memcpy(&v, p + 2, sizeof(v));
        a += u * w;
        b += v * w;
        BP_FILAS_FIJAR(a);
        BP_FILAS_FIJAR(b);
    }
    memcpy(d, &a, sizeof(a));
    memcpy(d + 2, &b, sizeof(b));
    d[4] += (double)n * w; /* enteros: exacto */
}

static void *bp_cajam_obrero(void *arg) {
    bp_cajam_tarea *t = (bp_cajam_tarea *)arg;
    const int k = t->campos;
    const size_t n = (size_t)t->dst_w * (size_t)k;
    const double uno = (double)(1u << t->rp->bits);
    const size_t por = t->fina ? 1u : 4u; /* doubles por muestra */
    for (int64_t r = t->r0; r < t->r1; r++) {
        const int nd = t->dy[3 * r], *dy = t->dy + 3 * r + 1;
        const uint32_t *peso = t->peso + 2 * r;
        bool mia = false;
        for (int q = 0; q < nd; q++) mia |= dy[q] >= t->y0 && dy[q] < t->y1;
        if (!mia) continue;
        memset(t->fila, 0, n * sizeof(double));
        bp_cajam_fila(t, r);
        for (int dx = 0; dx < t->dst_w; dx++) {
            const bp_reparto_col *c = &t->rp->cols[dx];
            double *d = t->fila + (size_t)dx * (size_t)k;
            if (c->e > c->s) bp_cajam_sumar(t, t->muestras + (size_t)(c->s - t->xa) * por, c->e - c->s, uno, d);
            if (c->izq >= 0) bp_cajam_sumar(t, t->muestras + (size_t)(c->izq - t->xa) * por, 1, (double)c->peso_izq, d);
            if (c->der >= 0) bp_cajam_sumar(t, t->muestras + (size_t)(c->der - t->xa) * por, 1, (double)c->peso_der, d);
        }
        for (int q = 0; q < nd; q++) {
            if (dy[q] < t->y0 || dy[q] >= t->y1) continue;
            double *o = t->celdas + (size_t)(dy[q] - t->y0) * n;
            const double p = (double)peso[q];
            for (size_t i = 0; i < n; i++) o[i] += p * t->fila[i];
        }
    }
    return NULL;
}

/* Una pasada de bp_cajam_obrero por las filas de una imagen (o máscara) de info, en nt tareas; celdas, de dst_h filas de
 * dst_w celdas de k campos, a cero. false sin memoria (y sin haber tocado celdas). */
static bool bp_cajam_pasada(const uint8_t *raw, size_t raw_len, size_t row_bytes, const bp_image_info *info,
                            const bp_image_mask *mascara, const bp_image_mask *fina, bp_mat ctm, int dx0, int dy0,
                            int dst_w, int dst_h, int k, int nt, double *celdas) {
    bp_reparto rp;
    if (!bp_reparto_iniciar(&rp, info, ctm, dx0, dy0, dst_w) || rp.bits <= 0) {
        free(rp.cols);
        return false;
    }
    const int64_t h = info->img_h;
    int *dy = (int *)malloc((size_t)h * 3u * sizeof(int));
    uint32_t *peso = (uint32_t *)malloc((size_t)h * 2u * sizeof(uint32_t));
    int64_t xa = info->img_w, xb = 0;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp.cols[dx];
        const int de[3] = {c->e > c->s ? c->s : -1, c->izq, c->der}, a[3] = {c->e, c->izq + 1, c->der + 1};
        for (int i = 0; i < 3; i++) {
            if (de[i] < 0) continue;
            if (de[i] < xa) xa = de[i];
            if (a[i] > xb) xb = a[i];
        }
    }
    if (xb < xa) xb = xa;
    const size_t m = (size_t)(xb - xa), sitio = (size_t)dst_w * (size_t)k + 6u * m; /* la fila, 4 m doubles y 4 m floats */
    double *filas = (double *)malloc((size_t)nt * sitio * sizeof(double));
    if (!dy || !peso || !filas) {
        free(dy);
        free(peso);
        free(filas);
        free(rp.cols);
        return false;
    }
    for (int64_t r = 0; r < h; r++) dy[3 * r] = bp_reparto_filas(&rp, r, dst_h, dy + 3 * r + 1, peso + 2 * r);
    bp_cajam_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        const int y0 = (int)((int64_t)dst_h * t / nt), y1 = (int)((int64_t)dst_h * (t + 1) / nt);
        int64_t r0 = h, r1 = 0;
        for (int64_t r = 0; r < h; r++)
            for (int q = 0; q < dy[3 * r]; q++)
                if (dy[3 * r + 1 + q] >= y0 && dy[3 * r + 1 + q] < y1) {
                    if (r < r0) r0 = r;
                    r1 = r + 1;
                }
        ta[t] = (bp_cajam_tarea){raw, raw_len, row_bytes, info, mascara, fina, &rp, dy, peso, r0, r1 > r0 ? r1 : r0, h,
                                 dst_w, y0, y1, k, filas + (size_t)t * sitio,
                                 celdas + (size_t)y0 * (size_t)dst_w * (size_t)k, xa, xb,
                                 filas + (size_t)t * sitio + (size_t)dst_w * (size_t)k,
                                 (float *)(void *)(filas + (size_t)t * sitio + (size_t)dst_w * (size_t)k + 4u * m)};
    }
    bp_tabla_lanzar(bp_cajam_obrero, ta, sizeof(ta[0]), nt);
    free(dy);
    free(peso);
    free(filas);
    free(rp.cols);
    return true;
}

/* bp_render_masked_worker con reducción, por áreas (bp_cajam_obrero), para una imagen de 8 bits alineada y reducida en
 * los dos ejes, como en bp_imagen_caja, con /SMask o /Mask plantilla (smask, y fina si no mide lo mismo que la imagen) y sin clave de
 * color ni tinta. false sin pintar nada si no se puede. */
static bool bp_imagen_caja_mascara(const bp_doc *doc, const uint8_t *pixels, size_t pixels_len, size_t row_bytes,
                                   const bp_image_info *info, const bp_image_mask *smask, bool fina, bp_mat ctm,
                                   bp_mat inv, float alpha, bp_blend_mode bm, bp_surface *surf, int dx0, int dy0, int dx1,
                                   int dy1, int hilos) {
    if (!smask || !smask->raw || !BP_CTM_ALINEADA(ctm) || !(fabs(ctm.a) <= (double)info->img_w) ||
        !(fabs(ctm.d) <= (double)info->img_h) || !bp_caja_paso_vale(info->img_w, info->img_h, ctm) ||
        !bp_imagen_caja_vale(info, pixels_len, row_bytes))
        return false;
    const int64_t mw = smask->info.img_w, mh = smask->info.img_h;
    if (fina && (!(fabs(ctm.a) <= (double)mw) || !(fabs(ctm.d) <= (double)mh) || !bp_caja_paso_vale(mw, mh, ctm))) return false;
    const int dst_w = dx1 - dx0, dst_h = dy1 - dy0;
    if (dst_w <= 0 || dst_h <= 0) return true;
    const size_t celdas = (size_t)dst_w * (size_t)dst_h;
    /* Con la imagen entera, no con lo que se pinta de ella: la elección no puede cambiar con el recorte ni con la ventana. */
    const double bytes = (fabs(ctm.a) + 2.0) * (fabs(ctm.d) + 2.0) * (5.0 + (fina ? 2.0 : 0.0)) * (double)sizeof(double);
    if (doc->mem_budget_bytes > 0 && bytes > (double)(doc->mem_budget_bytes / 8u)) return false;
    int nt = hilos < 1 ? 1 : hilos > 32 ? 32 : hilos;
    if (bp_caja_leidas(info, ctm, dst_w, dst_h) < 65536.0) nt = 1;
    if (nt > dst_h) nt = dst_h;
    double *im = (double *)calloc(celdas * 5u, sizeof(double)), *ma = fina ? (double *)calloc(celdas * 2u, sizeof(double)) : NULL;
    if (!im || (fina && !ma) ||
        !bp_cajam_pasada(pixels, pixels_len, row_bytes, info, fina ? NULL : smask, NULL, ctm, dx0, dy0, dst_w, dst_h, 5, nt, im) ||
        (fina && !bp_cajam_pasada(NULL, 0, 0, &smask->info, NULL, smask, ctm, dx0, dy0, dst_w, dst_h, 2, nt, ma))) {
        free(im);
        free(ma);
        return false;
    }
    for (int dy = 0; dy < dst_h; dy++) {
        const double py = (double)(dy0 + dy) + 0.5;
        for (int dx = 0; dx < dst_w; dx++) {
            double u, v;
            bp_mat_apply(inv, (double)(dx0 + dx) + 0.5, py, &u, &v);
            if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;
            const double *c = im + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 5u;
            if (!(c[3] > 0.0) || !(c[4] > 0.0)) continue;
            float a = (float)(c[3] / c[4]);
            if (fina) {
                const double *m = ma + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 2u;
                a *= m[1] > 0.0 ? (float)(m[0] / m[1]) : 0.0f;
            }
            const float sa = a * alpha;
            if (sa > 0.0f)
                bp_composite_pixel(surf, (dy0 + dy) * surf->w + dx0 + dx, (float)(c[0] / c[3]), (float)(c[1] / c[3]),
                                   (float)(c[2] / c[3]), sa, bm);
        }
    }
    free(im);
    free(ma);
    return true;
}

int bp_render_image_xobject(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                            bp_mat ctm, float alpha, bp_blend_mode bm,
                            bp_surface *surf, int num_threads) {
    return bp_render_image_xobject_fill(doc, arena, img_stm, ctm, alpha, bm, surf, num_threads, NULL, NULL, NULL);
}

/* El /ColorTransform del filtro DCTDecode de la imagen, el último (ISO 32000-1, tabla 13): 0, 1, o -1 si no lo da. */
static int bp_color_transform(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    const bp_val *dp = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!dp) dp = bp_dict_get_resolved(doc, arena, dict, "DP");
    const bp_val *f = bp_dict_get_resolved(doc, arena, dict, "Filter");
    if (dp && dp->type == BP_VAL_ARRAY) {
        const int i = f && f->type == BP_VAL_ARRAY ? f->u.arr.len - 1 : 0;
        dp = i >= 0 && i < dp->u.arr.len ? bp_resolve(doc, arena, dp->u.arr.items[i]) : NULL;
    }
    if (!dp || dp->type != BP_VAL_DICT) return -1;
    const int64_t v = bp_val_int(bp_dict_get_resolved(doc, arena, dp, "ColorTransform"), -1);
    return v == 0 || v == 1 ? (int)v : -1;
}

/* bp_render_image_xobject_fill con el diccionario ya leído en info. */
static int bp_pintar_imagen(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_image_info info,
                            bp_mat ctm, float alpha, bp_blend_mode bm,
                            bp_surface *surf, int num_threads, bp_mascara_imagen *mascara, const int *caja) {
    /* Máscaras de la imagen (8.9.6): /SMask (luminancia = alfa), /Mask flujo (plantilla: alfa = 1 - muestra) o
     * /Mask matriz (clave de color). La opacidad embebida de un JPX tiene prioridad sobre /Mask y /SMask
     * (ISO 32000-2, tabla 87 y 11.6.4.3). /SMaskInData 0 deja vigentes las máscaras externas. */
    const bp_val *dict = img_stm->u.stream.dict;
    const bool en_datos = info.is_jpx && !info.is_mask &&
                          bp_val_int(bp_dict_get_resolved(doc, arena, dict, "SMaskInData"), 0) > 0;
    const bool externas = !info.is_mask && !en_datos;
    bp_val *smask_val = externas ? bp_dict_get_resolved(doc, arena, dict, "SMask") : NULL;
    bool mask_is_stencil = false;
    bool has_smask = (smask_val && smask_val->type == BP_VAL_STREAM);
    double colorkey_vals[2 * BP_CS_ESPECIAL_MAX];
    int colorkey_n = 0;
    if (!has_smask && externas) {
        bp_val *mask_val = bp_dict_get_resolved(doc, arena, dict, "Mask");
        if (mask_val && mask_val->type == BP_VAL_STREAM) {
            smask_val = mask_val;
            mask_is_stencil = true;
            has_smask = true;
        } else if (mask_val && mask_val->type == BP_VAL_ARRAY) {
            int len = (int)mask_val->u.arr.len;
            bool ok = (len >= 2 && len <= 2 * BP_CS_ESPECIAL_MAX && (len & 1) == 0);
            for (int i = 0; ok && i < len; i++) {
                bp_val *v = bp_resolve(doc, arena, mask_val->u.arr.items[i]);
                if (!v || (v->type != BP_VAL_INT && v->type != BP_VAL_REAL)) ok = false;
                else colorkey_vals[i] = bp_val_num(v, 0.0);
            }
            if (ok) colorkey_n = len / 2;
        }
    }
    bool has_colorkey = (colorkey_n > 0);

    /* Compute destination bounding box on surf from unit square [0..1]^2 */
    double xs[4], ys[4];
    bp_mat_apply(ctm, 0.0, 0.0, &xs[0], &ys[0]);
    bp_mat_apply(ctm, 1.0, 0.0, &xs[1], &ys[1]);
    bp_mat_apply(ctm, 0.0, 1.0, &xs[2], &ys[2]);
    bp_mat_apply(ctm, 1.0, 1.0, &xs[3], &ys[3]);

    double minx = xs[0], maxx = xs[0], miny = ys[0], maxy = ys[0];
    for (int i = 1; i < 4; i++) {
        if (xs[i] < minx) minx = xs[i];
        if (xs[i] > maxx) maxx = xs[i];
        if (ys[i] < miny) miny = ys[i];
        if (ys[i] > maxy) maxy = ys[i];
    }

    int dx0 = bp_ent(floor(minx));
    int dy0 = bp_ent(floor(miny));
    int dx1 = bp_ent(ceil(maxx));
    int dy1 = bp_ent(ceil(maxy));
    if (dx0 < 0) dx0 = 0;
    if (dy0 < 0) dy0 = 0;
    if (dx1 > surf->w) dx1 = surf->w;
    if (dy1 > surf->h) dy1 = surf->h;
    if (caja) {
        if (dx0 < caja[0]) dx0 = caja[0];
        if (dy0 < caja[1]) dy0 = caja[1];
        if (dx1 > caja[2]) dx1 = caja[2];
        if (dy1 > caja[3]) dy1 = caja[3];
    }
    if (dx0 >= dx1 || dy0 >= dy1) return 0;

    /* Overflow-safe 64-bit byte count check */
    uint64_t total_px = 0;
    uint64_t total_bytes = 0;
    if ((uint64_t)info.img_w <= UINT64_MAX / (uint64_t)info.img_h) {
        total_px = (uint64_t)info.img_w * (uint64_t)info.img_h;
        if (total_px <= UINT64_MAX / (uint64_t)info.comps) {
            total_bytes = total_px * (uint64_t)info.comps;
        } else {
            total_bytes = UINT64_MAX;
        }
    } else {
        total_bytes = UINT64_MAX;
    }

    /* CRITICAL STREAMING GIANT-IMAGE FAST PATH */
    bool pred_ok = (info.predictor <= 1) ||
                   ((info.predictor == 2 || info.predictor >= 10) &&
                    info.pred_cols == info.img_w &&
                    info.pred_colors == info.comps &&
                    info.pred_bpc == 8);

    if ((info.is_flate || info.is_raw) && info.bpc == 8 && !img_stm->u.stream.en_memoria &&
        !has_smask && !has_colorkey &&
        !info.is_mask && !info.transformacion && info.cs_type != BP_CS_LAB && pred_ok &&
        total_bytes > 16ULL * 1024ULL * 1024ULL) {
        return bp_render_giant_streaming(doc, img_stm, &info, ctm, alpha, bm,
                                         surf, dx0, dy0, dx1, dy1, num_threads);
    }

    /* Normal-sized image path requires float surface */
    if (!surf->rgba) return -2;
    bp_mat inv_ctm;
    if (!bp_mat_invert(ctm, &inv_ctm)) return 0;
    double vista[4]; /* de la imagen */
    bp_caja_vista(inv_ctm, dx0, dy0, dx1, dy1, vista);

    size_t decoded_len = 0;
    uint8_t *decoded = bp_decode_stream(doc, arena, img_stm, &decoded_len);
    if (!decoded) return -1;

    uint8_t *pixels = decoded;
    size_t pixels_len = decoded_len;
    bool free_stbi = false;

    if (info.is_dct) {
        int jw = 0, jh = 0, jch = 0;
        int jpeg_comps = info.comps; /* los del /ColorSpace del diccionario */
        /* Un JPEG de cuatro componentes da sus valores tal cual (YCCK pasado a CMYK según el APP14 de Adobe) y se
         * pinta como cualquier imagen CMYK, con su /Decode: en PDF el decodificador no invierte por su cuenta el
         * CMYK de Adobe; si hay que invertir, lo dice el /Decode (8.9.5.2). */
        /* En Indexed, Lab, Separation o DeviceN las muestras del JPEG son las de su espacio, y no gris o RGB; y la clave
         * de color de una imagen gris es de una componente. */
        bool propias = info.cs_type == BP_CS_INDEXED || info.cs_type == BP_CS_LAB || info.transformacion ||
                       (has_colorkey && jpeg_comps == 1);
        if (propias) {
            propias = stbi_info_from_memory(decoded, (int)decoded_len, &jw, &jh, &jch) && jch == jpeg_comps;
        }
        stbi__color_transform_pdf = bp_color_transform(doc, arena, dict);
        stbi_uc *jpeg_px = stbi_load_from_memory(decoded, (int)decoded_len, &jw, &jh, &jch,
                                                 jpeg_comps == 4 ? 4 : propias ? jpeg_comps : 3);
        stbi__color_transform_pdf = -1;
        free(decoded);
        if (!jpeg_px || jw <= 0 || jh <= 0) {
            if (jpeg_px) stbi_image_free(jpeg_px);
            return -1;
        }
        size_t npx = (size_t)jw * (size_t)jh;
        info.img_w = jw;
        info.img_h = jh;
        info.bpc = 8;
        pixels = jpeg_px;
        free_stbi = true;
        if (propias || (jpeg_comps == 4 && jch == 4)) {
            pixels_len = npx * (size_t)jpeg_comps;
        } else {
            info.transformacion = NULL; /* es para otras componentes */
            if (jpeg_comps == 4) {
                /* El /ColorSpace dice cuatro y el JPEG trae menos: su RGB (sin el alfa de stbi). */
                for (size_t i = 0; i < npx; i++) memmove(jpeg_px + 3 * i, jpeg_px + 4 * i, 3);
            }
            bool jdec = !info.is_default_decode && (jpeg_comps == 1 || jpeg_comps == 3);
            double jdmin[3], jdmax[3];
            for (int c = 0; c < 3; c++) {
                /* /Decode en DCTDecode (8.9.5.2): se aplica a las muestras del JPEG; uno gris vale para R, G y B. */
                jdmin[c] = jdec ? info.dmin[jpeg_comps == 1 ? 0 : c] : 0.0;
                jdmax[c] = jdec ? info.dmax[jpeg_comps == 1 ? 0 : c] : 1.0;
            }
            info.comps = 3;
            info.cs_type = BP_CS_RGB;
            for (int c = 0; c < 3; c++) { info.dmin[c] = jdmin[c]; info.dmax[c] = jdmax[c]; }
            info.is_default_decode = !jdec;
            pixels_len = npx * 3u;
        }
    }

    uint8_t *alfa = NULL; /* la opacidad que trae el propio JPX */
    if (info.is_jpx) {
        /* Con dos muestras por píxel basta; con máscaras, que van por muestras de la imagen, se dejan todas. */
        const double pw = 2.0 / hypot(inv_ctm.a, inv_ctm.c), ph = 2.0 / hypot(inv_ctm.b, inv_ctm.d);
        const bool entera = has_smask || has_colorkey || info.transformacion;
        const uint32_t min_w = !entera && pw < (double)BP_IMG_MAX_LADO ? (uint32_t)pw + 1u : UINT32_MAX;
        const uint32_t min_h = !entera && ph < (double)BP_IMG_MAX_LADO ? (uint32_t)ph + 1u : UINT32_MAX;
        pixels = bp_jpx(doc, arena, dict, decoded, decoded_len, &info, min_w, min_h, vista, num_threads,
                        en_datos ? &alfa : NULL);
        free(decoded);
        if (!pixels) return -1;
        pixels_len = (size_t)info.img_w * (size_t)info.img_h * (size_t)info.comps;
    }

    size_t row_bytes = ((size_t)info.img_w * (size_t)info.comps * (size_t)info.bpc + 7u) / 8u;
    double step_x = hypot(inv_ctm.a, inv_ctm.c) * (double)info.img_w;
    double step_y = hypot(inv_ctm.b, inv_ctm.d) * (double)info.img_h;

    if (info.transformacion) {
        info.tinta = bp_func_compile(doc, arena, info.transformacion);
        if (!info.tinta) {
            free(pixels);
            return -1;
        }
    }

    if (has_colorkey && colorkey_n != info.comps) has_colorkey = false;
    if (has_colorkey && info.jpx_bits > 0 && info.jpx_bits != 8 && info.cs_type != BP_CS_INDEXED) {
        /* 8.9.6.4: los rangos van en las muestras del JPX, y aquí ya están a 8 bits. */
        const double tope = ldexp(1.0, info.jpx_bits) - 1.0;
        for (int i = 0; i < 2 * colorkey_n; i++) colorkey_vals[i] = floor(colorkey_vals[i] / tope * 255.0 + 0.5);
    }
    bp_image_mask smask;
    memset(&smask, 0, sizeof(smask));
    bool smask_on = has_smask && bp_load_image_mask(doc, arena, smask_val, mask_is_stencil, vista, &smask);
    if (alfa) {
        smask = (bp_image_mask){.raw = alfa, .raw_len = (size_t)info.img_w * (size_t)info.img_h, .row_bytes = (size_t)info.img_w,
                                .info = {.img_w = info.img_w, .img_h = info.img_h, .bpc = 8, .comps = 1,
                                         .cs_type = BP_CS_GRAY, .dmax = {1.0}}};
        smask_on = true;
    }
    if (mascara) {
        if (smask_on && (alfa || !mask_is_stencil)) *mascara = BP_IM_ALFA;
        else if (smask_on || has_colorkey) *mascara = BP_IM_FORMA;
    }
    const bp_val *matte = smask_on && !alfa && !mask_is_stencil
        ? bp_dict_get_resolved(doc, arena, smask_val->u.stream.dict, "Matte") : NULL;
    if (matte && matte->type == BP_VAL_ARRAY && matte->u.arr.len >= 1 && matte->u.arr.len <= BP_CS_ESPECIAL_MAX) {
        double m[BP_CS_ESPECIAL_MAX];
        for (int i = 0; i < matte->u.arr.len; i++) m[i] = bp_val_num(bp_resolve(doc, arena, matte->u.arr.items[i]), 0.0);
        bp_quitar_matte(&info, &pixels, &pixels_len, &smask, m, matte->u.arr.len);
        row_bytes = ((size_t)info.img_w * (size_t)info.comps * (size_t)info.bpc + 7u) / 8u;
    }
    /* La ruta con máscara trata cada muestra en su espacio de origen antes
     * de interpolar. También sirve para las tintas sin máscara. */
    if (smask_on || has_colorkey || info.tinta) {
        /* Con máscara: bp_render_masked_worker (de kret), por filas y en hilos como abajo. */
        int mh = dy1 - dy0, mw = dx1 - dx0;
        const double lecturas = bp_imagen_lecturas(mw, mh, step_x, step_y);
        int mt = bp_imagen_hilos(num_threads, mh, lecturas);
        bp_lut_muestras(&info, info.tinta, bp_imagen_conversiones(doc, &info, mw, mh, step_x, step_y, lecturas));
        pthread_t mtid[32];
        bool mok[32] = {0};
        bp_mask_worker_args margs[32];
        const bool fina = smask_on && (smask.info.img_w != info.img_w || smask.info.img_h != info.img_h);
        if ((step_x > 1.5 || step_y > 1.5) && smask_on && !has_colorkey && !info.tinta &&
            bp_imagen_caja_mascara(doc, pixels, pixels_len, row_bytes, &info, &smask, fina, ctm, inv_ctm, alpha, bm, surf,
                                   dx0, dy0, dx1, dy1, num_threads)) {
            bp_free_image_mask(&smask);
            bp_func_free(info.tinta);
            if (free_stbi) stbi_image_free(pixels);
            else free(pixels);
            return 0;
        }
        const bp_mask_worker_args comun = {
            .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .info = &info,
            .native_w = info.img_w, .native_h = info.img_h,
            .smask = smask_on && !fina ? &smask : NULL, .fina = fina ? &smask : NULL,
            .colorkey = has_colorkey ? colorkey_vals : NULL,
            .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm, .surf = surf, .dx0 = dx0, .dx1 = dx1,
            .step_x = step_x, .step_y = step_y
        };
        const bool con_tabla = bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh) > 0;
        const bool filas = bp_imagen_filas(&comun, con_tabla ? BP_BUCLE_TABLA : BP_BUCLE_MASCARA, dy0, dy1, mt);
        /* La tabla de muestras ya enmascaradas, como en bp_render_normal_worker. */
        size_t tabla_bytes = filas ? 0 : bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh);
        float *tabla = tabla_bytes ? (float *)malloc(tabla_bytes) : NULL;
        if (tabla) {
            int ty0[32], ty1[32];
            int nt = bp_tabla_tareas(info.img_h, (int64_t)info.img_w * info.img_h, mt, ty0, ty1);
            for (int t = 0; t < nt; t++) {
                margs[t] = comun;
                margs[t].tabla = tabla;
                margs[t].y_start = ty0[t];
                margs[t].y_end = ty1[t];
            }
            bp_tabla_lanzar(bp_mask_tabla_worker, margs, sizeof(margs[0]), nt);
        }
        int per = mh / mt, rem2 = mh % mt, y = dy0;
        for (int t = 0; !filas && t < mt; t++) {
            int span = per + (t < rem2 ? 1 : 0);
            margs[t] = comun;
            margs[t].tabla = tabla;
            margs[t].y_start = y;
            margs[t].y_end = y + span;
            y += span;
            if (t > 0) {
                if (bp_pthread_create_small(&mtid[t], bp_render_masked_worker, &margs[t]) == 0) mok[t] = true;
                else bp_render_masked_worker(&margs[t]);
            }
        }
        if (!filas) bp_render_masked_worker(&margs[0]);
        for (int t = 1; t < mt; t++)
            if (mok[t]) pthread_join(mtid[t], NULL);
        free(tabla);
        bp_free_image_mask(&smask);
        bp_func_free(info.tinta);
        if (free_stbi) stbi_image_free(pixels);
        else free(pixels);
        return 0;
    }

    int dst_h = dy1 - dy0;
    int dst_w = dx1 - dx0;
    const double lecturas = bp_imagen_lecturas(dst_w, dst_h, step_x, step_y);
    int nthreads = bp_imagen_hilos(num_threads, dst_h, lecturas);
    if ((step_x > 1.5 || step_y > 1.5) &&
        bp_imagen_caja(pixels, pixels_len, row_bytes, &info, ctm, inv_ctm, alpha, bm, surf, dx0, dy0, dx1, dy1, num_threads)) {
        if (free_stbi) stbi_image_free(pixels);
        else free(pixels);
        return 0;
    }
    bp_lut_muestras(&info, NULL, bp_imagen_conversiones(doc, &info, dst_w, dst_h, step_x, step_y, lecturas));

    const bp_mask_worker_args filas = {.raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .info = &info,
                                       .native_w = info.img_w, .native_h = info.img_h, .inv_ctm = inv_ctm, .alpha = alpha,
                                       .bm = bm, .surf = surf, .dx0 = dx0, .dx1 = dx1, .step_x = step_x, .step_y = step_y};
    if (bp_imagen_filas(&filas, BP_BUCLE_NORMAL, dy0, dy1, nthreads)) {
        if (free_stbi) stbi_image_free(pixels);
        else free(pixels);
        return 0;
    }

    /* Sin la media de la reducción (pasos de hasta 1,5 muestras por píxel), cada muestra se lee para varios
     * píxeles (cuatro veces cada una en el bilineal): si la imagen no es mucho mayor que lo que se pinta, se
     * decodifica una sola vez en una tabla, repartida por filas. */
    size_t tabla_bytes = bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)dst_w * (uint64_t)dst_h);
    float *tabla = tabla_bytes ? (float *)malloc(tabla_bytes) : NULL;
    if (tabla) {
        int ty0[32], ty1[32];
        int nt = bp_tabla_tareas(info.img_h, (int64_t)info.img_w * info.img_h, nthreads, ty0, ty1);
        bp_norm_worker_args ta[32];
        for (int t = 0; t < nt; t++) {
            ta[t] = (bp_norm_worker_args){
                .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla, .info = &info,
                .y_start = ty0[t], .y_end = ty1[t]
            };
        }
        bp_tabla_lanzar(bp_norm_tabla_worker, ta, sizeof(ta[0]), nt);
    }

    if (nthreads <= 1) {
        bp_norm_worker_args args = {
            .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla,
            .info = &info, .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm,
            .surf = surf, .dx0 = dx0, .dx1 = dx1, .y_start = dy0, .y_end = dy1,
            .step_x = step_x, .step_y = step_y
        };
        bp_render_normal_worker(&args);
    } else {
        pthread_t tids[32];
        bool tok[32] = {0};
        bp_norm_worker_args wargs[32];
        int rows_per = dst_h / nthreads;
        int rem = dst_h % nthreads;
        int cur_y = dy0;
        for (int t = 0; t < nthreads; t++) {
            int span = rows_per + (t < rem ? 1 : 0);
            wargs[t] = (bp_norm_worker_args){
                .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla,
                .info = &info, .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm,
                .surf = surf, .dx0 = dx0, .dx1 = dx1,
                .y_start = cur_y, .y_end = cur_y + span,
                .step_x = step_x, .step_y = step_y
            };
            cur_y += span;
            if (t > 0) {
                if (bp_pthread_create_small(&tids[t], bp_render_normal_worker, &wargs[t]) == 0) {
                    tok[t] = true;
                } else {
                    bp_render_normal_worker(&wargs[t]);
                }
            }
        }
        bp_render_normal_worker(&wargs[0]);
        for (int t = 1; t < nthreads; t++) {
            if (tok[t]) pthread_join(tids[t], NULL);
        }
    }

    free(tabla);
    if (free_stbi) stbi_image_free(pixels);
    else free(pixels);

    return 0;
}

/* Como bp_render_image_xobject. Una ImageMask (stencil) pinta con fill_rgb (ISO 32000-1, 8.9.6.2).
 * mascara indica qué máscara de la propia imagen se aplicó, incluida la del JPX. Con caja [x0, y0, x1, y1), solo se
 * pinta dentro; NULL, en toda la superficie. */
int bp_render_image_xobject_fill(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                                 bp_mat ctm, float alpha, bp_blend_mode bm,
                                 bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                 const int *caja) {
    if (mascara) *mascara = BP_IM_SIN_MASCARA;
    if (!doc || !img_stm || !surf || (!surf->rgba && !surf->rgba8_direct) || surf->w <= 0 || surf->h <= 0) return -1;
    if (alpha <= 0.0f) return 0;

    bp_image_info info;
    if (!bp_parse_image_info(doc, arena, img_stm, &info)) return -1;
    if (info.sin_tinta) return 0;
    if (info.is_mask && fill_rgb) {
        for (int c = 0; c < 3; c++) info.mask_rgb[c] = bp_clampf(fill_rgb[c], 0.0f, 1.0f);
    }
    /* Hacer las tablas cuesta como unas tres mil muestras. */
    kripta_cal_tabla *tabla = info.cal.hay && info.img_w * info.img_h > 4096 ? kripta_cal_tabla_nueva(&info.cal) : NULL;
    info.cal_tabla = tabla;
    const int r = bp_pintar_imagen(doc, arena, img_stm, info, ctm, alpha, bm, surf, num_threads, mascara, caja);
    free(tabla);
    return r;
}
