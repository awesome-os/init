# `awesome-os/init`

> **Universal AwesomeOs Boot & PID-1 Handoff Layer** — brings up `B8G_ARENA_V1`, `awesome-oci`, and hands off cleanly to [`awesome-os/desktop`](https://github.com/awesome-os/desktop) (or TUI + zero-SSH Remote HIL) across every host target.

## Targets

| Directory | Target Host | Highlights |
| :--- | :--- | :--- |
| [`pid1/`](./pid1/) | Universal PID-1 | `lo-init.mts` supervisor + 3-line MBR/UEFI/Headless + zero-SSH Remote HIL policy (`boot-display-policy.mts`). |
| [`boot-uefi/`](./boot-uefi/) | Bare-Metal UEFI / Hyper-V Gen 2 / Proxmox | `uefi-boot.c` (`31 KB` freestanding PE32+ `BOOTX64.EFI`) + `< 25 MB` FAT32 ESP builder (`awesome-os-iso.mts`). |
| [`boot-legacy/`](./boot-legacy/) | Legacy BIOS / MBR / SeaBIOS | `linux-boot.c` + `awesome-os-boot.mts` (TUI + Remote HIL default, optional VESA framebuffer). |
| [`boot-net/`](./boot-net/) | Diskless PXE / iPXE / Cloud | `cas-netboot.mts` (`0.587 s` RAM boot pulling `BlastTriplet` units directly from `awesome-os/awesome-oci`). |
| [`boot-win/`](./boot-win/) | Windows 11 Desktop | `lo --bus` VirtIO MMIO v2 + WHP + `win-omarchy.mts` + native Win32 bidirectional `B8GF` display (`sectium-win32-b8gf.mts`). |
| [`boot-libcontainer/`](./boot-libcontainer/) | Minimal OCI / libcontainer | `FROM scratch` / Ubuntu-Core-style minimal container root (`container-init.json`). |
| [`boot-wasm/`](./boot-wasm/) | Browser / WASI | `web-boot.c` + `b8g-lo-wasi.mts` (`wasm32-wasi` entry). |

## 4-Layer Architecture
1. **`stealify/{stealify,lang,b8g}`** — Universal Runtime, Language & Split-Sidecar Build/ABI Engine
2. **`awesome-os/init`** *(this repo)* — Universal Boot & PID-1 Entry across all 6 targets
3. **`awesome-os/desktop`** — Universal Display (`sectium-fb`, Remote HIL, 6 pluggable shells)
4. **`awesome-os/awesome-os`** — Declarative Release Builder assembling all targets into images, binaries, and WASM
