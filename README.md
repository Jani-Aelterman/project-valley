# Project Valley ⛰️

<p align="center">
  <img src="Images/Project-Valley-Logo-Hero.png" alt="Project Valley Logo" width="500"/>
</p>

<p align="center">
  <b>A modern, native floating dock, top panel, and Quick Settings experience for Windows 11 — built to feel 100% Windows while offering a cleaner desktop workflow.</b>
</p>

---

## 📸 Preview

<p align="center">
  <img src="Images/desktop-preview.png" alt="Project Valley Desktop Preview — Top Panel, Search Bar, and Floating Dock" width="800"/>
  <br/>
  <i>Project Valley in action on Windows 11: modular Top Panel, global Search bar, and native Floating Dock.</i>
</p>

---

## 📖 About The Project

Project Valley is an open-source Desktop Environment (DE) enhancement for Windows 11. Inspired by the "Next Valley" design concepts, it replaces the traditional Windows taskbar with a modular **Top Panel** and a **Floating Dock** — giving you a cleaner, more focused workflow without sacrificing how Windows works.

Unlike other docks that try to mimic macOS or invent their own visual language, Project Valley is designed to feel **100% native to Windows 11**:
- **Authentic Fluent 2 Look & Feel:** Built with **WinUI 3**, **C++20 / Direct2D / DirectComposition**, `Segoe UI Variable`, `Segoe Fluent Icons`, live `Windows.UI.Composition` glass, and your system `AccentPalette`.
- **Windows Habits Keep Working:** Native shell integration ensures everyday Windows actions — such as **"Pin to taskbar"**, Jump Lists, Shell right-click context menus, and Windows key shortcuts — still behave just as you expect, pinning and acting directly on the Project Valley dock.

## ✨ Features

- **Native Floating Dock (`FluidDock/`):** Hardware-accelerated C++20 / DirectComposition dock at the bottom of your screen with Windows 11 glass & 1px border styling, live window previews, Jump Lists, OEM Acrylic right-click menus, and seamless **"Pin to taskbar"** synchronization.
- **Modular Top Panel (`WinUI 3`):** Clean status bar at the top of your screen for the system tray, clock, weather, active window title, and quick access to settings.
- **Native C++ Action Center:** Instant Windows 11-style 3×2 Quick Settings flyout matching the dock's glass backdrop:
  - **Split Wi-Fi tile** with an inline Wi-Fi panel (live network scan, saved/open/WPA2/WPA3 password connection, disconnect, forget).
  - **Bluetooth**, **Dark Mode**, **Battery Saver**, **Power Mode** selector, and **Night Light**.
  - **Multi-monitor brightness** supporting both internal panels (`WMI`) and external monitors (`DDC/CI` + `VCP 0x10`) with expandable per-display sliders and a **Link** toggle.
  - **Sound Output & Per-App Volume Mixer** with device switching, app icons, individual volume sliders, and mute buttons.
  - *(The legacy WinUI 3 Action Center remains selectable in Settings.)*
- **Native System Tray Flyout:** Fast C++ tray icon flyout sharing the exact same glass backdrop and rounded border as the dock.
- **Search Bar & Start Menu Integration:** Customizable global search shortcut (default `Alt + Space`) with an optional Microsoft Copilot-style edge glow, plus a toggleable **Dock Start Menu** with low-level Windows key interception (or standard Windows Start when disabled).
- **Taskbar Replacement & Smart Work Area:** Safely hides the default `explorer.exe` taskbar and adjusts the Windows Work Area so maximized windows never overlap with the panel or dock.
- **Multi-language Support:** Available in English and Dutch (`en-US` / `nl-NL`).

## 🛠️ Built With

* [WinUI 3 (Windows App SDK)](https://learn.microsoft.com/en-us/windows/apps/winui/winui3/)
* [C# / .NET 10](https://dotnet.microsoft.com/)
* C++20 / Direct2D / DirectComposition (native dock, search bar, system tray & action center backend in `FluidDock/`)
* Win32 API (P/Invoke & shell integration)

## 🚀 Getting Started

### Prerequisites
* Windows 11
* Visual Studio 2022 (with **"Windows application development"** and **"Desktop development with C++"** x64 build tools) & .NET 10.0 SDK

### Installation & Build
1. Clone the repository:
   ```sh
   git clone https://github.com/Jani-Aelterman/project-valley.git
   ```

2. Open `NextValleyDock.sln` in Visual Studio 2022 (or run `dotnet build NextValleyDock.sln -p:Platform=x64`).
   The native C++ backend (`FluidDock/NextValleyFluidDock.exe`) is built automatically during the build.

## 🛣️ Roadmap

- [x] WinUI 3 Top Panel status bar & customization settings
- [x] Safe `explorer.exe` taskbar hiding & dynamic Work Area management
- [x] Native C++ floating dock with Windows 11 glass, Jump Lists & "Pin to taskbar" support
- [x] Native C++ System Tray flyout & OEM Acrylic right-click context menus
- [x] Native C++ Action Center (Wi-Fi panel, App Volume Mixer, Multi-monitor brightness, Dark Mode & Night Light)
- [x] Global Search bar with customizable shortcut & Copilot-style edge glow
- [ ] Packaged GitHub Releases
- [ ] Inline Bluetooth device picker & additional Quick Settings / panel widgets
- [ ] Further cleanup of unused legacy C++ headers

## 🤝 Contributing

Contributions, issues, and feature requests are highly welcome! Since this project touches deep Win32 APIs, DirectComposition, and WinUI 3 limits, any help from fellow Windows developers is appreciated.

## 🙏 Credits & Third-Party Licenses

* **[FluidWin](https://github.com/clooudfn/FluidWin)** by Clooudy — Portions of the native C++ backend in `FluidDock/` (dock, launcher, search bar, edge glow, and glass rendering) are derived from FluidWin, licensed under the **MIT License** (see [FluidDock/LICENSE](FluidDock/LICENSE)).

## 📝 License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for more information.
