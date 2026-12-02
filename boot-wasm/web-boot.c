/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kernel/boot/web-boot.c - Freestanding WebAssembly (`wasm32`) Boot Adapter (`b8g-boot.wasm`).
 *
 * Zero Emscripten, zero libc, zero WASI bloat. Exports `b8g_vol_buf()`, `b8g_vol_cap()`,
 * and `b8g_boot_web(vol_len)` over a single `env.b8g_print(ptr, len)` import, reusing the
 * exact same `kernel/boot/b8g-boot.h` as bare-metal UEFI and Linux libcontainer.
 */
#include "b8g-boot.h"

__attribute__((import_module("env"), import_name("b8g_print")))
extern void web_host_print(const char *ptr, uint32_t len);

static void web_print_cb(void *ctx, const char *ascii) {
  (void)ctx;
  uint32_t n = 0u;
  while (ascii[n]) ++n;
  if (n > 0u) web_host_print(ascii, n);
}

__attribute__((export_name("b8g_vol_buf")))
uint8_t *b8g_vol_buf(void) {
  return g_b8g_vol_buf;
}

__attribute__((export_name("b8g_vol_cap")))
uint32_t b8g_vol_cap(void) {
  return (uint32_t)sizeof(g_b8g_vol_buf);
}

__attribute__((export_name("b8g_boot_web")))
uint32_t b8g_boot_web(uint32_t vol_len) {
  if (vol_len > (uint32_t)sizeof(g_b8g_vol_buf)) return 0u;
  return b8g_boot_run("WebAssembly / WASI32", "\n", web_print_cb, NULL,
                      g_b8g_vol_buf, (uint64_t)vol_len, "/init.b8g") ? 1u : 0u;
}
