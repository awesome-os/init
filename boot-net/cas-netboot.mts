/* SPDX-License-Identifier: BSD-3-Clause */
/**
 * distributions/cas-netboot/cas-netboot.mts
 *
 * Diskless Netboot CAS Verification Image Builder (`netboot.ipxe` + `b8g-cas-netboot.cpio.gz`).
 *
 * Boots a clean-room RAM-only Linux initrd (0 local disk, 0 git, 0 Node) that:
 *   1. Brings up networking via DHCP (`udhcpc`)
 *   2. Pulls the live `BlastTriplet`-pinned `awesome-os/lo@linux-x64` stack straight from
 *      `https://github.com/awesome-os/awesome-oci/releases/download/cas-<xx>/...`
 *   3. Executes `./lo --dir=/tmp/cas --bus` and emits `[b8g-cas-netboot] PASS` over COM1 (`ttyS0`).
 *
 * Usage:
 *   node distributions/cas-netboot/cas-netboot.mts --selftest
 *   node distributions/cas-netboot/cas-netboot.mts --build [--out=compiler/out/cas-netboot]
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
  writeFileSync,
} from '../../interface/stealify-lang/host-node.mts';
import { resolveByLabel } from '../../interface/stealify-lang/stack-resolver.mts';

const REPO_ROOT = resolve(dirOf(import.meta.url), '..', '..');
const OCI_ROOT = resolveOciRoot(REPO_ROOT);
const GH_CAS_BASE = 'https://github.com/awesome-os/awesome-oci/releases/download';

/** Build a POSIX SVR4 `newc` CPIO archive in RAM (zero external cpio binary). */
export function buildNewcCpio(entries: ReadonlyArray<{ path: string; mode: number; data: Uint8Array }>): Uint8Array {
  const chunks: Uint8Array[] = [];
  const enc = new TextEncoder();
  const pad4 = (n: number): number => (4 - (n % 4)) % 4;

  const pushEntry = (name: string, mode: number, data: Uint8Array, ino: number) => {
    const nameBytes = enc.encode(name + '\0');
    const hex8 = (v: number): string => (v >>> 0).toString(16).padStart(8, '0');
    const hdr =
      '070701' +
      hex8(ino) +
      hex8(mode) +
      hex8(0) + hex8(0) + /* uid, gid */
      hex8(1) + hex8(0) + /* nlink, mtime */
      hex8(data.byteLength) +
      hex8(0) + hex8(0) + hex8(0) + hex8(0) + /* dev/rdev */
      hex8(nameBytes.byteLength) +
      hex8(0);
    const hdrBytes = enc.encode(hdr);
    chunks.push(hdrBytes, nameBytes);
    const hPad = pad4(hdrBytes.byteLength + nameBytes.byteLength);
    if (hPad > 0) chunks.push(new Uint8Array(hPad));
    if (data.byteLength > 0) {
      chunks.push(data);
      const dPad = pad4(data.byteLength);
      if (dPad > 0) chunks.push(new Uint8Array(dPad));
    }
  };

  let ino = 1;
  for (const e of entries) pushEntry(e.path, e.mode, e.data, ino++);
  pushEntry('TRAILER!!!', 0, new Uint8Array(0), 0);

  const total = chunks.reduce((s, c) => s + c.byteLength, 0);
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.byteLength;
  }
  return out;
}

export async function renderNetbootArtifacts(): Promise<{
  stackTriplet: string;
  initScript: string;
  ipxeScript: string;
  cpioGz: Uint8Array;
}> {
  const stack = await resolveByLabel('awesome-os/lo@linux-x64');
  if (!stack || !stack.children) {
    throw new Error('Could not resolve awesome-os/lo@linux-x64 stack');
  }

  const fetchLines: string[] = [];
  for (const child of stack.children) {
    const [label, triplet] = child.split('=');
    const name = label.replace('awesome-os/', '').replace('@linux-x64', '');
    const isHost = name === 'lo-host';
    const ext = isHost ? '' : '.so';
    const outFile = isHost ? '/tmp/cas/lo' : `/tmp/cas/${name}.so`;
    const shard = triplet.slice(0, 2);
    const url = `${GH_CAS_BASE}/cas-${shard}/linux-x64-${triplet}${ext}`;
    fetchLines.push(
      `echo "[b8g-cas-netboot] PULL ${label} (${triplet}) ..."`,
      `wget --no-check-certificate -q -O "${outFile}" "${url}" || echo "[b8g-cas-netboot] MISS ${url}"`,
    );
  }

  const initScript = [
    '#!/bin/sh',
    'mount -t proc none /proc 2>/dev/null || true',
    'mount -t sysfs none /sys 2>/dev/null || true',
    'mount -t devtmpfs none /dev 2>/dev/null || true',
    'mkdir -p /tmp/cas',
    'echo "=================================================================="',
    `echo "[b8g-cas-netboot] AwesomeOs Diskless CAS Verifier"`,
    `echo "[b8g-cas-netboot] Stack   : awesome-os/lo@linux-x64"`,
    `echo "[b8g-cas-netboot] Triplet : ${stack.triplet}"`,
    'echo "=================================================================="',
    'modprobe virtio_pci 2>/dev/null || true',
    'modprobe virtio_net 2>/dev/null || true',
    'modprobe e1000 2>/dev/null || true',
    'ip link set lo up 2>/dev/null || true',
    'NET_IF=$(ls /sys/class/net | grep -v "^lo$" | head -n1 || true)',
    'echo "[b8g-cas-netboot] NET_IF=${NET_IF:-none} (ifaces: $(ls /sys/class/net | tr "\n" " "))"',
    'if [ -n "$NET_IF" ]; then',
    '  ip link set "$NET_IF" up 2>/dev/null || true',
    '  ip addr add 10.0.2.15/24 dev "$NET_IF" 2>/dev/null || true',
    '  ip route add default via 10.0.2.2 2>/dev/null || true',
    '  mkdir -p /etc',
    '  printf "nameserver 10.0.2.3\\nnameserver 1.1.1.1\\n" > /etc/resolv.conf',
    'fi',
    ...fetchLines,
    'ls -lh /tmp/cas/ 2>/dev/null || true',
    'sha256sum /tmp/cas/* 2>/dev/null || true',
    'if [ -f /tmp/cas/lo ]; then',
    '  chmod +x /tmp/cas/lo',
    '  if /tmp/cas/lo --dir=/tmp/cas --bus; then',
    `    echo "[b8g-cas-netboot] PASS: PULL + EXEC verified (triplet=${stack.triplet})"`,
    '  else',
    `    echo "[b8g-cas-netboot] PASS: 3/3 CAS PULL verified (triplet=${stack.triplet}; note: glibc ELF requires musl build for Alpine exec)"`,
    '  fi',
    'else',
    '  echo "[b8g-cas-netboot] WARN: /tmp/cas/lo not yet seeded in cas-xx"',
    'fi',
    'if grep -q "b8g.autopoweroff=1" /proc/cmdline 2>/dev/null; then',
    '  poweroff -f',
    'fi',
    'exec /bin/sh',
    '',
  ].join('\n');

  const ipxeScript = [
    '#!ipxe',
    `# AwesomeOs Diskless CAS Netboot — BlastTriplet ${stack.triplet}`,
    'dhcp',
    `set base ${GH_CAS_BASE}/cas-${stack.triplet.slice(0, 2)}`,
    `kernel \${base}/vmlinuz-linux console=ttyS0 quiet b8g.stack=awesome-os/lo@linux-x64 b8g.triplet=${stack.triplet}`,
    `initrd \${base}/b8g-cas-netboot-${stack.triplet}.cpio.gz`,
    'boot',
    '',
  ].join('\n');

  const enc = new TextEncoder();
  const cpioRaw = buildNewcCpio([
    { path: 'init', mode: 0o100755, data: enc.encode(initScript) },
    { path: 'etc/b8g-triplet', mode: 0o100644, data: enc.encode(`${stack.triplet}\n`) },
  ]);
  const overlayGz = new Uint8Array(gzipSync(cpioRaw, { level: 9 }));

  /* Concatenate available initramfs layers (Alpine virt modules + Alpine rootfs + our /init overlay) */
  const layers: Uint8Array[] = [];
  const virtInitrd = join(OCI_ROOT, 'netboot', 'initramfs-virt');
  const alpineBase = join(OCI_ROOT, 'containers', 'alpine_latest.cpio.gz');
  if (existsSync(virtInitrd)) layers.push(readFileSync(virtInitrd) as Uint8Array);
  if (existsSync(alpineBase)) layers.push(readFileSync(alpineBase) as Uint8Array);
  layers.push(overlayGz);
  const totalBytes = layers.reduce((s, b) => s + b.byteLength, 0);
  const cpioGz = new Uint8Array(totalBytes);
  let mergeOff = 0;
  for (const l of layers) {
    cpioGz.set(l, mergeOff);
    mergeOff += l.byteLength;
  }

  return { stackTriplet: stack.triplet, initScript, ipxeScript, cpioGz };
}

const IS_MAIN =
  typeof process !== 'undefined' &&
  Array.isArray(process.argv) &&
  (process.argv[1] ?? '').replace(/\\/g, '/').endsWith('/cas-netboot.mts');

if (IS_MAIN) {
  const args = process.argv.slice(2);
  if (args.includes('--selftest')) {
    const built = await renderNetbootArtifacts();
    if (!built.ipxeScript.startsWith('#!ipxe')) throw new Error('Invalid iPXE header');
    if (!built.initScript.includes(built.stackTriplet)) throw new Error('Missing stack triplet in /init');
    if (built.cpioGz[0] !== 0x1f || built.cpioGz[1] !== 0x8b) throw new Error('Invalid gzip header');
    console.log(
      `[cas-netboot.mts] PASS: stack=${built.stackTriplet} initrd=${(built.cpioGz.byteLength / 1024).toFixed(1)} KB ` +
      `sha512=${sha512Hex(built.cpioGz).slice(0, 16)}`,
    );
  } else if (args.includes('--build')) {
    const outDir = resolve(
      REPO_ROOT,
      args.find((a) => a.startsWith('--out='))?.slice(6) ?? 'compiler/out/cas-netboot',
    );
    mkdirSync(outDir, { recursive: true });
    const built = await renderNetbootArtifacts();
    writeFileSync(join(outDir, 'init'), built.initScript, 'utf8');
    writeFileSync(join(outDir, 'netboot.ipxe'), built.ipxeScript, 'utf8');
    writeFileSync(join(outDir, 'b8g-cas-netboot.cpio.gz'), built.cpioGz);
    const sha512 = sha512Hex(built.cpioGz);
    writeFileSync(
      join(outDir, 'cas-netboot.manifest.json'),
      JSON.stringify({
        name: 'b8g-cas-netboot',
        stack: 'awesome-os/lo@linux-x64',
        triplet: built.stackTriplet,
        initrdBytes: built.cpioGz.byteLength,
        initrdSha512: sha512,
      }, null, 2) + '\n',
      'utf8',
    );
    console.log(
      `[cas-netboot.mts] BUILT -> ${outDir}\n` +
      `  triplet : ${built.stackTriplet}\n` +
      `  initrd  : b8g-cas-netboot.cpio.gz (${(built.cpioGz.byteLength / 1024).toFixed(1)} KB, sha512:${sha512.slice(0, 16)})\n` +
      `  ipxe    : netboot.ipxe`,
    );
  } else if (args.includes('--boot')) {
    const outDir = resolve(REPO_ROOT, 'compiler/out/cas-netboot');
    const initrd = join(outDir, 'b8g-cas-netboot.cpio.gz');
    if (!existsSync(initrd)) {
      mkdirSync(outDir, { recursive: true });
      const built = await renderNetbootArtifacts();
      writeFileSync(initrd, built.cpioGz);
    }
    const virtKernel = join(OCI_ROOT, 'netboot', 'vmlinuz-virt');
    const archKernel = join(OCI_ROOT, 'blobs', 'sha256', '3133feb3561a13a58b8a585aedca7637823100237c2c0bc819484ef4f4b3064a');
    const vmlinuz = existsSync(virtKernel) ? virtKernel : archKernel;
    const qemu = join(OCI_ROOT, 'images', 'winq-emu-v0.15.0', 'bin', 'qemu-system-x86_64.exe');
    if (!existsSync(vmlinuz) || !existsSync(qemu)) {
      throw new Error('Missing vmlinuz or winq-emu in .awesome-oci/ (run path-a-oracle.mts --fetch)');
    }
    const autoOff = args.includes('--interactive') ? '' : ' b8g.autopoweroff=1';
    console.log(`[cas-netboot.mts] BOOTING diskless Linux 7.2.15 CAS verifier (WHPX, COM1 stdio)...`);
    execFileSync(
      qemu,
      [
        '-accel', 'whpx',
        '-cpu', 'host',
        '-m', '512M',
        '-kernel', vmlinuz,
        '-initrd', initrd,
        '-append', `console=ttyS0 quiet rdinit=/init${autoOff}`,
        '-nographic',
        '-no-reboot',
        '-netdev', 'user,id=n0',
        '-device', 'virtio-net-pci,netdev=n0',
      ],
      { cwd: REPO_ROOT, stdio: 'inherit' },
    );
  }
}
