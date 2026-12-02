/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kernel/boot/b8g-boot.h - Shared Freestanding B8G Volume Boot Core.
 *
 * Zero libc, zero OS headers. Reused identically by:
 *   - kernel/boot/uefi-boot.c  (Bare-Metal UEFI x86_64 PE32+ -> BOOTX64.EFI)
 *   - kernel/boot/linux-boot.c (Linux OCI Container ELF64   -> b8g-boot)
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../b8g-isa.h"
#include "../b8g-kernel.h"
#include "../../sysroot/include/b8g-lattice.h"

/* Freestanding memory primitives shared by UEFI PE32+ and Linux static ELF64 */
void *memset(void *dst, int c, size_t n) {
  volatile uint8_t *p = (volatile uint8_t *)dst;
  for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)c;
  return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)src;
  for (size_t i = 0; i < n; ++i) d[i] = s[i];
  return dst;
}

/* B8G Volume (`.b8g`) layout (matches compiler/oci/include/oci-volume.h) */
typedef struct {
  uint64_t magic, version, count, total_bytes, reserved[2];
} b8g_vol_hdr_t;

typedef struct {
  uint64_t key_hash64, blob_off, blob_len;
  char name[39];
  uint8_t kind;
} b8g_vol_entry_t;

typedef void (*b8g_boot_print_fn)(void *ctx, const char *ascii);

static b8g_kernel_t g_b8g_kernel;
static uint8_t g_b8g_vol_buf[65536];

static uint64_t b8g_boot_fnv1a64(const char *s) {
  uint64_t h = 14695981039346656037ULL;
  for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
    h ^= (uint64_t)(*p);
    h *= 1099511628211ULL;
  }
  return h;
}

static void b8g_boot_print_u64(b8g_boot_print_fn print, void *ctx, uint64_t v) {
  char tmp[32], out[32];
  size_t n = 0;
  if (v == 0u) tmp[n++] = '0';
  else {
    while (v > 0u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
  }
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1u - i];
  out[n] = '\0';
  print(ctx, out);
}

static inline const char *b8g_boot_kind_str(uint8_t k) {
  if (k == 1u) return "txt";
  if (k == 2u) return "exe";
  if (k == 3u) return "vol";
  return "bin";
}

static inline void b8g_boot_print_u64_pad(b8g_boot_print_fn print, void *ctx,
                                          uint64_t v, size_t width) {
  char tmp[32], out[32];
  size_t n = 0;
  if (v == 0u) tmp[n++] = '0';
  else {
    while (v > 0u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
  }
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1u - i];
  while (n < width && n + 1u < sizeof(out)) out[n++] = ' ';
  out[n] = '\0';
  print(ctx, out);
}

static inline bool b8g_boot_ls(const char *nl, b8g_boot_print_fn print, void *ctx,
                               const uint8_t *vol, uint64_t vol_len) {
  if (!vol || vol_len < sizeof(b8g_vol_hdr_t)) {
    print(ctx, "[b8g-ls] missing or truncated .b8g Volume"); print(ctx, nl);
    return false;
  }
  const b8g_vol_hdr_t *vh = (const b8g_vol_hdr_t *)vol;
  if (vh->magic != (uint64_t)B8G_VTABLE_MAGIC_V3 || vh->version != 3u) {
    print(ctx, "[b8g-ls] invalid .b8g Volume magic"); print(ctx, nl);
    return false;
  }
  uint64_t max_entries = (vol_len - sizeof(b8g_vol_hdr_t)) / sizeof(b8g_vol_entry_t);
  uint64_t count = vh->count < max_entries ? vh->count : max_entries;
  const b8g_vol_entry_t *ents = (const b8g_vol_entry_t *)(vol + sizeof(b8g_vol_hdr_t));
  print(ctx, "KIND  SIZE      NAME"); print(ctx, nl);
  for (uint64_t i = 0; i < count; ++i) {
    char name_buf[40];
    size_t j = 0;
    for (; j < 39u && ents[i].name[j] != '\0'; ++j) name_buf[j] = ents[i].name[j];
    name_buf[j] = '\0';
    print(ctx, b8g_boot_kind_str(ents[i].kind));
    print(ctx, "   ");
    b8g_boot_print_u64_pad(print, ctx, ents[i].blob_len, 8u);
    print(ctx, "  ");
    print(ctx, name_buf);
    print(ctx, nl);
  }
  return true;
}

static const b8g_vol_entry_t *b8g_boot_vol_find(const uint8_t *vol, const char *fn_name) {
  const b8g_vol_hdr_t *h = (const b8g_vol_hdr_t *)vol;
  if (h->magic != (uint64_t)B8G_VTABLE_MAGIC_V3 || h->version != 3u) return NULL;
  const b8g_vol_entry_t *entries = (const b8g_vol_entry_t *)(vol + sizeof(b8g_vol_hdr_t));
  uint64_t want = b8g_boot_fnv1a64(fn_name);
  uint64_t lo = 0u, hi = h->count;
  while (lo < hi) {
    uint64_t mid = lo + ((hi - lo) >> 1);
    if (entries[mid].key_hash64 < want) lo = mid + 1u;
    else if (entries[mid].key_hash64 > want) hi = mid;
    else return &entries[mid];
  }
  return NULL;
}

typedef struct {
  b8g_boot_print_fn print;
  void *ctx;
} b8g_boot_io_t;

typedef struct {
  b8g_boot_io_t *io;
  const uint8_t *arena_mem;
  b8g_task_arena_t *ring_arena;
} b8g_boot_stream_ctx_t;

static uint32_t b8g_boot_stream_handler(void *vctx, b8g_ring_entry_t *entry, void *arena) {
  (void)arena;
  b8g_boot_stream_ctx_t *sctx = (b8g_boot_stream_ctx_t *)vctx;
  if (!sctx || !sctx->io || !sctx->io->print || !entry || !sctx->arena_mem) return B8G_STATUS_OK;
  if (entry->opcode == B8G_SI_OP_STREAM_PUSH) {
    uint32_t n = entry->payload_len;
    if (n == 0u) {
      const uint8_t *p = sctx->arena_mem;
      uint64_t len64 = ((uint64_t)p[0])       | ((uint64_t)p[1] << 8)  |
                       ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
                       ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
                       ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
      n = (len64 > 127u) ? 127u : (uint32_t)len64;
    } else if (n > 127u) {
      n = 127u;
    }
    uint32_t off = entry->payload_off & 0xFFFu;
    if (off + n > 4096u) n = 4096u - off;
    if (n > 0u) {
      char msg[128];
      const uint8_t *src = sctx->arena_mem + off;
      for (uint32_t i = 0u; i < n; ++i) msg[i] = (char)src[i];
      msg[n] = '\0';
      sctx->io->print(sctx->io->ctx, msg);
    }
    entry->tag[0] = n;
    if (sctx->ring_arena) {
      sctx->ring_arena->sq_head = 0u;
      sctx->ring_arena->sq_tail = 1u;
      sctx->ring_arena->cq_head = sctx->ring_arena->cq_tail;
    }
  }
  return B8G_STATUS_OK;
}

static bool b8g_boot_vol_run_fn(const uint8_t *vol, const char *fn_name,
                                uint64_t a0, uint64_t a1, uint64_t *out,
                                b8g_boot_io_t *io) {
  const b8g_vol_entry_t *e = b8g_boot_vol_find(vol, fn_name);
  if (!e || e->blob_len == 0u) return false;

  static uint8_t s_arena_mem[4096];
  static b8g_task_arena_t s_arena;
  static b8g_ring_entry_t s_sq[4], s_cq[4];
  memset(s_arena_mem, 0, sizeof(s_arena_mem));
  memset(&s_arena, 0, sizeof(s_arena));
  memset(s_sq, 0, sizeof(s_sq));
  memset(s_cq, 0, sizeof(s_cq));
  s_arena.magic = B8G_ARENA_MAGIC_V3;
  s_arena.abi_version = B8G_ARENA_VERSION;
  s_arena.state = B8G_TASK_STATE_LIVE;
  s_arena.sq_head = 0u;
  s_arena.sq_tail = 1u;
  s_sq[0].opcode = B8G_SI_OP_STREAM_PUSH;
  s_sq[0].cap_handle = 1u;
  s_sq[0].payload_off = 8u;
  s_sq[0].payload_len = 0u;

  b8g_boot_stream_ctx_t sctx = { io, s_arena_mem, &s_arena };
  b8g_cap_spec_t cap = {
      1u, 0u, b8g_boot_stream_handler, &sctx, 0x101u,
      B8G_SI_CAP_CAS_READ | B8G_SI_CAP_STREAM_PUSH | B8G_SI_CAP_RELEASE
  };
  b8g_task_spec_t spec = {
      B8G_TASK_SPEC_HEADER_INIT(0u, 0u), NULL, &cap, 1u, 1u
  };
  uint32_t tid = 0u;
  b8g_err_t mat_err = b8g_kernel_materialize(&g_b8g_kernel, &spec, NULL, 0u, &tid);

  b8g_cpu_t cpu;
  b8g_cpu_init(&cpu);
  cpu.r[1] = a0;
  cpu.r[2] = a1;
  cpu.c[0].base = s_arena_mem;
  cpu.c[0].len = sizeof(s_arena_mem);
  cpu.c[0].mask = B8G_SI_CAP_CAS_READ | B8G_SI_CAP_STREAM_PUSH | B8G_SI_CAP_RELEASE;
  cpu.c[0].gen = 1u;
  cpu.c[0].tag = true;
  if (mat_err == B8G_OK) b8g_cpu_attach_ring(&cpu, &g_b8g_kernel, tid, &s_arena, s_sq, s_cq, 4u);

  const uint32_t *code = (const uint32_t *)(vol + e->blob_off);
  b8g_cpu_trap_t trap = b8g_cpu_run(&cpu, code, (uint32_t)(e->blob_len / 4u), 4096u);
  if (mat_err == B8G_OK) (void)b8g_kernel_release(&g_b8g_kernel, tid);
  if (trap != B8G_TRAP_HALTED) return false;
  if (out) *out = cpu.r[0];
  return true;
}

static uint32_t b8g_boot_gate(void *ctx, uint64_t lock, uint64_t required_mask) {
  (void)ctx; (void)lock; (void)required_mask;
  return B8G_GATE_ALLOW;
}

static bool b8g_boot_run(const char *platform, const char *nl,
                         b8g_boot_print_fn print, void *ctx,
                         const uint8_t *vol, uint64_t vol_len,
                         const char *vol_label) {
  print(ctx, "======================================================="); print(ctx, nl);
  print(ctx, " AwesomeOs B8G Microkernel ("); print(ctx, platform); print(ctx, ")"); print(ctx, nl);
  print(ctx, "======================================================="); print(ctx, nl);

  static const b8g_guard_vtable_t kBootGuard = {
      { B8G_VTABLE_MAGIC_V3, B8G_GUARD_ABI_VERSION, (uint32_t)sizeof(b8g_guard_vtable_t), 0u, 0u, 0u },
      NULL, b8g_boot_gate, NULL, NULL
  };
  b8g_kernel_init(&g_b8g_kernel, &kBootGuard);
  print(ctx, "[kernel] b8g-kernel initialized (0 libc, 0 runtime bloat)"); print(ctx, nl);

  if (!vol || vol_len < sizeof(b8g_vol_hdr_t)) {
    print(ctx, "[fail]   missing or truncated "); print(ctx, vol_label); print(ctx, nl);
    return false;
  }

  const b8g_vol_hdr_t *vh = (const b8g_vol_hdr_t *)vol;
  if (vh->magic != (uint64_t)B8G_VTABLE_MAGIC_V3 || vh->version != 3u) {
    print(ctx, "[fail]   invalid .b8g magic in "); print(ctx, vol_label); print(ctx, nl);
    return false;
  }

  print(ctx, "[boot]   loaded "); print(ctx, vol_label); print(ctx, " (");
  b8g_boot_print_u64(print, ctx, vol_len);
  print(ctx, " bytes, ");
  b8g_boot_print_u64(print, ctx, vh->count);
  print(ctx, " entries)"); print(ctx, nl);

  /* Fail closed on passive .b8g Volumes or lattice admissibility violations */
  const b8g_vol_entry_t *pol = b8g_boot_vol_find(vol, "b8g.lattice");
  if (!pol || pol->kind != 1u || pol->blob_len == 0u ||
      pol->blob_off + pol->blob_len > vol_len) {
    print(ctx, "[deny]   passive .b8g Volume (no b8g.lattice) — refusing to boot"); print(ctx, nl);
    return false;
  }
  b8g_lattice_t host_pol = {
      B8G_BOUNDARY_BAREMETAL, B8G_DISPLAY_HEADLESS, B8G_LIFETIME_DAEMON,
      B8G_TRANSPORT_ARENA, B8G_LOCALITY_LOCAL_RAM, B8G_PERSONA_CONSUMER,
      0u, 0u, 0u, 1u, 0u
  };
  b8g_lattice_t eff_pol;
  uint32_t pol_viol = 0u;
  if (!b8g_lattice_admit_json(&host_pol, (const char *)(vol + pol->blob_off),
                              (size_t)pol->blob_len, &eff_pol, &pol_viol)) {
    print(ctx, "[deny]   b8g-lattice rejected lattice (violations=");
    b8g_boot_print_u64(print, ctx, pol_viol);
    print(ctx, ")"); print(ctx, nl);
    return false;
  }
  {
    char pbuf[128];
    uint64_t pn = pol->blob_len < 127u ? pol->blob_len : 127u;
    for (uint64_t i = 0; i < pn; ++i) pbuf[i] = (char)vol[pol->blob_off + i];
    pbuf[pn] = '\0';
    print(ctx, "[lattice] ADMIT "); print(ctx, pbuf); print(ctx, nl);
  }

  b8g_boot_io_t io = { print, ctx };
  const uint64_t boot_caps = B8G_SI_CAP_CAS_READ | B8G_SI_CAP_STREAM_PUSH | B8G_SI_CAP_RELEASE;
  uint64_t r_init = 0, r_ready = 0, r_main = 0;
  if (b8g_boot_vol_run_fn(vol, "init", 0u, 0u, &r_init, &io) &&
      b8g_boot_vol_run_fn(vol, "readiness", boot_caps, 0u, &r_ready, &io) &&
      r_init != 0u && r_ready != 0u &&
      b8g_boot_vol_run_fn(vol, "main", boot_caps, 0u, &r_main, &io)) {
    print(ctx, "[b8g]    init()                => "); b8g_boot_print_u64(print, ctx, r_init); print(ctx, nl);
    print(ctx, "[b8g]    readiness(caps)       => "); b8g_boot_print_u64(print, ctx, r_ready); print(ctx, nl);
    print(ctx, "[b8g]    main(caps)            => "); b8g_boot_print_u64(print, ctx, r_main); print(ctx, nl);

    /* In-kernel b8g-boot: materialize & run any embedded child `.b8g` (`kind == 3` / `vol`) */
    const b8g_vol_entry_t *ents = (const b8g_vol_entry_t *)(vol + sizeof(b8g_vol_hdr_t));
    for (uint64_t i = 0; i < vh->count; ++i) {
      if (ents[i].kind != 3u) continue;
      if (ents[i].blob_off + ents[i].blob_len > vol_len) continue;
      const uint8_t *cv = vol + ents[i].blob_off;
      uint64_t clen = ents[i].blob_len;
      if (clen < sizeof(b8g_vol_hdr_t)) continue;
      const b8g_vol_hdr_t *ch = (const b8g_vol_hdr_t *)cv;
      if (ch->magic != (uint64_t)B8G_VTABLE_MAGIC_V3 || ch->version != 3u) continue;

      uint64_t cres = 0;
      if (b8g_boot_vol_run_fn(cv, "main", boot_caps, 0u, &cres, &io)) {
        print(ctx, "[vol]    nested "); print(ctx, ents[i].name); print(ctx, ".b8g (");
        b8g_boot_print_u64(print, ctx, clen); print(ctx, " B, ");
        b8g_boot_print_u64(print, ctx, ch->count);
        print(ctx, " blobs) main(caps) => ");
        b8g_boot_print_u64(print, ctx, cres); print(ctx, nl);
      } else if (b8g_boot_vol_run_fn(cv, "init", 0u, 0u, &cres, &io)) {
        print(ctx, "[vol]    nested "); print(ctx, ents[i].name); print(ctx, ".b8g (");
        b8g_boot_print_u64(print, ctx, clen); print(ctx, " B, ");
        b8g_boot_print_u64(print, ctx, ch->count);
        print(ctx, " blobs) init() => ");
        b8g_boot_print_u64(print, ctx, cres); print(ctx, nl);
      }
    }

    (void)b8g_boot_vol_run_fn(vol, "preStop", 0u, 0u, NULL, &io);
    (void)b8g_boot_vol_run_fn(vol, "dispose", 0u, 0u, NULL, &io);
    print(ctx, "[ok]     AwesomeOs B8G boot PASSED!"); print(ctx, nl);
    return true;
  }
  print(ctx, "[fail]   B8G lifecycle execution failed"); print(ctx, nl);
  return false;
}
