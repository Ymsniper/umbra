# Requirements

Everything Umbra needs, why it needs it, and how to install it.

---

## At a glance

| Component | Needed for | Notes |
|-----------|-----------|-------|
| C++17 compiler, CMake ≥ 3.16 | building | GCC or Clang |
| Rust 1.95+ and Cargo | egui HUD, menu and sonar | CMake builds the locked crate in `overlay/` |
| OpenGL 3.3+ | Glow rendering and outline shader | use a composited display with an ARGB visual |
| libX11 | host window lookup, hotkeys | |
| XShape | click-through | required at runtime by x11rb |
| pthreads | reader thread | part of glibc |
| Kernel headers | the optional kernel module | toolchain is auto-detected |
| X11 or XWayland | running | pure Wayland will not work (see below) |
| Proton / Wine | running the game | game in Windowed mode, not Fullscreen |

---

## Install

### Arch, CachyOS, EndeavourOS

```bash
sudo pacman -S --needed base-devel cmake rust libx11 libxkbcommon-x11
```

### Ubuntu 24.04+, Debian 13+

```bash
sudo apt install build-essential cmake cargo rustc libx11-dev libxkbcommon-x11-0
```

### Fedora

```bash
sudo dnf install gcc-c++ cmake cargo rust libX11-devel libxkbcommon-x11
```

Check `rustc --version` before building. Use a current stable toolchain if
your distro ships an older version. Cargo downloads dependencies on the first build.

---

## Kernel module (optional)

The tool runs without it. It provides `ptrace_scope`-independent memory reads and
mouse injection through the real pointer instead of a virtual uinput device.

You need headers for the kernel you are **currently running**:

```bash
# Arch / CachyOS
sudo pacman -S --needed linux-headers        # or linux-cachyos-headers, etc.

# Ubuntu / Debian
sudo apt install linux-headers-$(uname -r)

# Fedora
sudo dnf install kernel-devel-$(uname -r)
```

Then:

```bash
cd kmod && make
sudo insmod suite_kmod.ko
```

### Compiler must match the kernel, handled automatically

A module has to be built with the same toolchain as the kernel it loads into.
Most distributions use GCC; CachyOS and some others build with clang, which
needs `LLVM=1`.

You do not have to know which. The kernel records the compiler it was built with
in its own `.config` (`CONFIG_CC_IS_CLANG`), and the Makefile reads it, so plain
`make` is right either way. It prints what it chose:

```
  kernel   7.1.2-3-cachyos
  toolchain clang (LLVM=1)
```

Override with `make LLVM=0` or `make LLVM=1` if the detection is ever wrong.

If the headers are missing, the build stops with the install command for your
distribution rather than the kernel build system's rather opaque error.

### Secure Boot

An unsigned module will not load with Secure Boot enabled. Either sign it, or
disable Secure Boot, or skip the module; the tool falls back to
`process_vm_readv` on its own.

---

## Runtime

### X11 is required

The overlay uses **XShape** for click-through and **XQueryPointer/XQueryKeymap**
for global hotkeys. Wayland has no equivalent that an external process may use:
it deliberately forbids one client positioning itself over another or reading
global input. This is a design decision in Wayland, not a missing feature.

| Session | Works |
|---------|-------|
| Native X11, any desktop (GNOME, KDE, XFCE, i3, …) | yes |
| Wayland **with XWayland** (KDE Plasma, GNOME, Hyprland, …) | yes |
| Wayland with no XWayland | no |

On Hyprland or another Wayland compositor, launch `./run.sh` from your
desktop session. It selects X11 for its own processes and uses the `DISPLAY`
assigned by XWayland. Do not hard-code `:0`. Native Wayland without XWayland
is not supported.

Nothing here is tied to a particular desktop environment. KDE Plasma is what it
was developed on, nothing more.

### Client window

The overlay stays transparent until it matches the client window on the same
X11 display. After attachment it follows moves and resizes. Hyprland supports
composited fullscreen windows. Use windowed mode if fullscreen bypasses the
compositor.

### Fonts

Text labels look for DejaVu, Noto, then Liberation, in both Arch and
Debian-style paths. If none are present the tool still runs, just without text:

```bash
sudo pacman -S ttf-dejavu        # Arch
sudo apt install fonts-dejavu    # Debian/Ubuntu
```

### Memory access without the kernel module

`process_vm_readv` is subject to `ptrace_scope`. If reads fail, either load the
kernel module, or run the tool as root, or lower the restriction:

```bash
sudo sysctl kernel.yama.ptrace_scope=0     # until reboot
```

The kernel module is the better answer; it avoids loosening this system-wide.

---

## Verifying

```bash
cmake --version                          # >= 3.16
rustc --version                          # >= 1.95
ls /lib/modules/$(uname -r)/build        # kernel headers, for the module
echo "$XDG_SESSION_TYPE"                 # x11, or wayland (then use XWayland)
```

Run `./run.sh --overlay-test` on a machine with Lua, Xvfb, xauth, Mesa software
rendering and X11/Xext/XTest development headers to test the overlay in isolation.
