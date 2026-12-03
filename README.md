# Project Valley ⛰️

<p align="center">
  <img src="Images/Project-Valley-Logo-Hero.png" alt="Project Valley Logo" width="500"/>
</p>

<p align="center">
  <b>A modern, native dock and top panel for Windows 11, built with WinUI 3.</b>
</p>

---

## 📸 Preview

<p align="center">
  <img src="images/top-panel-preview.png" alt="Top Panel Preview" width="800"/>
  <br/>
  <i>Current progress on the Top Panel (Status Bar).</i>
</p>

> [!NOTE]
> The bottom dock shown in the screenshot above is currently **MyDockFinder** (a third-party tool) used for demonstration. The native Project Valley dock is currently under development and will replace it soon!

---

## 📖 About The Project

Project Valley is an open-source Desktop Environment (DE) enhancement for Windows 11. Inspired by the "Next Valley" design concepts, it replaces the traditional Windows taskbar with a modular, floating dock and a sleek top panel. 

Unlike other docks that rely on custom blur engines or try to mimic macOS, Project Valley is designed to feel 100% native to Windows. It is built from the ground up using **WinUI 3** and leverages native materials like **Acrylic** and **Mica** for a seamless Fluent Design experience.

## ✨ Features (Current & Planned)

- **Native Fluent Design:** Uses official WinUI 3 controls, animations, and materials (Acrylic/Mica).
- **Taskbar Replacement:** Safely hides the default `explorer.exe` taskbar.
- **Top Panel:** A clean status bar at the top of your screen for the system tray, clock, and media controls. *(Work in Progress)*
- **Floating Dock:** A dynamic, centralized dock at the bottom for pinned and running applications. *(Work in Progress)*
- **Smart Window Management:** Automatically adjusts the Windows 'Work Area' so maximized windows don't overlap with the dock or panel.

## 🛠️ Built With

* [WinUI 3 (Windows App SDK)](https://learn.microsoft.com/en-us/windows/apps/winui/winui3/)
* [C# / .NET 10](https://dotnet.microsoft.com/)
* C++20 / Direct2D / DirectComposition (native dock, search bar, system tray & action center backend in `FluidDock/`)
* Win32 API (P/Invoke for shell manipulation)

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

🛣️ Roadmap

    [x] Basic WinUI 3 transparent window setup without borders

    [x] Win32 hooks to hide default Windows taskbar

    [x] Top Panel UI design & layout (System Tray, Clock, Native Material)

    [ ] Dynamic floating dock (Pill-shape) UI

    [ ] Fetching running app icons and pinning support

    [x] System Tray integration (Win32 CmdPal pattern)

🤝 Contributing

Contributions, issues, and feature requests are highly welcome! Since this project touches deep Win32 APIs and WinUI 3 limits, any help from fellow Windows developers is appreciated.
## 🙏 Credits & Third-Party Licenses

* **[FluidWin](https://github.com/clooudfn/FluidWin)** by Clooudy — Portions of the native C++ backend in `FluidDock/` (dock, launcher, search bar, edge glow, and glass rendering) are derived from FluidWin, licensed under the **MIT License** (see [FluidDock/LICENSE](FluidDock/LICENSE)).

## 📝 License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for more information.