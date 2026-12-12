# nanobsd

LispBSD is a NetBSD 11.0/amd64 installation on a first-generation ThinkPad
X1 Nano. The machine has a Core i7-1160G7, Iris Xe graphics, Intel AX201
Wi-Fi and an Elan I²C touchpad. We use Mahogany on Wayland, with StumpWM
on X as a fallback. The login shell for root is `cclsh` (SBCL).

This repository contains the local changes. To build a kernel, start with
the NetBSD 11 sources. Paths under `kernel/` are relative to `src/sys/`.
See [Booting the Nano](docs/nano-boot.org) for the splash patch and the
recovery menu.

## Configuration

| Task | Files |
| --- | --- |
| Choose a kernel | [Boot menu](etc/boot.cfg) |
| Configure startup | [Services](etc/rc.conf), [rc scripts](etc/rc.d/), [modules](etc/modules.conf) |
| Set kernel parameters | [Boot settings](etc/sysctl.conf) |
| Handle lid and charger events | [Power scripts](etc/powerd/scripts/) |
| Change the desktop at login | [Mahogany](userland/switch-to-mahogany), [StumpWM](userland/switch-to-stumpwm), [dotfiles](dotfiles/) |

## Power and suspend

- See [Tickless idle](docs/tickless-clock.org) for timer deadlines and clock
  accuracy. Read `machdep.cidle.residency` for the time spent in each core
  and package idle state.
- See [Power profiles](docs/lpsched-design.org) for the Intel HWP energy
  preference and scheduler settings used by [lpschedd](userland/lpschedd.c).
  For measurements under load, see [Battery power limits](docs/nano-power-2026-12-11.org).
- For suspend, use [s2idle](docs/s2idle-fs-barrier.org). On this firmware
  the machine fails to resume from forced S3. See the
  [S0ix experiments](docs/rpm-s0ix-findings.org) and
  [USB-C power tests](docs/tcss-d3cold.org) for device-specific results.

For a quick comparison on battery, run `sh userland/powermeas 30 idle`
on the Nano. Compare the battery figure for the whole laptop and the RAPL
figure for the CPU package separately. Record the panel state and workload.
In the early StumpWM tests we measured about 10 W at idle before tuning
and 5 W afterwards. The screen and Wi-Fi were on in both tests.

## Device and application notes

| Topic | Notes |
| --- | --- |
| Display | [Backlight](docs/brightness.org), [GPU frequency](docs/gpu-freq.org), [framebuffer caching](kernel/modules/patfix/patfix.c) |
| Video | [Hardware decoding](docs/vaapi.org), [Firefox power measurements](docs/video-power.org) |
| Input | [Touchpad](docs/imt-touchpad.org), [stuck keys](docs/stuck-keys.org) |
| Networking | [Wi-Fi](docs/wifi-11n.org), [Braiins-Public](docs/braiins-wifi.org) |
| Desktop | [Mahogany](docs/mahogany.org), [StumpWM](docs/stumpwm.md), [Emacs](docs/emacs.org) |
