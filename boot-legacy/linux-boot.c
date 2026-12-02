/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kernel/boot/linux-boot.c - Freestanding Linux x86_64 OCI Boot Adapter (`b8g-boot`).
 *
 * Zero libc, zero glibc/musl, zero distro (`FROM scratch`). Uses 4 raw Linux
 * x86_64 syscalls (read/write/open/exit_group), loads `/init.b8g`, and delegates
 * to the exact same `kernel/boot/b8g-boot.h` used by bare-metal UEFI `BOOTX64.EFI`.
 */
#include "b8g-boot.h"

static long sys_syscall3(long num, long a1, long a2, long a3) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(num), "D"(a1), "S"(a2), "d"(a3)
                   : "rcx", "r11", "memory");
  return ret;
}

static long sys_read(long fd, void *buf, size_t len) {
  return sys_syscall3(0, fd, (long)buf, (long)len);
}

static long sys_write(long fd, const void *buf, size_t len) {
  return sys_syscall3(1, fd, (long)buf, (long)len);
}

static long sys_open(const char *path, long flags, long mode) {
  return sys_syscall3(2, (long)path, flags, mode);
}

static void sys_close(long fd) {
  (void)sys_syscall3(3, fd, 0, 0);
}

static void sys_exit_group(long code) {
  (void)sys_syscall3(231, code, 0, 0);
  for (;;) {}
}

static void linux_print_cb(void *ctx, const char *ascii) {
  (void)ctx;
  size_t n = 0;
  while (ascii[n]) ++n;
  if (n > 0u) (void)sys_write(1, ascii, n);
}

__attribute__((force_align_arg_pointer))
void _start(void) {
  long fd = sys_open("/init.b8g", 0 /* O_RDONLY */, 0);
  const uint8_t *vol_ptr = NULL;
  uint64_t vol_len = 0u;
  if (fd >= 0) {
    long got = sys_read(fd, g_b8g_vol_buf, sizeof(g_b8g_vol_buf));
    sys_close(fd);
    if (got > 0) {
      vol_ptr = g_b8g_vol_buf;
      vol_len = (uint64_t)got;
    }
  }
  bool ok = b8g_boot_run("Linux OCI Container x86_64", "\n", linux_print_cb, NULL,
                         vol_ptr, vol_len, "/init.b8g");
  sys_exit_group(ok ? 0 : 1);
}
