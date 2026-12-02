/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kernel/boot/b8g-fb.h - Freestanding Linear Framebuffer VT100 + Kitty Renderer.
 *
 * Pure freestanding C11 (0 libc, 0 OS headers). Renders 5x7 ASCII/UTF-8 text,
 * VT100 CSI sequences (clear, home, ANSI & 24-bit truecolor SGR), top 8px
 * boot status bar, and Kitty Graphics APC (`\x1b_Gf=32,s=<w>,v=<h>;<b64>\x1b\\`)
 * directly onto a 32-bit linear framebuffer.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define B8G_BOOTSTRAP_WANT_FB 1
#include "../../bootstrap-c/include/b8g-bootstrap.h"

enum {
  B8G_FB_ESC_NORMAL    = 0u,
  B8G_FB_ESC_GOT_ESC   = 1u,
  B8G_FB_ESC_CSI       = 2u,
  B8G_FB_ESC_APC_START = 3u,
  B8G_FB_ESC_KITTY_HDR = 4u,
  B8G_FB_ESC_KITTY_DAT = 5u,
  B8G_FB_ESC_KITTY_ST  = 6u,
  B8G_FB_ESC_APC_SKIP  = 7u,
  B8G_FB_ESC_APC_ST    = 8u
};

typedef struct {
  volatile uint32_t *base;
  uint32_t width;
  uint32_t height;
  uint32_t stride;
  uint32_t pixel_format;
  uint32_t scale;
  uint32_t cols;
  uint32_t rows;
  uint32_t cx;
  uint32_t cy;
  uint32_t fg_rgb;
  uint32_t bg_rgb;
  /* VT100 CSI + Kitty Graphics APC parser state */
  uint8_t esc_state;
  uint8_t csi_count;
  uint8_t csi_has_digit;
  uint8_t kitty_key;
  uint32_t csi_params[8];
  uint32_t kitty_f;
  uint32_t kitty_w;
  uint32_t kitty_h;
  uint32_t kitty_val;
  uint32_t kitty_px_idx;
  uint32_t kitty_b64_len;
  uint8_t kitty_rgba[4];
  uint8_t kitty_rgba_len;
  char kitty_b64_buf[256];
} b8g_fb_t;

static inline uint32_t b8g_fb_pack_rgb(const b8g_fb_t *fb, uint32_t rgb) {
  if (fb->pixel_format == 0u) {
    return ((rgb & 0x000000FFu) << 16) | (rgb & 0x0000FF00u) | ((rgb >> 16) & 0x000000FFu);
  }
  return rgb & 0x00FFFFFFu;
}

static inline uint32_t b8g_fb_unpack_rgb(const b8g_fb_t *fb, uint32_t px) {
  if (fb->pixel_format == 0u) {
    return ((px & 0x000000FFu) << 16) | (px & 0x0000FF00u) | ((px >> 16) & 0x000000FFu);
  }
  return px & 0x00FFFFFFu;
}

static inline void b8g_fb_fill_rect(b8g_fb_t *fb, uint32_t x0, uint32_t y0,
                                    uint32_t w, uint32_t h, uint32_t rgb) {
  if (!fb || !fb->base || x0 >= fb->width || y0 >= fb->height) return;
  uint32_t x1 = (x0 + w > fb->width) ? fb->width : (x0 + w);
  uint32_t y1 = (y0 + h > fb->height) ? fb->height : (y0 + h);
  uint32_t px = b8g_fb_pack_rgb(fb, rgb);
  for (uint32_t y = y0; y < y1; ++y) {
    volatile uint32_t *row = fb->base + (size_t)y * (size_t)fb->stride;
    for (uint32_t x = x0; x < x1; ++x) row[x] = px;
  }
}

static inline void b8g_fb_clear_region(b8g_fb_t *fb, uint32_t y_start) {
  if (!fb || !fb->base || y_start >= fb->height) return;
  b8g_fb_fill_rect(fb, 0u, y_start, fb->width, fb->height - y_start, fb->bg_rgb);
}

static inline void b8g_fb_clear(b8g_fb_t *fb) {
  if (!fb || !fb->base) return;
  b8g_fb_clear_region(fb, 0u);
  fb->cx = 0u;
  fb->cy = 0u;
}

static inline void b8g_fb_status_bar(b8g_fb_t *fb, bool passed) {
  if (!fb || !fb->base || fb->width == 0u || fb->height == 0u) return;
  uint32_t h = (fb->height < B8G_FB_BAR_HEIGHT) ? fb->height : B8G_FB_BAR_HEIGHT;
  uint32_t rgb = passed ? 0x002ECC71u : 0x00E74C3Cu;
  b8g_fb_fill_rect(fb, 0u, 0u, fb->width, h, rgb);
}

static inline void b8g_fb_init(b8g_fb_t *fb, volatile uint32_t *base,
                               uint32_t w, uint32_t h, uint32_t stride,
                               uint32_t pixel_format) {
  if (!fb) return;
  fb->base = base;
  fb->width = w;
  fb->height = h;
  fb->stride = (stride >= w) ? stride : w;
  fb->pixel_format = pixel_format;
  fb->scale = (w >= 800u) ? 2u : 1u;
  fb->bg_rgb = B8G_FB_DEFAULT_BG;
  fb->fg_rgb = B8G_FB_DEFAULT_FG;

  uint32_t cell_w = 6u * fb->scale;
  uint32_t cell_h = 9u * fb->scale;
  uint32_t usable_w = (w > B8G_FB_X_OFF) ? (w - B8G_FB_X_OFF) : w;
  uint32_t usable_h = (h > B8G_FB_Y_OFF) ? (h - B8G_FB_Y_OFF) : 0u;
  fb->cols = (usable_w >= cell_w) ? (usable_w / cell_w) : 1u;
  fb->rows = (usable_h >= cell_h) ? (usable_h / cell_h) : 1u;
  fb->cx = 0u;
  fb->cy = 0u;

  fb->esc_state = B8G_FB_ESC_NORMAL;
  fb->csi_count = 0u;
  fb->csi_has_digit = 0u;
  fb->kitty_key = 0u;
  for (size_t i = 0; i < 8u; ++i) fb->csi_params[i] = 0u;
  fb->kitty_f = 32u;
  fb->kitty_w = 0u;
  fb->kitty_h = 0u;
  fb->kitty_val = 0u;
  fb->kitty_px_idx = 0u;
  fb->kitty_b64_len = 0u;
  fb->kitty_rgba_len = 0u;

  b8g_fb_clear(fb);
}

static inline void b8g_fb_scroll(b8g_fb_t *fb) {
  if (!fb || !fb->base || fb->rows == 0u) return;
  uint32_t cell_h = 9u * fb->scale;
  uint32_t top_y = B8G_FB_Y_OFF;
  uint32_t bot_y = top_y + fb->rows * cell_h;
  if (bot_y > fb->height) bot_y = fb->height;
  if (top_y + cell_h < bot_y) {
    uint32_t copy_rows = bot_y - (top_y + cell_h);
    for (uint32_t y = 0u; y < copy_rows; ++y) {
      volatile uint32_t *dst = fb->base + (size_t)(top_y + y) * (size_t)fb->stride;
      volatile uint32_t *src = fb->base + (size_t)(top_y + cell_h + y) * (size_t)fb->stride;
      for (uint32_t x = 0u; x < fb->width; ++x) dst[x] = src[x];
    }
  }
  uint32_t clr_y = (bot_y > cell_h) ? (bot_y - cell_h) : top_y;
  b8g_fb_fill_rect(fb, 0u, clr_y, fb->width, fb->height - clr_y, fb->bg_rgb);
  fb->cy = fb->rows - 1u;
}

static inline void b8g_fb_draw_glyph(b8g_fb_t *fb, uint8_t ascii_ch) {
  if (!fb || !fb->base) return;
  if (ascii_ch < 32u || ascii_ch > 126u) ascii_ch = 32u;
  const uint8_t *glyph = kB8gFont5x7[ascii_ch - 32u];
  uint32_t s = fb->scale;
  uint32_t cell_w = 6u * s;
  uint32_t cell_h = 9u * s;
  uint32_t x0 = B8G_FB_X_OFF + fb->cx * cell_w;
  uint32_t y0 = B8G_FB_Y_OFF + fb->cy * cell_h;
  uint32_t fg_px = b8g_fb_pack_rgb(fb, fb->fg_rgb);
  uint32_t bg_px = b8g_fb_pack_rgb(fb, fb->bg_rgb);

  /* Clear cell background */
  for (uint32_t dy = 0u; dy < cell_h && (y0 + dy) < fb->height; ++dy) {
    volatile uint32_t *row = fb->base + (size_t)(y0 + dy) * (size_t)fb->stride;
    for (uint32_t dx = 0u; dx < cell_w && (x0 + dx) < fb->width; ++dx) {
      row[x0 + dx] = bg_px;
    }
  }

  /* Paint 5x7 foreground pixels scaled by fb->scale */
  for (uint32_t r = 0u; r < 7u; ++r) {
    uint8_t mask = glyph[r];
    if (mask == 0u) continue;
    for (uint32_t c = 0u; c < 5u; ++c) {
      if ((mask & (uint8_t)(1u << (4u - c))) == 0u) continue;
      uint32_t px0 = x0 + c * s;
      uint32_t py0 = y0 + r * s;
      for (uint32_t sy = 0u; sy < s && (py0 + sy) < fb->height; ++sy) {
        volatile uint32_t *row = fb->base + (size_t)(py0 + sy) * (size_t)fb->stride;
        for (uint32_t sx = 0u; sx < s && (px0 + sx) < fb->width; ++sx) {
          row[px0 + sx] = fg_px;
        }
      }
    }
  }
}

static inline void b8g_fb_putc_plain(b8g_fb_t *fb, uint8_t ch) {
  if (ch == '\r') {
    fb->cx = 0u;
    return;
  }
  if (ch == '\n') {
    fb->cx = 0u;
    fb->cy += 1u;
    if (fb->cy >= fb->rows) b8g_fb_scroll(fb);
    return;
  }
  if (ch == '\t') {
    uint32_t next = (fb->cx + 4u) & ~3u;
    while (fb->cx < next && fb->cx < fb->cols) {
      b8g_fb_draw_glyph(fb, ' ');
      fb->cx += 1u;
    }
    return;
  }
  if (ch == '\b') {
    if (fb->cx > 0u) fb->cx -= 1u;
    return;
  }
  if (fb->cx >= fb->cols) {
    fb->cx = 0u;
    fb->cy += 1u;
    if (fb->cy >= fb->rows) b8g_fb_scroll(fb);
  }
  b8g_fb_draw_glyph(fb, ch);
  fb->cx += 1u;
}

static inline void b8g_fb_draw_cursor(b8g_fb_t *fb, bool visible) {
  if (!fb || !fb->base || fb->cx >= fb->cols || fb->cy >= fb->rows) return;
  uint32_t s = fb->scale;
  uint32_t x0 = B8G_FB_X_OFF + fb->cx * (6u * s);
  uint32_t y0 = B8G_FB_Y_OFF + fb->cy * (9u * s);
  b8g_fb_fill_rect(fb, x0, y0, 5u * s, 7u * s, visible ? fb->fg_rgb : fb->bg_rgb);
}

static inline uint32_t b8g_fb_ansi_color(uint32_t idx, bool bright) {
  return kB8gAnsi16[(idx & 7u) + (bright ? 8u : 0u)];
}

static inline void b8g_fb_csi_dispatch(b8g_fb_t *fb, uint8_t final_ch) {
  uint8_t n = fb->csi_count;
  if (fb->csi_has_digit && n < 8u) n += 1u;

  if (final_ch == 'J') {
    uint32_t mode = (n > 0u) ? fb->csi_params[0] : 0u;
    if (mode == 2u || mode == 3u) {
      b8g_fb_clear_region(fb, B8G_FB_Y_OFF);
    }
    return;
  }
  if (final_ch == 'H' || final_ch == 'f') {
    uint32_t r = (n >= 1u && fb->csi_params[0] > 0u) ? (fb->csi_params[0] - 1u) : 0u;
    uint32_t c = (n >= 2u && fb->csi_params[1] > 0u) ? (fb->csi_params[1] - 1u) : 0u;
    if (r >= fb->rows) r = fb->rows - 1u;
    if (c >= fb->cols) c = fb->cols - 1u;
    fb->cy = r;
    fb->cx = c;
    return;
  }
  if (final_ch == 'm') {
    if (n == 0u) {
      fb->fg_rgb = B8G_FB_DEFAULT_FG;
      fb->bg_rgb = B8G_FB_DEFAULT_BG;
      return;
    }
    for (uint8_t i = 0u; i < n; ++i) {
      uint32_t p = fb->csi_params[i];
      if (p == 0u) {
        fb->fg_rgb = B8G_FB_DEFAULT_FG;
        fb->bg_rgb = B8G_FB_DEFAULT_BG;
      } else if (p >= 30u && p <= 37u) {
        fb->fg_rgb = b8g_fb_ansi_color(p - 30u, false);
      } else if (p >= 90u && p <= 97u) {
        fb->fg_rgb = b8g_fb_ansi_color(p - 90u, true);
      } else if (p == 39u) {
        fb->fg_rgb = B8G_FB_DEFAULT_FG;
      } else if (p >= 40u && p <= 47u) {
        fb->bg_rgb = b8g_fb_ansi_color(p - 40u, false);
      } else if (p >= 100u && p <= 107u) {
        fb->bg_rgb = b8g_fb_ansi_color(p - 100u, true);
      } else if (p == 49u) {
        fb->bg_rgb = B8G_FB_DEFAULT_BG;
      } else if ((p == 38u || p == 48u) && (uint8_t)(i + 4u) < n &&
                 fb->csi_params[i + 1u] == 2u) {
        uint32_t r = fb->csi_params[i + 2u] & 0xFFu;
        uint32_t g = fb->csi_params[i + 3u] & 0xFFu;
        uint32_t b = fb->csi_params[i + 4u] & 0xFFu;
        uint32_t rgb = (r << 16) | (g << 8) | b;
        if (p == 38u) fb->fg_rgb = rgb;
        else fb->bg_rgb = rgb;
        i = (uint8_t)(i + 4u);
      }
    }
  }
}

static inline int b8g_fb_b64_val(uint8_t c) {
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
  if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

static inline void b8g_fb_kitty_emit_byte(b8g_fb_t *fb, uint8_t byte) {
  fb->kitty_rgba[fb->kitty_rgba_len++] = byte;
  if (fb->kitty_rgba_len < 4u) return;
  fb->kitty_rgba_len = 0u;

  if (!fb->base || fb->kitty_f != 32u || fb->kitty_w == 0u || fb->kitty_h == 0u) return;
  uint32_t idx = fb->kitty_px_idx++;
  uint32_t gx = idx % fb->kitty_w;
  uint32_t gy = idx / fb->kitty_w;
  if (gy >= fb->kitty_h) return;

  uint32_t ox = B8G_FB_X_OFF + fb->cx * (6u * fb->scale);
  uint32_t oy = B8G_FB_Y_OFF + fb->cy * (9u * fb->scale);
  uint32_t px = ox + gx;
  uint32_t py = oy + gy;
  if (px >= fb->width || py >= fb->height) return;

  uint32_t r = fb->kitty_rgba[0];
  uint32_t g = fb->kitty_rgba[1];
  uint32_t b = fb->kitty_rgba[2];
  uint32_t a = fb->kitty_rgba[3];
  if (a == 0u) return;

  volatile uint32_t *slot = fb->base + (size_t)py * (size_t)fb->stride + (size_t)px;
  if (a >= 255u) {
    *slot = b8g_fb_pack_rgb(fb, (r << 16) | (g << 8) | b);
  } else {
    uint32_t dst = b8g_fb_unpack_rgb(fb, *slot);
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;
    uint32_t inv = 255u - a;
    uint32_t nr = (dr * inv + r * a) >> 8;
    uint32_t ng = (dg * inv + g * a) >> 8;
    uint32_t nb = (db * inv + b * a) >> 8;
    *slot = b8g_fb_pack_rgb(fb, (nr << 16) | (ng << 8) | nb);
  }
}

static inline void b8g_fb_kitty_flush_b64(b8g_fb_t *fb) {
  uint32_t i = 0u;
  while (i + 3u < fb->kitty_b64_len) {
    uint8_t c0 = (uint8_t)fb->kitty_b64_buf[i];
    uint8_t c1 = (uint8_t)fb->kitty_b64_buf[i + 1u];
    uint8_t c2 = (uint8_t)fb->kitty_b64_buf[i + 2u];
    uint8_t c3 = (uint8_t)fb->kitty_b64_buf[i + 3u];
    i += 4u;
    int v0 = b8g_fb_b64_val(c0);
    int v1 = b8g_fb_b64_val(c1);
    if (v0 < 0 || v1 < 0) continue;
    int v2 = (c2 == '=') ? -2 : b8g_fb_b64_val(c2);
    int v3 = (c3 == '=') ? -2 : b8g_fb_b64_val(c3);
    if (v2 == -1 || v3 == -1) continue;
    uint32_t triple = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) |
                      ((uint32_t)(v2 >= 0 ? v2 : 0) << 6) |
                      (uint32_t)(v3 >= 0 ? v3 : 0);
    b8g_fb_kitty_emit_byte(fb, (uint8_t)((triple >> 16) & 0xFFu));
    if (v2 >= 0) b8g_fb_kitty_emit_byte(fb, (uint8_t)((triple >> 8) & 0xFFu));
    if (v3 >= 0) b8g_fb_kitty_emit_byte(fb, (uint8_t)(triple & 0xFFu));
  }
  uint32_t rem = fb->kitty_b64_len - i;
  for (uint32_t k = 0u; k < rem; ++k) fb->kitty_b64_buf[k] = fb->kitty_b64_buf[i + k];
  fb->kitty_b64_len = rem;
}

static inline void b8g_fb_kitty_commit_kv(b8g_fb_t *fb) {
  if (fb->kitty_key == 'f') fb->kitty_f = fb->kitty_val;
  else if (fb->kitty_key == 's') fb->kitty_w = fb->kitty_val;
  else if (fb->kitty_key == 'v') fb->kitty_h = fb->kitty_val;
  fb->kitty_key = 0u;
  fb->kitty_val = 0u;
}

static inline void b8g_fb_feed_byte(b8g_fb_t *fb, uint8_t ch) {
  switch (fb->esc_state) {
    case B8G_FB_ESC_NORMAL:
      if (ch == 0x1Bu) {
        fb->esc_state = B8G_FB_ESC_GOT_ESC;
      } else {
        b8g_fb_putc_plain(fb, ch);
      }
      break;

    case B8G_FB_ESC_GOT_ESC:
      if (ch == '[') {
        fb->esc_state = B8G_FB_ESC_CSI;
        fb->csi_count = 0u;
        fb->csi_has_digit = 0u;
        for (size_t i = 0; i < 8u; ++i) fb->csi_params[i] = 0u;
      } else if (ch == '_') {
        fb->esc_state = B8G_FB_ESC_APC_START;
      } else {
        fb->esc_state = B8G_FB_ESC_NORMAL;
      }
      break;

    case B8G_FB_ESC_CSI:
      if (ch >= '0' && ch <= '9') {
        if (fb->csi_count < 8u) {
          fb->csi_params[fb->csi_count] = fb->csi_params[fb->csi_count] * 10u + (uint32_t)(ch - '0');
          fb->csi_has_digit = 1u;
        }
      } else if (ch == ';') {
        if (fb->csi_count < 7u) fb->csi_count += 1u;
        fb->csi_has_digit = 0u;
      } else if (ch >= 0x40u && ch <= 0x7Eu) {
        b8g_fb_csi_dispatch(fb, ch);
        fb->esc_state = B8G_FB_ESC_NORMAL;
      } else if (ch == 0x1Bu) {
        fb->esc_state = B8G_FB_ESC_GOT_ESC;
      }
      break;

    case B8G_FB_ESC_APC_START:
      if (ch == 'G') {
        fb->esc_state = B8G_FB_ESC_KITTY_HDR;
        fb->kitty_f = 32u;
        fb->kitty_w = 0u;
        fb->kitty_h = 0u;
        fb->kitty_key = 0u;
        fb->kitty_val = 0u;
        fb->kitty_px_idx = 0u;
        fb->kitty_b64_len = 0u;
        fb->kitty_rgba_len = 0u;
      } else {
        fb->esc_state = B8G_FB_ESC_APC_SKIP;
      }
      break;

    case B8G_FB_ESC_KITTY_HDR:
      if (ch == 0x1Bu) {
        fb->esc_state = B8G_FB_ESC_KITTY_ST;
      } else if (ch == ';') {
        b8g_fb_kitty_commit_kv(fb);
        fb->esc_state = B8G_FB_ESC_KITTY_DAT;
      } else if (ch == ',') {
        b8g_fb_kitty_commit_kv(fb);
      } else if (ch == '=') {
        fb->kitty_val = 0u;
      } else if (ch >= '0' && ch <= '9') {
        fb->kitty_val = fb->kitty_val * 10u + (uint32_t)(ch - '0');
      } else if (fb->kitty_key == 0u && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) {
        fb->kitty_key = ch;
      }
      break;

    case B8G_FB_ESC_KITTY_DAT:
      if (ch == 0x1Bu) {
        b8g_fb_kitty_flush_b64(fb);
        fb->esc_state = B8G_FB_ESC_KITTY_ST;
      } else if (ch == '\r' || ch == '\n' || ch == ' ') {
        /* ignore base64 whitespace */
      } else {
        if (fb->kitty_b64_len >= sizeof(fb->kitty_b64_buf)) {
          b8g_fb_kitty_flush_b64(fb);
        }
        if (fb->kitty_b64_len < sizeof(fb->kitty_b64_buf)) {
          fb->kitty_b64_buf[fb->kitty_b64_len++] = (char)ch;
        }
        if (fb->kitty_b64_len >= 4u) {
          b8g_fb_kitty_flush_b64(fb);
        }
      }
      break;

    case B8G_FB_ESC_KITTY_ST:
      if (ch == '\\') {
        if (fb->kitty_px_idx > 0u && fb->kitty_h > 0u) {
          uint32_t cell_h = 9u * fb->scale;
          uint32_t rows_used = (fb->kitty_h + cell_h - 1u) / cell_h;
          fb->cx = 0u;
          fb->cy += rows_used;
          while (fb->cy >= fb->rows) b8g_fb_scroll(fb);
        }
        fb->esc_state = B8G_FB_ESC_NORMAL;
      } else {
        fb->esc_state = B8G_FB_ESC_NORMAL;
      }
      break;

    case B8G_FB_ESC_APC_SKIP:
      if (ch == 0x1Bu) fb->esc_state = B8G_FB_ESC_APC_ST;
      break;

    case B8G_FB_ESC_APC_ST:
      fb->esc_state = (ch == '\\') ? B8G_FB_ESC_NORMAL : B8G_FB_ESC_APC_SKIP;
      break;

    default:
      fb->esc_state = B8G_FB_ESC_NORMAL;
      break;
  }
}

static inline void b8g_fb_write(b8g_fb_t *fb, const char *s) {
  if (!fb || !fb->base || !s) return;
  const uint8_t *p = (const uint8_t *)s;
  while (*p != 0u) {
    uint8_t b0 = *p;
    if (b0 < 0x80u) {
      b8g_fb_feed_byte(fb, b0);
      ++p;
    } else if ((b0 & 0xE0u) == 0xC0u && p[1] != 0u) {
      uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
      uint8_t mapped = (cp == 0x00B7u) ? '*' : ((cp == 0x00B5u || cp == 0x03BCu) ? 'u' : ' ');
      b8g_fb_feed_byte(fb, mapped);
      p += 2;
    } else if ((b0 & 0xF0u) == 0xE0u && p[1] != 0u && p[2] != 0u) {
      uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                    ((uint32_t)(p[1] & 0x3Fu) << 6) |
                    (uint32_t)(p[2] & 0x3Fu);
      uint8_t mapped = ' ';
      if (cp == 0x2014u || cp == 0x2013u) mapped = '-';
      else if (cp == 0x2022u) mapped = '*';
      else if (cp == 0x2713u || cp == 0x2714u) mapped = '+';
      else if (cp == 0x2192u) mapped = '>';
      b8g_fb_feed_byte(fb, mapped);
      p += 3;
    } else if ((b0 & 0xF8u) == 0xF0u && p[1] != 0u && p[2] != 0u && p[3] != 0u) {
      b8g_fb_feed_byte(fb, ' ');
      p += 4;
    } else {
      ++p;
    }
  }
}
