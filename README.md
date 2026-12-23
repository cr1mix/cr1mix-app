<div align="center">

<img src="docs/img/banner.png" alt="cr1mix app" width="100%">

<br>

<a href="../../releases/latest"><img src="docs/img/btn-download.png" height="52" alt="Download"></a>&nbsp;&nbsp;<a href="https://cr1mix.pages.dev"><img src="docs/img/btn-website.png" height="52" alt="Website"></a>&nbsp;&nbsp;<a href="https://discord.com/invite/NjkgT7vXBb"><img src="docs/img/btn-discord.png" height="52" alt="Discord"></a>

<br><br>

<img src="docs/img/shot-home.png" alt="Home" width="100%">

<sub>Live processor, graphics and memory graphs, with restore point, registry backup and Quick setup one click away.</sub>

</div>

<br>

cr1mix app is a free and open source Windows tweaking utility built from scratch in C++20. It ships as a single 2.1 MB executable with no runtime and no background service, in English, Italian and Russian.

Every tweak is written by hand, says what it does in plain words, and can be switched back. Nothing changes until you choose it.

<br>

## Features

<img src="docs/img/features.png" alt="Features" width="100%">

<br>

## A closer look

### AI optimize

<img src="docs/img/shot-ai.png" alt="AI optimize" width="100%">

Connect the AI app you already use, like Claude, OpenCode, Cursor, VS Code or LM Studio, through MCP. It looks at this PC, asks a few questions about how you use it, then picks tweaks with a reason for each. cr1mix app jumps to every pick so you can watch, and nothing changes until you check the list and press Apply.

<br>

### Live sensors

<img src="docs/img/shot-sensors.png" alt="Live sensors" width="100%">

GPU temperature, power and clock, and a clear note when the CPU or GPU slows itself down because of heat or a power limit. The Network page shows live latency, jitter and packet loss, and the CPU page the real timer resolution.

<br>

### Safe tweaks

<img src="docs/img/shot-safe.png" alt="Safe tweaks" width="100%">

Safe tweaks open as a checklist, grouped by category. Read what each one does, untick what you want to keep, then apply the rest in one go.

<br>

### Sliders

<img src="docs/img/shot-sliders.png" alt="Sliders" width="100%">

26 settings take an exact value instead of on or off, like pointer speed, double-click time, key repeat, screen-off timers and processor limits. The Windows default is marked on each one, and nothing changes until you press Apply.

<br>

### Changes

<img src="docs/img/shot-changes.png" alt="Changes" width="100%">

One list of every tweak you applied, with the value from before and the value now. Put one back, or all of them.

<br>

### Quick setup

<img src="docs/img/shot-setup.png" alt="Quick setup" width="100%">

A fresh Windows in minutes. Quick setup asks about Defender, updates, apps, AI, looks, power, services and privacy, then builds the whole plan for you and shows it before anything changes.

<br>

### CPU

<img src="docs/img/shot-cpu.png" alt="CPU" width="100%">

A power plan built from Ultimate Performance, with a laptop profile that keeps battery savings. Timer resolution, foreground priority, core parking and power throttling, each explained on its own card.

<br>

### GPU

<img src="docs/img/shot-gpu2.png" alt="GPU" width="100%">

The NVIDIA 3D profile is set through the driver itself, with no extra tools. Multi-plane overlay, GPU scheduling and interrupts are one tap each, and only the tweaks for your card show up.

<br>

### Services and apps

<img src="docs/img/shot-services.png" alt="Services and apps" width="100%">

Service presets go from Light to Extreme, and you keep any service you still use. Switch startup apps one by one, remove the apps you never asked for, turn off Copilot and Recall, and install a browser in one go.

<br>

## Tweaks

351 tweaks across 10 categories, each one explained on its own card. Press Ctrl+K anywhere to find one, or filter a page to what is recommended, applied or needs a restart.

<img src="docs/img/tweaks.png" alt="Tweak categories" width="100%">

<br>

## Safety

The old values are saved before anything changes, so tweaks can be switched back one by one or all at once. Two things are different: removed apps are not put back, but you can install them again from the Microsoft Store, and removing Defender is permanent, which the app says first.

<img src="docs/img/safety.png" alt="Safety" width="100%">

<br>

## Getting started

<img src="docs/img/steps.png" alt="Getting started" width="100%">

<br>

<img src="docs/img/requirements.png" alt="Requirements" width="100%">

<br>

<img src="docs/img/note.png" alt="SmartScreen note" width="100%">

<br>

## Building from source

Requires Visual Studio 2022 or newer, or just the free Build Tools, with the **Desktop development with C++** workload (MSVC and the Windows SDK), plus Python 3 for the resource step. `build.ps1` finds the compiler on its own.

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

The build writes `build\cr1mix.exe` and `build\cr1mix-app-installer.exe`, a small installer that downloads the app, checks its SHA-256 and installs it to Program Files. To build with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) `20261104` instead, extract it to `.tools\llvm-mingw-20261104-ucrt-x86_64` and add `-Toolchain mingw`.

<img src="docs/img/structure.png" alt="Project structure" width="100%">

<br>

<div align="center">
<sub>Open source under the <a href="LICENSE">GPL-3.0 license</a>. © 2026 cr1mix.</sub>
</div>
