using System;
using Microsoft.Win32;

namespace NextValleyDock.Helpers
{
    public static class SettingsManager
    {
        private const string RegistryPath = @"SOFTWARE\NextValleyDock";

        public static event EventHandler<string>? SettingChanged;

        public static bool GetBool(string name, bool defaultValue = true)
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RegistryPath);
                if (key?.GetValue(name) is int val)
                    return val == 1;
            }
            catch { }
            return defaultValue;
        }

        public static void SetBool(string name, bool value)
        {
            try
            {
                using var key = Registry.CurrentUser.CreateSubKey(RegistryPath);
                key.SetValue(name, value ? 1 : 0);
                SettingChanged?.Invoke(null, name);
            }
            catch { }
        }

        public static string GetString(string name, string defaultValue = "")
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RegistryPath);
                if (key?.GetValue(name) is string val)
                    return val;
            }
            catch { }
            return defaultValue;
        }

        public static void SetString(string name, string value)
        {
            try
            {
                using var key = Registry.CurrentUser.CreateSubKey(RegistryPath);
                key.SetValue(name, value);
                SettingChanged?.Invoke(null, name);
            }
            catch { }
        }

        public static int GetInt(string name, int defaultValue = 0)
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RegistryPath);
                if (key?.GetValue(name) is int val)
                    return val;
            }
            catch { }
            return defaultValue;
        }

        public static void SetInt(string name, int value)
        {
            try
            {
                using var key = Registry.CurrentUser.CreateSubKey(RegistryPath);
                key.SetValue(name, value, RegistryValueKind.DWord);
                SettingChanged?.Invoke(null, name);
            }
            catch { }
        }

        // Specific properties for convenience
        public static bool ShowBatteryPercentage
        {
            get => GetBool("ShowBatteryPercentage", false);
            set => SetBool("ShowBatteryPercentage", value);
        }

        public static bool ShowTopPanel
        {
            get => GetBool("ShowTopPanel", true);
            set => SetBool("ShowTopPanel", value);
        }

        public static bool ShowDock
        {
            get => GetBool("ShowDock", true);
            set => SetBool("ShowDock", value);
        }

        public static bool HideTaskbar
        {
            get => GetBool("HideTaskbar", false);
            set => SetBool("HideTaskbar", value);
        }

        // FluidDock settings (read directly by NextValleyFluidDock.exe from HKCU\SOFTWARE\NextValleyDock)
        public static int DockPosition
        {
            get => GetInt("DockPosition", 0); // 0=Bottom, 1=Top, 2=Left, 3=Right
            set => SetInt("DockPosition", Math.Clamp(value, 0, 3));
        }

        public static bool DockAutoHide
        {
            get => GetBool("DockAutoHide", true);
            set => SetBool("DockAutoHide", value);
        }

        public static bool DockReserveSpace
        {
            get => GetBool("DockReserveSpace", false);
            set => SetBool("DockReserveSpace", value);
        }

        public static int DockIconSize
        {
            get => GetInt("DockIconSize", 42);
            set => SetInt("DockIconSize", Math.Clamp(value, 24, 72));
        }

        public static int DockIconSpacing
        {
            get => GetInt("DockIconSpacing", 6);
            set => SetInt("DockIconSpacing", Math.Clamp(value, 2, 24));
        }

        public static bool DockShowPreviews
        {
            get => GetBool("DockShowPreviews", true);
            set => SetBool("DockShowPreviews", value);
        }

        public static bool DockShowMediaPlayer
        {
            get => GetBool("DockShowMediaPlayer", true);
            set => SetBool("DockShowMediaPlayer", value);
        }

        public static int DockGlassBlur
        {
            get => GetInt("DockGlassBlur", 56);
            set => SetInt("DockGlassBlur", Math.Clamp(value, 0, 80));
        }

        public static int DockGlassOpacity
        {
            get => GetInt("DockGlassOpacity", 62);
            set => SetInt("DockGlassOpacity", Math.Clamp(value, 0, 90));
        }

        public static int DockGlassSaturation
        {
            get => GetInt("DockGlassSaturation", 145);
            set => SetInt("DockGlassSaturation", Math.Clamp(value, 0, 250));
        }

        public static int DockGlassEdgeLight
        {
            get => GetInt("DockGlassEdgeLight", 15);
            set => SetInt("DockGlassEdgeLight", Math.Clamp(value, 0, 100));
        }

        public static int DockCorners
        {
            get => GetInt("DockCorners", 0); // 0=Rounded, 1=Slightly rounded, 2=Square
            set => SetInt("DockCorners", Math.Clamp(value, 0, 2));
        }

        public static bool DockMultiMonitor
        {
            get => GetBool("DockMultiMonitor", true);
            set => SetBool("DockMultiMonitor", value);
        }

        public static bool DockStartMenu
        {
            get => GetBool("DockStartMenu", true);
            set => SetBool("DockStartMenu", value);
        }

        // FluidWin Quick Search & Copilot-style edge glow settings
        public static bool SearchEnabled
        {
            get => GetBool("SearchEnabled", true);
            set => SetBool("SearchEnabled", value);
        }

        public static bool SearchEdgeGlow
        {
            get => GetBool("SearchEdgeGlow", true);
            set => SetBool("SearchEdgeGlow", value);
        }

        // Win32 modifier bitmask: MOD_ALT=1, MOD_CONTROL=2, MOD_SHIFT=4, MOD_WIN=8 (default: Alt)
        public static int SearchShortcutModifiers
        {
            get => GetInt("SearchShortcutModifiers", 1);
            set => SetInt("SearchShortcutModifiers", value);
        }

        // Win32 virtual key code (default: 0x20 = VK_SPACE)
        public static int SearchShortcutKey
        {
            get => GetInt("SearchShortcutKey", 0x20);
            set => SetInt("SearchShortcutKey", value);
        }

        public static string FormatShortcut(int mods, int vk)
        {
            var parts = new System.Collections.Generic.List<string>(4);
            if ((mods & 2) != 0) parts.Add("Ctrl");
            if ((mods & 1) != 0) parts.Add("Alt");
            if ((mods & 4) != 0) parts.Add("Shift");
            if ((mods & 8) != 0) parts.Add("Win");

            string keyName = vk switch
            {
                0x20 => "Space",
                0x09 => "Tab",
                0x0D => "Enter",
                0x08 => "Backspace",
                >= 0x30 and <= 0x39 => ((char)vk).ToString(),
                >= 0x41 and <= 0x5A => ((char)vk).ToString(),
                >= 0x70 and <= 0x87 => $"F{vk - 0x6F}",
                0xC0 => "`",
                0xBD => "-",
                0xBB => "=",
                0xDB => "[",
                0xDD => "]",
                0xDC => "\\",
                0xBA => ";",
                0xDE => "'",
                0xBC => ",",
                0xBE => ".",
                0xBF => "/",
                _ => ((Windows.System.VirtualKey)vk).ToString()
            };
            parts.Add(keyName);
            return string.Join(" + ", parts);
        }

        public static void NotifyExternalSettingChanged(string settingName)
        {
            SettingChanged?.Invoke(null, settingName);
        }

        public static bool UseCustomTrayMenu
        {
            get => GetBool("UseCustomTrayMenu", true);
            set => SetBool("UseCustomTrayMenu", value);
        }

        public static bool UseCustomActionCenter
        {
            get => GetBool("UseCustomActionCenter", true);
            set => SetBool("UseCustomActionCenter", value);
        }

        public static bool UseNativeActionCenter
        {
            get => GetBool("UseNativeActionCenter", true);
            set => SetBool("UseNativeActionCenter", value);
        }

        public static bool UseNativeTopPanel
        {
            get => GetBool("UseNativeTopPanel", true);
            set => SetBool("UseNativeTopPanel", value);
        }

        public static string PanelLeftModules
        {
            get => GetString("PanelLeftModules", "weather");
            set => SetString("PanelLeftModules", value);
        }

        public static string PanelCenterModules
        {
            get => GetString("PanelCenterModules", "search,appname");
            set => SetString("PanelCenterModules", value);
        }

        public static string PanelRightModules
        {
            get => GetString("PanelRightModules", "tray,actioncenter,datetime");
            set => SetString("PanelRightModules", value);
        }

        public static string Latitude
        {
            get => GetString("Latitude", ""); // Empty means auto-detect
            set => SetString("Latitude", value);
        }

        public static string Longitude
        {
            get => GetString("Longitude", ""); // Empty means auto-detect
            set => SetString("Longitude", value);
        }

        public static int PanelHeight
        {
            get => GetInt("PanelHeight", 32); // Default is 32px
            set => SetInt("PanelHeight", value);
        }

        public static string Language
        {
            get => GetString("Language", "Default"); // "Default", "en-US", "nl-NL"
            set => SetString("Language", value);
        }

        public static string Theme
        {
            get => GetString("Theme", "System"); // "System", "Light", "Dark"
            set => SetString("Theme", value);
        }

        public static void NotifyThemeChanged()
        {
            SettingChanged?.Invoke(null, "Theme");
        }

        public static Microsoft.UI.Xaml.ElementTheme GetResolvedTheme()
        {
            string theme = Theme;
            if (theme == "Light") return Microsoft.UI.Xaml.ElementTheme.Light;
            if (theme == "Dark") return Microsoft.UI.Xaml.ElementTheme.Dark;

            // Default to System, check Windows theme (SystemUsesLightTheme)
            try
            {
                using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
                if (key != null)
                {
                    object? val = key.GetValue("SystemUsesLightTheme");
                    if (val is int i && i == 1)
                    {
                        return Microsoft.UI.Xaml.ElementTheme.Light;
                    }
                }
            }
            catch { }
            return Microsoft.UI.Xaml.ElementTheme.Dark; // Fallback
        }
    }
}
