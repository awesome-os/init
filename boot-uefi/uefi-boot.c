/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kernel/boot/uefi-boot.c - Bare-Metal UEFI x86_64 Boot Adapter (`BOOTX64.EFI`).
 *
 * Pure freestanding C11 (0 libc, 0 GNU-EFI SDK, 0 Linux). Loads `\INIT.B8G`
 * from the EFI System Partition and delegates to shared `kernel/boot/b8g-boot.h`.
 */
#include "b8g-boot.h"
#include "b8g-fb.h"

int _fltused = 0;

/* Minimal UEFI 2.x x86_64 ABI Definitions (0 external SDK headers) */
typedef uint64_t EFI_STATUS;
typedef void *EFI_HANDLE;
typedef void *EFI_EVENT;
typedef uint16_t CHAR16;

typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } EFI_GUID;
typedef struct { uint64_t Signature; uint32_t Revision, HeaderSize, CRC32, Reserved; } EFI_TABLE_HEADER;
typedef struct { uint16_t ScanCode; CHAR16 UnicodeChar; } EFI_INPUT_KEY;

typedef struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
  EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, bool);
  EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, CHAR16 *);
  void *TestString, *QueryMode, *SetMode, *SetAttribute;
  EFI_STATUS (*ClearScreen)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *);
};

typedef struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
  EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, bool);
  EFI_STATUS (*ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, EFI_INPUT_KEY *);
  EFI_EVENT WaitForKey;
};

typedef struct _EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct _EFI_FILE_PROTOCOL {
  uint64_t Revision;
  EFI_STATUS (*Open)(EFI_FILE_PROTOCOL *, EFI_FILE_PROTOCOL **, CHAR16 *, uint64_t, uint64_t);
  EFI_STATUS (*Close)(EFI_FILE_PROTOCOL *);
  void *Delete;
  EFI_STATUS (*Read)(EFI_FILE_PROTOCOL *, uint64_t *, void *);
};

typedef struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;
struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
  uint64_t Revision;
  EFI_STATUS (*OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *, EFI_FILE_PROTOCOL **);
};

typedef struct {
  uint32_t Revision;
  EFI_HANDLE ParentHandle;
  void *SystemTable;
  EFI_HANDLE DeviceHandle;
} EFI_LOADED_IMAGE_PROTOCOL;

typedef struct {
  uint32_t RedMask;
  uint32_t GreenMask;
  uint32_t BlueMask;
  uint32_t ReservedMask;
} EFI_PIXEL_BITMASK;

typedef struct {
  uint32_t Version;
  uint32_t HorizontalResolution;
  uint32_t VerticalResolution;
  uint32_t PixelFormat;
  EFI_PIXEL_BITMASK PixelInformation;
  uint32_t PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
  uint32_t MaxMode;
  uint32_t Mode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
  uint64_t SizeOfInfo;
  uint64_t FrameBufferBase;
  uint64_t FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct _EFI_GRAPHICS_OUTPUT_PROTOCOL EFI_GRAPHICS_OUTPUT_PROTOCOL;
struct _EFI_GRAPHICS_OUTPUT_PROTOCOL {
  void *QueryMode;
  void *SetMode;
  EFI_STATUS (*Blt)(EFI_GRAPHICS_OUTPUT_PROTOCOL *, void *, uint32_t,
                    uint64_t, uint64_t, uint64_t, uint64_t,
                    uint64_t, uint64_t, uint64_t);
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
};

typedef struct {
  EFI_TABLE_HEADER Hdr;
  void *RaiseTPL, *RestoreTPL;
  void *AllocatePages, *FreePages, *GetMemoryMap;
  EFI_STATUS (*AllocatePool)(uint32_t, uint64_t, void **);
  EFI_STATUS (*FreePool)(void *);
  void *CreateEvent, *SetTimer;
  EFI_STATUS (*WaitForEvent)(uint64_t, EFI_EVENT *, uint64_t *);
  void *SignalEvent, *CloseEvent, *CheckEvent;
  void *InstallProtocolInterface, *ReinstallProtocolInterface, *UninstallProtocolInterface;
  EFI_STATUS (*HandleProtocol)(EFI_HANDLE, EFI_GUID *, void **);
  void *Reserved, *RegisterProtocolNotify, *LocateHandle, *LocateDevicePath;
  void *InstallConfigurationTable;
  void *LoadImage, *StartImage, *Exit, *UnloadImage, *ExitBootServices;
  void *GetNextMonotonicCount, *Stall;
  EFI_STATUS (*SetWatchdogTimer)(uint64_t, uint64_t, uint64_t, CHAR16 *);
  void *ConnectController, *DisconnectController;
  void *OpenProtocol, *CloseProtocol, *OpenProtocolInformation;
  void *ProtocolsPerHandle, *LocateHandleBuffer;
  EFI_STATUS (*LocateProtocol)(EFI_GUID *, void *, void **);
} EFI_BOOT_SERVICES;

typedef struct {
  EFI_TABLE_HEADER Hdr;
  CHAR16 *FirmwareVendor;
  uint32_t FirmwareRevision;
  EFI_HANDLE ConsoleInHandle;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;
  EFI_HANDLE ConsoleOutHandle;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
  EFI_HANDLE StandardErrorHandle;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
  void *RuntimeServices;
  EFI_BOOT_SERVICES *BootServices;
} EFI_SYSTEM_TABLE;

static b8g_fb_t g_fb;
static bool g_fb_ready = false;
static EFI_GRAPHICS_OUTPUT_PROTOCOL *g_gop = NULL;

static void uefi_fb_flush(void) {
  if (!g_fb_ready || !g_gop || !g_gop->Blt) return;
  /* EfiBltVideoToVideo = 3: self-blit fence forces Hyper-V VMBus synthetic video flush. */
  (void)g_gop->Blt(g_gop, NULL, 3u, 0u, 0u, 0u, 0u, g_fb.width, g_fb.height, 0u);
}

static void uefi_print_cb(void *ctx, const char *ascii) {
  if (!ascii) return;
  if (g_fb_ready) {
    b8g_fb_write(&g_fb, ascii);
    uefi_fb_flush();
    return;
  }
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *con = (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *)ctx;
  if (!con) return;
  CHAR16 buf[128];
  size_t pos = 0u;
  while (ascii[pos] != '\0') {
    size_t i = 0u;
    for (; ascii[pos] != '\0' && i + 1u < 128u; ++i, ++pos) {
      buf[i] = (CHAR16)(unsigned char)ascii[pos];
    }
    buf[i] = 0;
    con->OutputString(con, buf);
  }
}

static bool uefi_gop_init_fb(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop) {
  if (!gop || !gop->Mode || !gop->Mode->Info || gop->Mode->FrameBufferBase == 0u) return false;
  const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
  if (info->PixelFormat == 3u) return false; /* PixelBltOnly */
  uint32_t w = info->HorizontalResolution;
  uint32_t h = info->VerticalResolution;
  uint32_t stride = info->PixelsPerScanLine ? info->PixelsPerScanLine : w;
  if (w == 0u || h == 0u || stride < w) return false;
  uint64_t need = (uint64_t)h * (uint64_t)stride * 4u;
  if (gop->Mode->FrameBufferSize != 0u && need > gop->Mode->FrameBufferSize) return false;
  b8g_fb_init(&g_fb, (volatile uint32_t *)(uintptr_t)gop->Mode->FrameBufferBase,
              w, h, stride, info->PixelFormat);
  return true;
}

EFI_STATUS efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *con = SystemTable->ConOut;
  /* Disable the default 5-minute UEFI Boot Services watchdog timer so idle VMs never blank/reset. */
  if (SystemTable->BootServices && SystemTable->BootServices->SetWatchdogTimer) {
    (void)SystemTable->BootServices->SetWatchdogTimer(0u, 0u, 0u, NULL);
  }

  EFI_GUID gLoadedImg = { 0x5B1B31A1u, 0x9562u, 0x11D2u, { 0x8Eu, 0x3Fu, 0x00u, 0xA0u, 0xC9u, 0x69u, 0x72u, 0x3Bu } };
  EFI_GUID gSimpleFs  = { 0x0964E5B22u, 0x6459u, 0x11D2u, { 0x8Eu, 0x39u, 0x00u, 0xA0u, 0xC9u, 0x69u, 0x72u, 0x3Bu } };
  EFI_GUID gGop       = { 0x9042A9DEu, 0x23DCu, 0x4A38u, { 0x96u, 0xFBu, 0x7Au, 0xDEu, 0xD0u, 0x80u, 0x51u, 0x6Au } };
  EFI_LOADED_IMAGE_PROTOCOL *lip = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
  EFI_FILE_PROTOCOL *root = NULL, *f = NULL;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
  (void)SystemTable->BootServices->LocateProtocol(&gGop, NULL, (void **)&gop);
  g_gop = gop;

  g_fb_ready = uefi_gop_init_fb(gop);
  if (g_fb_ready) uefi_fb_flush();
  else con->ClearScreen(con);

  uint64_t vol_len = 0u;
  const uint8_t *vol_ptr = NULL;
  if (SystemTable->BootServices->HandleProtocol(ImageHandle, &gLoadedImg, (void **)&lip) == 0 &&
      SystemTable->BootServices->HandleProtocol(lip->DeviceHandle, &gSimpleFs, (void **)&sfs) == 0 &&
      sfs->OpenVolume(sfs, &root) == 0) {
    CHAR16 fname[10] = { 'I','N','I','T','.','B','8','G', 0 };
    if (root->Open(root, &f, fname, 1u, 0u) == 0) {
      vol_len = sizeof(g_b8g_vol_buf);
      if (f->Read(f, &vol_len, g_b8g_vol_buf) == 0) vol_ptr = g_b8g_vol_buf;
      f->Close(f);
    }
    root->Close(root);
  }

  bool ok = b8g_boot_run("Bare-Metal UEFI x86_64", "\r\n", uefi_print_cb, con,
                         vol_ptr, vol_len, "\\INIT.B8G");
  if (g_fb_ready) {
    b8g_fb_status_bar(&g_fb, ok);
    uefi_fb_flush();
  }

  uefi_print_cb(con, "\r\n[r] re-boot \\INIT.B8G  [l] b8g-ls \\INIT.B8G  [c] clear  [q] exit\r\n> ");
  if (SystemTable->ConIn && SystemTable->ConIn->Reset) {
    (void)SystemTable->ConIn->Reset(SystemTable->ConIn, false);
  }
  for (;;) {
    if (g_fb_ready) {
      b8g_fb_draw_cursor(&g_fb, true);
      uefi_fb_flush();
    }
    uint64_t idx = 0;
    SystemTable->BootServices->WaitForEvent(1u, &SystemTable->ConIn->WaitForKey, &idx);
    EFI_INPUT_KEY key;
    if (SystemTable->ConIn->ReadKeyStroke(SystemTable->ConIn, &key) != 0) continue;
    if (g_fb_ready) b8g_fb_draw_cursor(&g_fb, false);

    if (key.ScanCode == 0x17u || key.UnicodeChar == 27u ||
        key.UnicodeChar == 'q' || key.UnicodeChar == 'Q') {
      uefi_print_cb(con, "q\r\n");
      break;
    }
    if (key.UnicodeChar == 'l' || key.UnicodeChar == 'L') {
      uefi_print_cb(con, "l\r\n");
      (void)b8g_boot_ls("\r\n", uefi_print_cb, con, vol_ptr, vol_len);
      uefi_print_cb(con, "\r\n> ");
    } else if (key.UnicodeChar == 'c' || key.UnicodeChar == 'C') {
      if (g_fb_ready) {
        b8g_fb_clear(&g_fb);
        b8g_fb_status_bar(&g_fb, ok);
        uefi_fb_flush();
      } else {
        con->ClearScreen(con);
      }
      uefi_print_cb(con, "\r\n[r] re-boot \\INIT.B8G  [l] b8g-ls \\INIT.B8G  [c] clear  [q] exit\r\n> ");
    } else if (key.UnicodeChar == 'r' || key.UnicodeChar == 'R') {
      if (g_fb_ready) {
        b8g_fb_clear(&g_fb);
        uefi_fb_flush();
      } else {
        con->ClearScreen(con);
      }
      ok = b8g_boot_run("Bare-Metal UEFI x86_64", "\r\n", uefi_print_cb, con,
                        vol_ptr, vol_len, "\\INIT.B8G");
      if (g_fb_ready) {
        b8g_fb_status_bar(&g_fb, ok);
        uefi_fb_flush();
      }
      uefi_print_cb(con, "\r\n[r] re-boot \\INIT.B8G  [l] b8g-ls \\INIT.B8G  [c] clear  [q] exit\r\n> ");
    } else if (key.UnicodeChar >= 32u && key.UnicodeChar < 127u) {
      char echo[2] = { (char)key.UnicodeChar, '\0' };
      uefi_print_cb(con, echo);
      uefi_print_cb(con, " ? (use r, l, c, q)\r\n> ");
    }
  }
  return 0;
}
