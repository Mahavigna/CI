# Raspberry

Bare-metal **Raspberry Pi Pico (RP2040)** deployment and WSL2 build/flash workflow for [`fuzzy.h`](../fuzzy.h) — running both classical Mamdani fuzzy controllers and pretrained **Fuzzy-Neuron (ANFIS-style)** models directly on microcontroller hardware without an OS, Python runtime, or SQLite engine on-chip.

---

## What's Inside

* **`setup-pico.sh` / `/usr/local/bin/pico`** — Single-command WSL2 build, `usbipd` USB-C passthrough, `picotool` flashing, and interactive `screen` serial console wrapper.
* **`Hello_World/` (`Fuzzy_Raspberry.c`)** — Standalone Mamdani fuzzy logic greenhouse controller running natively on RP2040 (`PICO_BOARD=pico`).
* **`Raspberry_Neuron/` (`fuzzy-pico.c` & `airfoil_weights.h`)** — Bare-metal RP2040 deployment of the 5-input Airfoil Self-Noise fuzzy-neuron surrogate (`115k` weights stored in XIP Flash at `0 KB` RAM cost + `2k` biases in SRAM), wired to hardware ADC inputs (`GP26–GP28`) and PWM output (`GP15`).

---

## Hardware & Memory Architecture

| Resource | RP2040 Spec | Usage in `Raspberry_Neuron` |
| :--- | :--- | :--- |
| **Flash (XIP)** | 2 MB | `~468 KB` (`115,000` `const float` weights mapped directly in place) + `~60 KB` firmware |
| **SRAM** | 264 KB | `~8 KB` biases & premise parameters + activation/delta buffers (`0 KB` used for weights) |
| **Analog Inputs** | 12-bit ADC | `GP26` (ADC0), `GP27` (ADC1), `GP28` (ADC2) normalized to `[0.0, 1.0]` |
| **Actuator Output** | Hardware PWM | `GP15` (`0–5V` defuzzified response mapped to `0–100%` duty cycle) |
| **Serial Telemetry** | USB CDC | `115200` baud (`stdio_usb` enabled in `CMakeLists.txt`) |

> **Why no SQLite on the Pico?**  
> SQLite3 requires ~100+ KB of RAM and a POSIX filesystem. Instead, trained `.db` checkpoints from the desktop OpenCL trainer (`airfoil_model.db`) are exported into `const float` C arrays (`airfoil_weights.h`) and executed directly from RP2040 XIP Flash.

---

## WSL2 + USB-C Setup (`setup-pico.sh`)

Developing for RP2040 inside WSL2 requires bridging Windows USB devices (`2e8a:0003` BOOTSEL and `2e8a:000a` CDC Serial) into Linux via `usbipd-win`, setting up passwordless `picotool` permissions, and configuring CMake for `pico` (RP2040).

### 1. Prerequisites
* **Windows:** [`usbipd-win`](https://github.com) installed at `C:\Program Files\usbipd-win\usbipd.exe`.
* **WSL2 (Ubuntu):** Raspberry Pi Pico SDK (`2.3.1`) + `arm-none-eabi-gcc` toolchain in `~/.pico-sdk/`.

### 2. One-Time Environment Setup
Run the setup script once to install `usbutils`, `screen`, `cmake`, `ninja-build`, configure passwordless `sudo` for `picotool`, and install the global `pico` CLI command:

```bash
chmod +x setup-pico.sh
./setup-pico.sh
```

---

## Build, Flash & Monitor Workflow

From inside any project folder (or from the parent directory—`pico` auto-detects the most recently modified `CMakeLists.txt`):

```bash
pico
```

### What `pico` Automates
1. **CMake Configuration:** Forces `PICO_BOARD=pico`, enables `pico_enable_stdio_usb(... 1)`, and dynamically globs `*.c` / `*.cpp` sources (`CONFIGURE_DEPENDS`).
2. **Stale Cache Cleanup:** Automatically wipes `build/` if the project directory was moved or copied.
3. **Compilation:** Builds the `.uf2` firmware via CMake + Ninja.
4. **BOOTSEL Passthrough:** Prompts you to enter bootloader mode (**Unplug USB-C $\rightarrow$ Hold `BOOTSEL` $\rightarrow$ Plug in $\rightarrow$ Release after 1s**), force-binds the `2e8a:` bus ID from Windows, and attaches it to WSL2.
5. **Flash & Serial Console:** Flashes via `picotool load -fx` (with automatic retry on transient USB drops), re-attaches the booted USB serial port, and launches `sudo screen /dev/ttyACM0 115200` *(exit with `Ctrl+A`, then `K`, then `Y`)*.

---

## Deploying a Trained SQLite Model to Pico

1. **Train on Desktop (OpenCL):** Generate `fuzzy-neuron-output/airfoil_model.db` using `fuzzy_neuron_train.c`.
2. **Export Weights to C Header:** Convert the SQLite `weights`, `biases`, `premise_parameters`, `output_pipeline`, and `scales` tables into `Raspberry_Neuron/airfoil_weights.h`.
3. **Bind XIP Flash Pointers:** In `fuzzy-pico.c`, `model->weights` points directly to the `const float AIRFOIL_WEIGHTS[]` array in Flash instead of `malloc`-ing `460 KB` of SRAM, allowing deep `29 x 64` tanh networks to run on a `264 KB` microcontroller.
4. **Flash:** Run `pico` inside `Raspberry_Neuron/`.
