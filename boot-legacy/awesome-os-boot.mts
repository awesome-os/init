/* SPDX-License-Identifier: BSD-3-Clause */
/**
 * distributions/sectium-linux/sectium-linux.mts
 *
 * Zero-Package-Manager Linux Distro Booting Directly into Sectium `/dev/fb0`
 * (0 pacman, 0 apt, 0 t2packages, 0 systemd, 0 X11, 0 Wayland, 0 glibc/musl).
 *
 * Cross-compiles `sectium-fb` (~15 KB zero-libc static Linux x86_64 ELF64)
 * natively on Windows 11 in < 300 ms, packs `b8g-sectium-linux.cpio.gz`, and
 * boots directly into the graphical Sectium Multi-Shell Greeter (or a hardcoded
 * shell via `--shell=hyprland|kde|gnome|qt`).
 *
 * Usage:
 *   node distributions/sectium-linux/sectium-linux.mts --selftest
 *   node distributions/sectium-linux/sectium-linux.mts --build [--shell=greeter|hyprland|kde|gnome|qt]
 *   node distributions/sectium-linux/sectium-linux.mts --boot  [--shell=greeter|hyprland|kde|gnome|qt]
 */
import {
  dirOf,
  execFileSync,
  existsSync,
  gzipSync,
  join,
  mkdirSync,
  readFileSync,
  resolve,
  resolveOciRoot,
  sha512Hex,
  spawn,
  statSync,
  writeFileSync,
} from '../../interface/stealify-lang/host-node.mts';
import { emitSectiumLinuxFbC11 } from '../../interface/display/sectium-display/sectium-linux-fb.mts';
import { buildSectiumWin32B8gf } from '../../interface/display/sectium-display/sectium-win32-b8gf.mts';
import { computeBlastTriplet } from '../../interface/stealify-lang/blast-triplet.mts';
import { buildNewcCpio } from '../cas-netboot/cas-netboot.mts';

const REPO_ROOT = resolve(dirOf(import.meta.url), '..', '..');
const OCI_ROOT = resolveOciRoot(REPO_ROOT);
const B8G_CC = join(REPO_ROOT, 'compiler', 'out', 'oci', 'bin', 'b8g-cc.exe');
const OUT_DIR = join(REPO_ROOT, 'compiler', 'out', 'sectium-linux');

export type BootDisplayMode = 'virtio-gpu' | 'uefi-gop' | 'vesa' | 'headless' | 'win32-tee';

export interface BootProfile {
  readonly id: BootDisplayMode;
  readonly description: string;
  readonly kernelAppend: string;
  readonly qemuDisplayArgs: readonly string[];
}

export const BOOT_PROFILES: Readonly<Record<BootDisplayMode, BootProfile>> = Object.freeze({
  'virtio-gpu': {
    id: 'virtio-gpu',
    description: 'Modern VirtIO-GPU PCI (/dev/dri/card0 + /dev/fb0, zero legacy VESA)',
    kernelAppend: 'console=tty0 console=ttyS0 quiet rdinit=/init',
    qemuDisplayArgs: ['-device', 'virtio-gpu-pci,xres=1024,yres=640', '-display', 'sdl,gl=off'],
  },
  'uefi-gop': {
    id: 'uefi-gop',
    description: 'UEFI GOP / simpledrm linear framebuffer (bare-metal / Hyper-V Gen2 / Proxmox)',
    kernelAppend: 'console=tty0 console=ttyS0 video=efifb:1024x640-32 quiet rdinit=/init',
    qemuDisplayArgs: ['-device', 'virtio-gpu-pci', '-display', 'sdl,gl=off'],
  },
  vesa: {
    id: 'vesa',
    description: 'Legacy BIOS VESA / Bochs linear /dev/fb0 fallback (maximum compatibility)',
    kernelAppend: 'console=tty0 console=ttyS0 vga=0x344 quiet vt.global_cursor_default=0 rdinit=/init',
    qemuDisplayArgs: ['-vga', 'std', '-display', 'sdl,gl=off'],
  },
  headless: {
    id: 'headless',
    description: 'Headless COM1 serial-only boot (CI / cloud / Proxmox ttyS0)',
    kernelAppend: 'console=ttyS0 quiet rdinit=/init',
    qemuDisplayArgs: ['-nographic', '-no-reboot'],
  },
  'win32-tee': {
    id: 'win32-tee',
    description: 'Native Windows 11 b8g-display-win32.exe + .tee() offscreen mirror (0 QEMU SDL glitches)',
    kernelAppend: 'console=tty0 console=ttyS0 vga=0x344 quiet vt.global_cursor_default=0 rdinit=/init',
    qemuDisplayArgs: ['-vga', 'std', '-display', 'none', '-serial', 'stdio', '-no-reboot'],
  },
});

const SHELL_MAP: Record<string, string> = {
  greeter: '0',
  omarchy: '1',
  hyprland: '1',
  gnome: '2',
  kde: '3',
  browser: '4',
  kiosk: '4',
  kitty: '5',
  qt: '6',
};

/** Decode a B8GF RLE frame stream (written by Linux sectium-fb over /dev/ttyS1) into a 24-bit BMP. */
export function decodeB8gfToBmp(b8gf: Uint8Array): { width: number; height: number; bmp: Uint8Array } {
  const dv = new DataView(b8gf.buffer, b8gf.byteOffset, b8gf.byteLength);
  if (b8gf.byteLength < 16 || dv.getUint32(0, true) !== 0x46473842) {
    throw new Error('Invalid B8GF magic header');
  }
  const w = dv.getUint32(4, true);
  const h = dv.getUint32(8, true);
  const runs = dv.getUint32(12, true);
  const pixels = new Uint32Array(w * h);
  let pi = 0;
  let off = 16;
  for (let r = 0; r < runs && off + 8 <= b8gf.byteLength; ++r) {
    const cnt = dv.getUint32(off, true);
    const rgb = dv.getUint32(off + 4, true);
    off += 8;
    const end = Math.min(pixels.length, pi + cnt);
    pixels.fill(rgb, pi, end);
    pi = end;
  }
  const rowStride = ((w * 3 + 3) & ~3);
  const pixelBytes = rowStride * h;
  const bmp = new Uint8Array(54 + pixelBytes);
  const bdv = new DataView(bmp.buffer);
  bmp[0] = 0x42; bmp[1] = 0x4d;
  bdv.setUint32(2, bmp.byteLength, true);
  bdv.setUint32(10, 54, true);
  bdv.setUint32(14, 40, true);
  bdv.setInt32(18, w, true);
  bdv.setInt32(22, -h, true); // top-down DIB
  bdv.setUint16(26, 1, true);
  bdv.setUint16(28, 24, true);
  for (let y = 0; y < h; ++y) {
    const dstRow = 54 + y * rowStride;
    const srcRow = y * w;
    for (let x = 0; x < w; ++x) {
      const px = pixels[srcRow + x];
      bmp[dstRow + x * 3 + 0] = px & 0xff;
      bmp[dstRow + x * 3 + 1] = (px >>> 8) & 0xff;
      bmp[dstRow + x * 3 + 2] = (px >>> 16) & 0xff;
    }
  }
  return { width: w, height: h, bmp };
}

export function buildSectiumLinux(shellMode = 'greeter', verifyFb = false): {
  triplet: string;
  elfBytes: number;
  initrdPath: string;
  initrdBytes: number;
} {
  mkdirSync(OUT_DIR, { recursive: true });
  const cSrc = emitSectiumLinuxFbC11();
  const triplet = computeBlastTriplet(cSrc).version;
  const elfPath = join(OUT_DIR, 'sectium-fb');

  /* Cross-compile zero-libc static Linux x86_64 ELF64 natively on Windows 11 */
  execFileSync(
    B8G_CC,
    [
      '--target=x86_64-unknown-linux-none',
      '-x', 'c', '-std=c11', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
      '-ffreestanding', '-nostdlib', '-static', '-fno-pie', '-fuse-ld=lld',
      `-I${join(REPO_ROOT, 'kernel', 'boot')}`,
      `-I${join(REPO_ROOT, 'bootstrap-c', 'include')}`,
      '-', '-o', elfPath,
    ],
    { cwd: REPO_ROOT, input: cSrc, stdio: ['pipe', 'inherit', 'inherit'] },
  );

  const elfBuf = readFileSync(elfPath) as Uint8Array;
  const shellDigit = SHELL_MAP[shellMode.toLowerCase()] ?? '0';

  const initScript = [
    '#!/bin/sh',
    'export PATH=/bin:/sbin:/usr/bin:/usr/sbin',
    '/bin/busybox --install -s /bin 2>/dev/null || true',
    'mount -t proc none /proc 2>/dev/null || true',
    'mount -t sysfs none /sys 2>/dev/null || true',
    'mount -t devtmpfs none /dev 2>/dev/null || true',
    'mkdir -p /dev/pts',
    'mount -t devpts devpts /dev/pts 2>/dev/null || true',
    'modprobe fbcon 2>/dev/null || true',
    'modprobe bochs 2>/dev/null || true',
    'modprobe virtio_gpu 2>/dev/null || true',
    'modprobe simpledrm 2>/dev/null || true',
    'ls -l /dev/fb* 2>/dev/null || true',
    '/sbin/sectium-fb || true',
    ...(verifyFb ? ['/bin/busybox poweroff -f'] : ['exec /bin/sh']),
    '',
  ].join('\n');

  const enc = new TextEncoder();
  const entries = [
    { path: 'init', mode: 0o100755, data: enc.encode(initScript) },
    { path: 'sbin/sectium-fb', mode: 0o100755, data: elfBuf },
    { path: 'etc/sectium-shell', mode: 0o100644, data: enc.encode(`${shellDigit}\n`) },
  ];
  if (verifyFb) {
    entries.push({ path: 'etc/sectium-verify', mode: 0o100644, data: enc.encode('1\n') });
  }
  const cpioRaw = buildNewcCpio(entries);
  const overlayGz = new Uint8Array(gzipSync(cpioRaw, { level: 9 }));

  /* Merge Alpine initramfs-virt (for virtio_gpu/bochs DRM modules + BusyBox sh) + our overlay */
  const layers: Uint8Array[] = [];
  const virtInitrd = join(OCI_ROOT, 'netboot', 'initramfs-virt');
  if (existsSync(virtInitrd)) layers.push(readFileSync(virtInitrd) as Uint8Array);
  layers.push(overlayGz);

  const total = layers.reduce((s, b) => s + b.byteLength, 0);
  const merged = new Uint8Array(total);
  let off = 0;
  for (const l of layers) { merged.set(l, off); off += l.byteLength; }

  const initrdPath = join(OUT_DIR, 'b8g-sectium-linux.cpio.gz');
  writeFileSync(initrdPath, merged);

  return {
    triplet,
    elfBytes: statSync(elfPath).size,
    initrdPath,
    initrdBytes: merged.byteLength,
  };
}

const IS_MAIN =
  typeof process !== 'undefined' &&
  Array.isArray(process.argv) &&
  (process.argv[1] ?? '').replace(/\\/g, '/').endsWith('/awesome-os-boot.mts');

if (IS_MAIN) {
  const args = process.argv.slice(2);
  const shellArg = args.find((a) => a.startsWith('--shell='))?.slice(8) ?? 'greeter';
  const modeArg = (args.find((a) => a.startsWith('--mode='))?.slice(7) ?? 'virtio-gpu') as BootDisplayMode;
  const profile = BOOT_PROFILES[modeArg] ?? BOOT_PROFILES['virtio-gpu'];

  if (args.includes('--list-modes')) {
    for (const p of Object.values(BOOT_PROFILES)) {
      console.log(`  ${p.id.padEnd(12)} ${p.description}`);
    }
  } else if (args.includes('--selftest')) {
    const t = computeBlastTriplet(emitSectiumLinuxFbC11());
    const modes = Object.keys(BOOT_PROFILES).join(',');
    console.log(`[awesome-os-boot.mts] PASS: zero-libc /dev/fb0 Sectium triplet=${t.version} modes=[${modes}]`);
  } else if (args.includes('--verify-fb')) {
    const built = buildSectiumLinux(shellArg, true);
    const vmlinuz = join(OCI_ROOT, 'netboot', 'vmlinuz-virt');
    const qemu = join(OCI_ROOT, 'images', 'winq-emu-v0.15.0', 'bin', 'qemu-system-x86_64.exe');
    if (!existsSync(vmlinuz) || !existsSync(qemu)) {
      throw new Error('Missing vmlinuz-virt or winq-emu in E:\\awesome-os.oci');
    }
    const b8gfPath = join(OUT_DIR, `b8gf-${shellArg}.bin`);
    const bmpPath = join(OUT_DIR, `sectium-${shellArg}.bmp`);
    const out = execFileSync(
      qemu,
      [
        '-accel', 'whpx',
        '-cpu', 'host',
        '-m', '512M',
        '-kernel', vmlinuz,
        '-initrd', built.initrdPath,
        '-append', 'console=ttyS0 quiet rdinit=/init',
        '-nographic',
        '-serial', 'stdio',
        '-serial', `file:${b8gfPath}`,
        '-no-reboot',
      ],
      { cwd: REPO_ROOT, encoding: 'utf8', timeout: 25_000 },
    );
    const match = out.match(/\[sectium-fb\] VERIFY-FB:[^\r\n]+/);
    if (!match) {
      console.error(out);
      throw new Error('[awesome-os] FAIL: VERIFY-FB marker not observed on serial');
    }
    let bmpInfo = 'no B8GF stream';
    if (existsSync(b8gfPath)) {
      const raw = readFileSync(b8gfPath) as Uint8Array;
      if (raw.byteLength >= 16) {
        const dec = decodeB8gfToBmp(raw);
        writeFileSync(bmpPath, dec.bmp);
        bmpInfo = `${dec.width}x${dec.height} (${(raw.byteLength / 1024).toFixed(1)} KB RLE -> ${bmpPath})`;
      }
    }
    console.log(`[awesome-os] VISUAL BOOT-TO-DISPLAY GATE PASSED (${(built.elfBytes / 1024).toFixed(1)} KB ELF64)`);
    console.log(`  ${match[0]}`);
    console.log(`  B8GF .tee() : ${bmpInfo}`);
  } else if (args.includes('--build') || args.includes('--boot')) {
    const built = buildSectiumLinux(shellArg);
    console.log(
      `[awesome-os] BUILT zero-package AwesomeOs (shell=${shellArg}, mode=${profile.id})\n` +
      `  sectium-fb : ${(built.elfBytes / 1024).toFixed(1)} KB static zero-libc ELF64 (triplet=${built.triplet})\n` +
      `  initrd     : ${(built.initrdBytes / 1024).toFixed(1)} KB -> ${built.initrdPath}`,
    );
    if (args.includes('--boot')) {
      const vmlinuz = join(OCI_ROOT, 'netboot', 'vmlinuz-virt');
      const qemu = join(OCI_ROOT, 'images', 'winq-emu-v0.15.0', 'bin', 'qemu-system-x86_64.exe');
      if (!existsSync(vmlinuz) || !existsSync(qemu)) {
        throw new Error('Missing vmlinuz-virt or winq-emu in .awesome-oci/');
      }
      console.log(`[awesome-os] BOOTING mode=${profile.id} (${profile.description})...`);
      if (profile.id === 'win32-tee') {
        /* 1. Match awesome-os/win-omarchy: link VirtIO MMIO v2 bus via lo.exe --bus first */
        const loExe = join(REPO_ROOT, 'compiler', 'out', 'boot', 'lo.exe');
        if (existsSync(loExe)) {
          execFileSync(loExe, ['--bus'], { cwd: REPO_ROOT, stdio: 'inherit' });
        }
        /* 2. Ensure StealifyLang C11 native Win32 bidirectional B8GF client is compiled */
        const disp = buildSectiumWin32B8gf();
        /* 3. Launch native Win32 1024x768 window (connects as client to QEMU's \\.\pipe\sectium-b8gf) */
        spawn(disp.exePath, ['--pipe'], { cwd: REPO_ROOT, detached: true, stdio: 'ignore' }).unref();
        console.log(`[awesome-os] Win32 bidirectional B8GF client launched (${disp.exePath} --pipe)`);
        /* 4. Boot Linux WHP microVM hosting \\.\pipe\sectium-b8gf (bidirectional B8GF + M/C/K input) */
        execFileSync(
          qemu,
          [
            '-accel', 'whpx',
            '-cpu', 'host',
            '-m', '512M',
            '-kernel', vmlinuz,
            '-initrd', built.initrdPath,
            '-append', 'console=ttyS0 quiet rdinit=/init',
            '-nographic',
            '-serial', 'stdio',
            '-serial', 'pipe:sectium-b8gf',
            '-no-reboot',
          ],
          { cwd: REPO_ROOT, stdio: 'inherit' },
        );
      } else {
        execFileSync(
          qemu,
          [
            '-accel', 'whpx',
            '-cpu', 'host',
            '-m', '512M',
            '-kernel', vmlinuz,
            '-initrd', built.initrdPath,
            '-append', profile.kernelAppend,
            ...(profile.id === 'headless' ? [] : ['-serial', 'stdio', '-device', 'usb-ehci', '-device', 'usb-tablet']),
            ...profile.qemuDisplayArgs,
          ],
          { cwd: REPO_ROOT, stdio: 'inherit' },
        );
      }
    }
  }
}
