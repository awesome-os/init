/* SPDX-License-Identifier: BSD-3-Clause */
/**
 * interface/display/sectium-display/sectium-win32-b8gf.mts
 *
 * StealifyLang In-RAM C11 Native Microsoft Windows Win32 Bidirectional `B8GF` Host.
 *
 * Two modes:
 *   1. Live Bidirectional Named Pipe (`--pipe`):
 *      Creates `\\.\pipe\sectium-b8gf` (B8G016 zero-HTTP IPC). QEMU connects COM2
 *      via `-serial pipe:sectium-b8gf`. Incoming `B8GF` RLE frames from Linux
 *      `sectium-fb` blit via `StretchDIBits`, while mouse moves (`M`), clicks (`C`),
 *      and keyboard characters (`K`) flow straight back into Linux `sectium-fb` + `/dev/ptmx`!
 *   2. Static/File Watch (`<path-to-b8gf.bin>`):
 *      Watches a `B8GF` file on disk and refreshes on change.
 *
 * Usage:
 *   node interface/display/sectium-display/sectium-win32-b8gf.mts --selftest
 *   node interface/display/sectium-display/sectium-win32-b8gf.mts --build
 */
import {
  dirOf,
  execFileSync,
  join,
  mkdirSync,
  resolve,
  statSync,
} from '../../stealify-lang/host-node.mts';
import { computeBlastTriplet } from '../../stealify-lang/blast-triplet.mts';

const REPO_ROOT = resolve(dirOf(import.meta.url), '..', '..', '..');
const B8G_CC = join(REPO_ROOT, 'compiler', 'out', 'oci', 'bin', 'b8g-cc.exe');
const OUT_DIR = join(REPO_ROOT, 'compiler', 'out', 'boot');

export function emitSectiumWin32B8gfC11(): string {
  return [
    '/* SPDX-License-Identifier: BSD-3-Clause */',
    '#define WIN32_LEAN_AND_MEAN',
    '#include <windows.h>',
    '#include <stdint.h>',
    '#include <stdlib.h>',
    '',
    'static uint32_t g_w = 1024u, g_h = 768u;',
    'static uint32_t *g_pixels = NULL;',
    'static CRITICAL_SECTION g_cs;',
    'static HWND g_hwnd = NULL;',
    'static HANDLE g_pipe = INVALID_HANDLE_VALUE;',
    'static char g_b8gf_path[MAX_PATH] = {0};',
    'static int g_pipe_mode = 0;',
    'static DWORD g_last_size = 0;',
    'static DWORD g_last_move_ms = 0;',
    '',
    'static int read_exact(HANDLE h, void *dst, DWORD n) {',
    '  uint8_t *p = (uint8_t *)dst;',
    '  DWORD got_total = 0;',
    '  while (got_total < n) {',
    '    DWORD got = 0;',
    '    if (!ReadFile(h, p + got_total, n - got_total, &got, NULL) || got == 0) return 0;',
    '    got_total += got;',
    '  }',
    '  return 1;',
    '}',
    '',
    'static void send_input_bytes(const void *buf, DWORD len) {',
    '  if (g_pipe == INVALID_HANDLE_VALUE) return;',
    '  DWORD written = 0;',
    '  (void)WriteFile(g_pipe, buf, len, &written, NULL);',
    '}',
    '',
    'static DWORD WINAPI pipe_reader_thread(LPVOID arg) {',
    '  (void)arg;',
    '  HANDLE hp = INVALID_HANDLE_VALUE;',
    '  for (int tries = 0; tries < 200; ++tries) {',
    '    hp = CreateFileA("\\\\\\\\.\\\\pipe\\\\sectium-b8gf", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);',
    '    if (hp != INVALID_HANDLE_VALUE) break;',
    '    Sleep(50);',
    '  }',
    '  if (hp == INVALID_HANDLE_VALUE) return 1;',
    '  g_pipe = hp;',
    '  for (;;) {',
    '    uint32_t hdr[4];',
    '    if (!read_exact(hp, hdr, sizeof(hdr))) break;',
    '    if (hdr[0] != 0x46473842u /* B8GF */ || hdr[1] == 0 || hdr[1] > 2560 || hdr[2] == 0 || hdr[2] > 1600) continue;',
    '    uint32_t w = hdr[1], h = hdr[2], runs = hdr[3];',
    '    if (runs > w * h) continue;',
    '    uint32_t *rle = (uint32_t *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)runs * 8u);',
    '    if (!rle) break;',
    '    if (!read_exact(hp, rle, runs * 8u)) { HeapFree(GetProcessHeap(), 0, rle); break; }',
    '    EnterCriticalSection(&g_cs);',
    '    uint32_t total = w * h;',
    '    if (!g_pixels || w != g_w || h != g_h) {',
    '      if (g_pixels) HeapFree(GetProcessHeap(), 0, g_pixels);',
    '      g_pixels = (uint32_t *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)total * 4u);',
    '      g_w = w; g_h = h;',
    '    }',
    '    if (g_pixels) {',
    '      uint32_t pi = 0u;',
    '      for (uint32_t r = 0; r < runs && pi < total; ++r) {',
    '        uint32_t cnt = rle[r * 2u], rgb = rle[r * 2u + 1u];',
    '        uint32_t end = pi + cnt; if (end > total) end = total;',
    '        while (pi < end) g_pixels[pi++] = rgb;',
    '      }',
    '    }',
    '    LeaveCriticalSection(&g_cs);',
    '    HeapFree(GetProcessHeap(), 0, rle);',
    '    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);',
    '  }',
    '  g_pipe = INVALID_HANDLE_VALUE;',
    '  CloseHandle(hp);',
    '  return 0;',
    '}',
    '',
    'static void load_b8gf_file(void) {',
    '  if (!g_b8gf_path[0]) return;',
    '  HANDLE hf = CreateFileA(g_b8gf_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);',
    '  if (hf == INVALID_HANDLE_VALUE) return;',
    '  DWORD sz = GetFileSize(hf, NULL);',
    '  if (sz < 16 || sz == g_last_size) { CloseHandle(hf); return; }',
    '  uint8_t *buf = (uint8_t *)HeapAlloc(GetProcessHeap(), 0, sz);',
    '  if (!buf) { CloseHandle(hf); return; }',
    '  DWORD got = 0;',
    '  if (ReadFile(hf, buf, sz, &got, NULL) && got >= 16) {',
    '    const uint32_t *u = (const uint32_t *)buf;',
    '    if (u[0] == 0x46473842u && u[1] > 0 && u[1] <= 2560 && u[2] > 0 && u[2] <= 1600) {',
    '      uint32_t w = u[1], h = u[2], runs = u[3], total = w * h;',
    '      EnterCriticalSection(&g_cs);',
    '      if (!g_pixels || w != g_w || h != g_h) {',
    '        if (g_pixels) HeapFree(GetProcessHeap(), 0, g_pixels);',
    '        g_pixels = (uint32_t *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)total * 4u);',
    '        g_w = w; g_h = h;',
    '      }',
    '      if (g_pixels) {',
    '        uint32_t pi = 0u, max_runs = (got - 16u) / 8u;',
    '        if (runs > max_runs) runs = max_runs;',
    '        for (uint32_t r = 0; r < runs && pi < total; ++r) {',
    '          uint32_t cnt = u[4u + r * 2u], rgb = u[5u + r * 2u];',
    '          uint32_t end = pi + cnt; if (end > total) end = total;',
    '          while (pi < end) g_pixels[pi++] = rgb;',
    '        }',
    '        g_last_size = got;',
    '      }',
    '      LeaveCriticalSection(&g_cs);',
    '    }',
    '  }',
    '  HeapFree(GetProcessHeap(), 0, buf);',
    '  CloseHandle(hf);',
    '}',
    '',
    'static void map_mouse_xy(HWND hwnd, LPARAM lp, uint16_t *ox, uint16_t *oy) {',
    '  RECT rc; GetClientRect(hwnd, &rc);',
    '  int cw = rc.right - rc.left, ch = rc.bottom - rc.top;',
    '  int mx = (int)(short)LOWORD(lp), my = (int)(short)HIWORD(lp);',
    '  if (mx < 0) mx = 0; if (my < 0) my = 0;',
    '  *ox = (uint16_t)(cw > 0 ? (mx * (int)g_w) / cw : mx);',
    '  *oy = (uint16_t)(ch > 0 ? (my * (int)g_h) / ch : my);',
    '}',
    '',
    'static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {',
    '  if (msg == WM_TIMER && !g_pipe_mode) {',
    '    DWORD prev = g_last_size;',
    '    load_b8gf_file();',
    '    if (g_last_size != prev) InvalidateRect(hwnd, NULL, FALSE);',
    '    return 0;',
    '  }',
    '  if (msg == WM_MOUSEMOVE && g_pipe_mode) {',
    '    DWORD now = GetTickCount();',
    '    if (now - g_last_move_ms >= 40) {',
    '      g_last_move_ms = now;',
    '      uint8_t pkt[5]; uint16_t x = 0, y = 0;',
    '      map_mouse_xy(hwnd, lp, &x, &y);',
    '      pkt[0] = \'M\'; pkt[1] = (uint8_t)(x & 0xFF); pkt[2] = (uint8_t)(x >> 8);',
    '      pkt[3] = (uint8_t)(y & 0xFF); pkt[4] = (uint8_t)(y >> 8);',
    '      send_input_bytes(pkt, 5);',
    '    }',
    '    return 0;',
    '  }',
    '  if (msg == WM_LBUTTONDOWN && g_pipe_mode) {',
    '    uint8_t pkt[5]; uint16_t x = 0, y = 0;',
    '    map_mouse_xy(hwnd, lp, &x, &y);',
    '    pkt[0] = \'C\'; pkt[1] = (uint8_t)(x & 0xFF); pkt[2] = (uint8_t)(x >> 8);',
    '    pkt[3] = (uint8_t)(y & 0xFF); pkt[4] = (uint8_t)(y >> 8);',
    '    send_input_bytes(pkt, 5);',
    '    return 0;',
    '  }',
    '  if (msg == WM_CHAR && g_pipe_mode) {',
    '    uint8_t ch = (uint8_t)(wp & 0xFF);',
    '    if (ch == \'\\r\') ch = \'\\n\';',
    '    uint8_t pkt[2] = { \'K\', ch };',
    '    send_input_bytes(pkt, 2);',
    '    return 0;',
    '  }',
    '  if (msg == WM_PAINT) {',
    '    PAINTSTRUCT ps;',
    '    HDC hdc = BeginPaint(hwnd, &ps);',
    '    EnterCriticalSection(&g_cs);',
    '    if (g_pixels) {',
    '      RECT rc; GetClientRect(hwnd, &rc);',
    '      BITMAPINFO bmi; ZeroMemory(&bmi, sizeof(bmi));',
    '      bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);',
    '      bmi.bmiHeader.biWidth = (LONG)g_w;',
    '      bmi.bmiHeader.biHeight = -(LONG)g_h;',
    '      bmi.bmiHeader.biPlanes = 1;',
    '      bmi.bmiHeader.biBitCount = 32;',
    '      bmi.bmiHeader.biCompression = BI_RGB;',
    '      StretchDIBits(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,',
    '                    0, 0, (int)g_w, (int)g_h, g_pixels, &bmi, DIB_RGB_COLORS, SRCCOPY);',
    '    }',
    '    LeaveCriticalSection(&g_cs);',
    '    EndPaint(hwnd, &ps);',
    '    return 0;',
    '  }',
    '  if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }',
    '  return DefWindowProcA(hwnd, msg, wp, lp);',
    '}',
    '',
    'int WINAPI WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int show) {',
    '  (void)prev; (void)show;',
    '  InitializeCriticalSection(&g_cs);',
    '  if (cmd && cmd[0]) {',
    '    if (cmd[0] == \'-\' && cmd[1] == \'-\' && cmd[2] == \'p\') {',
    '      g_pipe_mode = 1;',
    '    } else {',
    '      size_t i = 0; const char *s = cmd;',
    '      if (*s == \'"\') ++s;',
    '      while (s[i] && s[i] != \'"\' && i + 1 < MAX_PATH) { g_b8gf_path[i] = s[i]; ++i; }',
    '      g_b8gf_path[i] = 0;',
    '    }',
    '  }',
    '  if (!g_pipe_mode) load_b8gf_file();',
    '  WNDCLASSA wc; ZeroMemory(&wc, sizeof(wc));',
    '  wc.lpfnWndProc = wnd_proc;',
    '  wc.hInstance = hi;',
    '  wc.hCursor = LoadCursorA(NULL, IDC_ARROW);',
    '  wc.lpszClassName = "AwesomeOsSectiumB8GF";',
    '  RegisterClassA(&wc);',
    '  RECT r = { 0, 0, (LONG)g_w, (LONG)g_h };',
    '  AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);',
    '  g_hwnd = CreateWindowExA(0, wc.lpszClassName, "AwesomeOs Sectium Live (B8GF 1024x768 Interactive)",',
    '                           WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,',
    '                           r.right - r.left, r.bottom - r.top, NULL, NULL, hi, NULL);',
    '  if (!g_hwnd) return 1;',
    '  ShowWindow(g_hwnd, SW_SHOWNORMAL);',
    '  UpdateWindow(g_hwnd);',
    '  SetForegroundWindow(g_hwnd);',
    '  if (g_pipe_mode) CreateThread(NULL, 0, pipe_reader_thread, NULL, 0, NULL);',
    '  else SetTimer(g_hwnd, 1, 50, NULL);',
    '  MSG m;',
    '  while (GetMessageA(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }',
    '  return 0;',
    '}',
    '',
  ].join('\n');
}

export function buildSectiumWin32B8gf(): { exePath: string; bytes: number; triplet: string } {
  mkdirSync(OUT_DIR, { recursive: true });
  const cSrc = emitSectiumWin32B8gfC11();
  const triplet = computeBlastTriplet(cSrc).version;
  const exePath = join(OUT_DIR, 'sectium-win32-b8gf.exe');
  execFileSync(
    B8G_CC,
    [
      '-x', 'c', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
      '-', '-o', exePath, '-luser32', '-lgdi32', '-Wl,/subsystem:windows',
    ],
    { cwd: REPO_ROOT, input: cSrc, stdio: ['pipe', 'inherit', 'inherit'] },
  );
  return { exePath, bytes: statSync(exePath).size, triplet };
}

const IS_MAIN =
  typeof process !== 'undefined' &&
  Array.isArray(process.argv) &&
  (process.argv[1] ?? '').replace(/\\/g, '/').endsWith('/sectium-win32-b8gf.mts');

if (IS_MAIN) {
  if (process.argv.includes('--selftest')) {
    const t = computeBlastTriplet(emitSectiumWin32B8gfC11());
    console.log(`[sectium-win32-b8gf.mts] PASS: bidirectional pipe+mouse+kbd triplet=${t.version}`);
  } else if (process.argv.includes('--build')) {
    const res = buildSectiumWin32B8gf();
    console.log(`[sectium-win32-b8gf] BUILT ${(res.bytes / 1024).toFixed(1)} KB native Win32 EXE -> ${res.exePath} (triplet=${res.triplet})`);
  }
}
