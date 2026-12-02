/* SPDX-License-Identifier: BSD-3-Clause */
/**
 * boot/boot-display-policy.mts — AwesomeOs Universal Boot-to-Display & Zero-SSH Remote HIL Policy (#101).
 *
 * Bulletproof 3-Line Rule:
 *   1. !exists(/sys/firmware/efi)                            -> tui + remote-hil (MBR / Legacy BIOS)
 *   2.  exists(/sys/firmware/efi) && (card0 || fb0 exists)   -> graphical-sectium (UEFI GOP / DRM)
 *   3.  exists(/sys/firmware/efi) && no card0 && no fb0      -> tui + remote-hil (Headless UEFI server)
 *
 * Zero-SSH Remote HIL Display:
 *   - Local VM / Host IPC (B8G016, 0 HTTP): \\.\pipe\sectium-b8gf, /dev/ttyS1, or AF_VSOCK
 *   - LAN / WAN / Cloud: sectium-cloud-control-plane mTLS
 *   - Pre-Network Rescue: local ttyS0 / tty0 TUI fallback
 */
import { existsSync } from 'node:fs';

export type BootDisplayDecision = 'graphical-sectium' | 'tui-with-remote-hil';
export type RemoteHilTransport = 'win32-pipe' | 'ttyS1-b8gf' | 'af-vsock' | 'sectium-cp-mtls';

export interface BootDisplayProbe {
  readonly hasUefi: boolean;
  readonly hasDrmCard0: boolean;
  readonly hasFb0: boolean;
  readonly hasNetwork: boolean;
}

export interface BootDisplayPlan {
  readonly firmware: 'uefi' | 'mbr-bios';
  readonly decision: BootDisplayDecision;
  readonly reason: string;
  readonly remoteHilEnabled: true;
  readonly remoteHilTransport: RemoteHilTransport;
  readonly preNetworkRescueTty: '/dev/ttyS0';
  readonly sshRequired: false;
}

export function resolveBootDisplayPlan(probe: BootDisplayProbe): BootDisplayPlan {
  const firmware = probe.hasUefi ? 'uefi' : 'mbr-bios';
  const transport: RemoteHilTransport = probe.hasNetwork ? 'sectium-cp-mtls' : 'ttyS1-b8gf';

  if (!probe.hasUefi) {
    return {
      firmware,
      decision: 'tui-with-remote-hil',
      reason: 'MBR/Legacy BIOS (!/sys/firmware/efi) -> TUI setup + zero-SSH Remote HIL Display',
      remoteHilEnabled: true,
      remoteHilTransport: transport,
      preNetworkRescueTty: '/dev/ttyS0',
      sshRequired: false,
    };
  }
  if (probe.hasDrmCard0 || probe.hasFb0) {
    return {
      firmware,
      decision: 'graphical-sectium',
      reason: 'UEFI GOP/DRM (/sys/firmware/efi + card0/fb0) -> Graphical Sectium Multi-Shell Greeter',
      remoteHilEnabled: true,
      remoteHilTransport: transport,
      preNetworkRescueTty: '/dev/ttyS0',
      sshRequired: false,
    };
  }
  return {
    firmware,
    decision: 'tui-with-remote-hil',
    reason: 'Headless UEFI server (/sys/firmware/efi, no card0/fb0) -> TUI fallback + zero-SSH Remote HIL Display',
    remoteHilEnabled: true,
    remoteHilTransport: transport,
    preNetworkRescueTty: '/dev/ttyS0',
    sshRequired: false,
  };
}

export function probeLocalHostDisplay(hasNetwork = true): BootDisplayPlan {
  return resolveBootDisplayPlan({
    hasUefi: existsSync('/sys/firmware/efi'),
    hasDrmCard0: existsSync('/dev/dri/card0'),
    hasFb0: existsSync('/dev/fb0'),
    hasNetwork,
  });
}

const IS_MAIN =
  typeof process !== 'undefined' &&
  Array.isArray(process.argv) &&
  (process.argv[1] ?? '').replace(/\\/g, '/').endsWith('/boot-display-policy.mts');

if (IS_MAIN && process.argv.includes('--selftest')) {
  const mbr = resolveBootDisplayPlan({ hasUefi: false, hasDrmCard0: false, hasFb0: false, hasNetwork: false });
  const uefiGop = resolveBootDisplayPlan({ hasUefi: true, hasDrmCard0: false, hasFb0: true, hasNetwork: true });
  const uefiHeadless = resolveBootDisplayPlan({ hasUefi: true, hasDrmCard0: false, hasFb0: false, hasNetwork: true });
  if (mbr.decision !== 'tui-with-remote-hil') throw new Error('MBR must default to tui-with-remote-hil');
  if (uefiGop.decision !== 'graphical-sectium') throw new Error('UEFI+fb0 must default to graphical-sectium');
  if (uefiHeadless.decision !== 'tui-with-remote-hil') throw new Error('Headless UEFI must fall back to tui-with-remote-hil');
  if (uefiHeadless.remoteHilTransport !== 'sectium-cp-mtls') throw new Error('Networked headless UEFI must use mTLS Remote HIL');
  console.log('[boot-display-policy.mts] PASS: 3-line MBR/UEFI/Headless + zero-SSH Remote HIL policy verified');
}
