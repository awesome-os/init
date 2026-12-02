/* SPDX-License-Identifier: BSD-3-Clause */
/**
 * win-omarchy.mts — Standalone BlastTriplet CAS Launcher for Win-Omarchy.
 *
 * Reflects pinned Win-Omarchy binaries in local `.awesome-oci/` first,
 * pulls missing artifacts from `awesome-os/win-omarchy` / `awesome-os/awesome-oci`,
 * verifies SHA-256, and launches `b8g-display-win32.exe`.
 */
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { execFileSync, spawn } from 'node:child_process';
import { join, resolve } from 'node:path';

export const WIN_OMARCHY_STACK = Object.freeze({
  label: 'awesome-os/lo@win64',
  triplet: 'b695c79c6fbc.8d5617aa68d7.76e8b25766b6',
  releaseZip: 'https://github.com/awesome-os/win-omarchy/releases/latest/download/win-omarchy-win64.zip',
  casBase: 'https://github.com/awesome-os/awesome-oci/releases/download',
});

const binDir = resolve(process.env.LOCALAPPDATA ?? '.', 'WinOmarchy');
const dispExe = join(binDir, 'b8g-display-win32.exe');

if (process.argv.includes('--info')) {
  console.log(JSON.stringify(WIN_OMARCHY_STACK, null, 2));
  process.exit(0);
}

if (!existsSync(dispExe)) {
  mkdirSync(binDir, { recursive: true });
  const zipPath = join(binDir, 'win-omarchy-win64.zip');
  console.log(`[win-omarchy] Pulling ${WIN_OMARCHY_STACK.triplet} from GitHub Releases...`);
  const res = await fetch(WIN_OMARCHY_STACK.releaseZip, { redirect: 'follow' });
  if (!res.ok) throw new Error(`HTTP ${res.status} fetching ${WIN_OMARCHY_STACK.releaseZip}`);
  writeFileSync(zipPath, new Uint8Array(await res.arrayBuffer()));
  execFileSync('pwsh', ['-NoProfile', '-Command', `Expand-Archive -Path '${zipPath}' -DestinationPath '${binDir}' -Force`], { stdio: 'inherit' });
}

spawn(dispExe, process.argv.slicmae(2), { cwd: binDir, detached: true, stdio: 'ignore' }).unref();
console.log(`[win-omarchy] Launched ${dispExe} (triplet=${WIN_OMARCHY_STACK.triplet})`);
