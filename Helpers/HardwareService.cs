using System;
using System.Management;
using System.Runtime.InteropServices;
using NAudio.CoreAudioApi;

namespace NextValleyDock.Helpers
{
    public static class HardwareService
    {
        // -------------------------
        // Audio Volume & Brightness Events
        // -------------------------
        private static MMDeviceEnumerator? _deviceEnumerator;
        private static MMDevice? _monitoredDevice;
        private static ManagementEventWatcher? _brightnessWatcher;

        public static event Action<int>? VolumeChanged;
        public static event Action<int>? BrightnessChanged;
        public static event Action? AudioDeviceChanged;
        private static AudioEndpointVolumeNotificationDelegate? _volumeHandler;

        // -------------------------
        // Battery Status
        // -------------------------
        [StructLayout(LayoutKind.Sequential)]
        public struct SYSTEM_POWER_STATUS
        {
            public byte ACLineStatus;
            public byte BatteryFlag;
            public byte BatteryLifePercent;
            public byte SystemStatusFlag;
            public int BatteryLifeTime;
            public int BatteryFullLifeTime;
        }

        [DllImport("kernel32.dll")]
        public static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS sps);

        public class BatteryInfo
        {
            public bool HasBattery { get; set; } = true;
            public int Percent { get; set; } = 100;
            public bool IsCharging { get; set; } = false;
            public bool IsBatterySaverOn { get; set; } = false;
        }

        public static BatteryInfo GetBatteryInfo()
        {
            var info = new BatteryInfo();
            if (GetSystemPowerStatus(out var sps))
            {
                if (sps.BatteryFlag == 128)
                {
                    info.HasBattery = false;
                    return info;
                }

                info.HasBattery = true;
                info.Percent = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent : 100;
                info.IsCharging = sps.ACLineStatus == 1;
                info.IsBatterySaverOn = sps.SystemStatusFlag == 1;
            }
            return info;
        }

        // -------------------------
        // Battery Saver (Energy Saver) toggle
        // -------------------------
        // Windows has no public API to flip the Quick Settings toggle directly. We force it on by
        // temporarily raising the DC "turn on at X%" threshold (ESBATTTHRESHOLD) to 100% and restore
        // the user's own threshold afterwards. The original value is persisted so it survives restarts.
        private static readonly Guid SubEnergySaver = new Guid("de830923-a562-41af-a086-e3a2c6bad2da");
        private static readonly Guid EsBattThreshold = new Guid("e69653ca-cf7f-4f05-aa73-cb833fa90ad4");
        private const string SavedDcThresholdKey = "BatterySaverSavedDcThreshold";
        private const uint ForcedThreshold = 100;
        private const uint WindowsDefaultThreshold = 20;

        [DllImport("powrprof.dll")]
        private static extern uint PowerGetActiveScheme(IntPtr userRootPowerKey, out IntPtr activePolicyGuid);

        [DllImport("powrprof.dll")]
        private static extern uint PowerReadDCValueIndex(IntPtr rootPowerKey, ref Guid schemeGuid, ref Guid subGroupGuid, ref Guid powerSettingGuid, out uint dcValueIndex);

        [DllImport("powrprof.dll")]
        private static extern uint PowerWriteDCValueIndex(IntPtr rootPowerKey, ref Guid schemeGuid, ref Guid subGroupGuid, ref Guid powerSettingGuid, uint dcValueIndex);

        [DllImport("powrprof.dll")]
        private static extern uint PowerSetActiveScheme(IntPtr userRootPowerKey, ref Guid schemeGuid);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LocalFree(IntPtr hMem);

        private static bool TryGetActiveScheme(out Guid scheme)
        {
            scheme = Guid.Empty;
            if (PowerGetActiveScheme(IntPtr.Zero, out IntPtr ptr) != 0 || ptr == IntPtr.Zero) return false;
            try { scheme = Marshal.PtrToStructure<Guid>(ptr); return true; }
            finally { LocalFree(ptr); }
        }

        private static bool TryReadDcThreshold(Guid scheme, out uint value)
        {
            Guid sub = SubEnergySaver, setting = EsBattThreshold;
            return PowerReadDCValueIndex(IntPtr.Zero, ref scheme, ref sub, ref setting, out value) == 0;
        }

        private static bool WriteDcThreshold(Guid scheme, uint value)
        {
            Guid sub = SubEnergySaver, setting = EsBattThreshold;
            if (PowerWriteDCValueIndex(IntPtr.Zero, ref scheme, ref sub, ref setting, value) != 0) return false;
            return PowerSetActiveScheme(IntPtr.Zero, ref scheme) == 0; // apply immediately
        }

        /// <summary>True when the app has forced battery saver on and still owes the user a threshold restore.</summary>
        public static bool IsBatterySaverForcedByApp => SettingsManager.GetInt(SavedDcThresholdKey, -1) >= 0;

        public static bool SetBatterySaverEnabled(bool enable)
        {
            try
            {
                if (!TryGetActiveScheme(out Guid scheme)) return false;

                if (enable)
                {
                    // Remember the user's own threshold once (don't overwrite it with our forced 100)
                    if (!IsBatterySaverForcedByApp && TryReadDcThreshold(scheme, out uint current))
                    {
                        if (current >= ForcedThreshold) current = WindowsDefaultThreshold; // legacy broken state
                        SettingsManager.SetInt(SavedDcThresholdKey, (int)current);
                    }
                    return WriteDcThreshold(scheme, ForcedThreshold);
                }
                else
                {
                    int saved = SettingsManager.GetInt(SavedDcThresholdKey, -1);
                    uint restore;
                    if (saved >= 0 && saved < ForcedThreshold)
                    {
                        restore = (uint)saved;
                    }
                    else if (TryReadDcThreshold(scheme, out uint current) && current < ForcedThreshold)
                    {
                        // Not forced by us: leave the user's threshold alone
                        return true;
                    }
                    else
                    {
                        restore = WindowsDefaultThreshold;
                    }

                    bool ok = WriteDcThreshold(scheme, restore);
                    if (ok) SettingsManager.SetInt(SavedDcThresholdKey, -1);
                    return ok;
                }
            }
            catch { return false; }
        }

        private static bool? _lastAcOnline;

        /// <summary>
        /// Call periodically with the current AC status. When the charger gets plugged in while the app
        /// forced battery saver on, the user's own threshold is restored (like Windows' manual toggle).
        /// </summary>
        public static void OnPowerSourceObserved(bool acOnline)
        {
            bool justPluggedIn = _lastAcOnline == false && acOnline;
            _lastAcOnline = acOnline;
            if (justPluggedIn && IsBatterySaverForcedByApp)
            {
                SetBatterySaverEnabled(false);
            }
        }

        // -------------------------
        // Windows 11 Power Mode (Overlay Schemes)
        // -------------------------
        public static readonly Guid PowerModeEfficiency = new Guid("961cc777-2547-4f9d-8174-7d86181b8a7a");
        public static readonly Guid PowerModeBalanced = Guid.Empty; // 00000000-0000-0000-0000-000000000000
        public static readonly Guid PowerModePerformance = new Guid("ded574b5-45a0-4f42-8737-46345c09c238");

        [DllImport("powrprof.dll", EntryPoint = "PowerGetEffectiveOverlayScheme")]
        private static extern uint PowerGetEffectiveOverlayScheme(out Guid pEffectiveOverlayScheme);

        [DllImport("powrprof.dll", EntryPoint = "PowerSetActiveOverlayScheme")]
        private static extern uint PowerSetActiveOverlayScheme(Guid OverlaySchemeGuid);

        public enum SystemPowerMode
        {
            BestPowerEfficiency,
            Balanced,
            BestPerformance
        }

        public static event Action<SystemPowerMode>? PowerModeChanged;

        public static SystemPowerMode GetCurrentPowerMode()
        {
            try
            {
                uint res = PowerGetEffectiveOverlayScheme(out Guid current);
                if (res == 0)
                {
                    if (current == PowerModeEfficiency) return SystemPowerMode.BestPowerEfficiency;
                    if (current == PowerModePerformance) return SystemPowerMode.BestPerformance;
                    return SystemPowerMode.Balanced;
                }
            }
            catch { }
            return SystemPowerMode.Balanced;
        }

        public static bool SetPowerMode(SystemPowerMode mode)
        {
            try
            {
                Guid target = mode switch
                {
                    SystemPowerMode.BestPowerEfficiency => PowerModeEfficiency,
                    SystemPowerMode.BestPerformance => PowerModePerformance,
                    _ => PowerModeBalanced
                };

                uint res = PowerSetActiveOverlayScheme(target);
                if (res == 0)
                {
                    PowerModeChanged?.Invoke(mode);
                    return true;
                }
            }
            catch { }
            return false;
        }

        public static string GetPowerModeDisplayName(SystemPowerMode mode)
        {
            return mode switch
            {
                SystemPowerMode.BestPowerEfficiency => "Beste energie-efficiëntie",
                SystemPowerMode.BestPerformance => "Beste prestaties",
                _ => "Gebalanceerd"
            };
        }

        public static string GetPowerModeGlyph(SystemPowerMode mode)
        {
            return mode switch
            {
                SystemPowerMode.BestPowerEfficiency => "\xE8BE", // Leaf
                SystemPowerMode.BestPerformance => "\xEC4A", // Performance Rocket
                _ => "\xE7E3" // Balanced Speedometer
            };
        }

        static HardwareService()
        {
            StartAudioMonitoring();
            StartBrightnessMonitoring();
        }

        private static void StartAudioMonitoring()
        {
            try
            {
                _deviceEnumerator ??= new MMDeviceEnumerator();
                if (_monitoredDevice != null && _volumeHandler != null)
                {
                    try { _monitoredDevice.AudioEndpointVolume.OnVolumeNotification -= _volumeHandler; } catch { }
                }
                _monitoredDevice = _deviceEnumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
                if (_monitoredDevice != null)
                {
                    _volumeHandler = (data) =>
                    {
                        int vol = (int)Math.Round(data.MasterVolume * 100);
                        VolumeChanged?.Invoke(vol);
                    };
                    _monitoredDevice.AudioEndpointVolume.OnVolumeNotification += _volumeHandler;
                }
            }
            catch { }
        }

        private static void StartBrightnessMonitoring()
        {
            try
            {
                _brightnessWatcher = new ManagementEventWatcher("root\\wmi", "SELECT * FROM WmiMonitorBrightnessEvent");
                _brightnessWatcher.EventArrived += (sender, e) =>
                {
                    try
                    {
                        if (e.NewEvent["Brightness"] != null)
                        {
                            int b = Convert.ToInt32(e.NewEvent["Brightness"]);
                            BrightnessChanged?.Invoke(b);
                        }
                    }
                    catch { }
                };
                _brightnessWatcher.Start();
            }
            catch { }
        }

        // -------------------------
        // Audio Endpoint Policy & Switching
        // -------------------------
        public enum ERole : uint
        {
            eConsole = 0,
            eCommunications = 1,
            eMultimedia = 2
        }

        [ComImport, Guid("870AF99C-171D-4F9E-AF0D-E63DF40C2BC9")]
        internal class _CPolicyConfigClient { }

        [ComImport, Guid("F8679F50-850A-41CF-9C72-430F290290C8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        internal interface IPolicyConfig
        {
            [PreserveSig] int GetMixFormat();
            [PreserveSig] int GetDeviceFormat();
            [PreserveSig] int ResetDeviceFormat();
            [PreserveSig] int SetDeviceFormat();
            [PreserveSig] int GetProcessingPeriod();
            [PreserveSig] int SetProcessingPeriod();
            [PreserveSig] int GetShareMode();
            [PreserveSig] int SetShareMode();
            [PreserveSig] int GetPropertyValue();
            [PreserveSig] int SetPropertyValue();
            [PreserveSig] int SetDefaultEndpoint([In, MarshalAs(UnmanagedType.LPWStr)] string pszDeviceName, [In, MarshalAs(UnmanagedType.U4)] ERole role);
            [PreserveSig] int SetEndpointVisibility();
        }

        public class AudioOutputDevice
        {
            public string Id { get; set; } = string.Empty;
            public string Name { get; set; } = string.Empty;
            public bool IsDefault { get; set; } = false;
            public string IconGlyph { get; set; } = "\xE767";
        }

        public static MMDevice? GetDefaultAudioDevice()
        {
            try
            {
                _deviceEnumerator ??= new MMDeviceEnumerator();
                return _deviceEnumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            }
            catch
            {
                return null;
            }
        }

        public static System.Collections.Generic.List<AudioOutputDevice> GetAudioOutputDevices()
        {
            var list = new System.Collections.Generic.List<AudioOutputDevice>();
            try
            {
                _deviceEnumerator ??= new MMDeviceEnumerator();
                var defaultDevice = GetDefaultAudioDevice();
                string defaultId = defaultDevice?.ID ?? string.Empty;

                var endpoints = _deviceEnumerator.EnumerateAudioEndPoints(DataFlow.Render, DeviceState.Active);
                foreach (var ep in endpoints)
                {
                    string name = ep.FriendlyName;
                    bool isDef = string.Equals(ep.ID, defaultId, StringComparison.OrdinalIgnoreCase);

                    string glyph = "\xE767"; // Speaker
                    string lower = name.ToLowerInvariant();
                    if (lower.Contains("headphone") || lower.Contains("koptelefoon") || lower.Contains("headset") || lower.Contains("buds") || lower.Contains("airpods"))
                    {
                        glyph = "\xE7F6"; // Headphones
                    }
                    else if (lower.Contains("bluetooth"))
                    {
                        glyph = "\xE702"; // Bluetooth
                    }

                    list.Add(new AudioOutputDevice
                    {
                        Id = ep.ID,
                        Name = name,
                        IsDefault = isDef,
                        IconGlyph = glyph
                    });
                }
            }
            catch { }
            return list;
        }

        public static string GetCurrentAudioDeviceIcon()
        {
            try
            {
                var dev = GetDefaultAudioDevice();
                if (dev != null)
                {
                    string lower = dev.FriendlyName.ToLowerInvariant();
                    if (lower.Contains("headphone") || lower.Contains("koptelefoon") || lower.Contains("headset") || lower.Contains("buds") || lower.Contains("airpods"))
                    {
                        return "\xE7F6"; // Headphones
                    }
                    else if (lower.Contains("bluetooth"))
                    {
                        return "\xE702"; // Bluetooth
                    }
                }
            }
            catch { }
            return "\xE767"; // Speaker
        }

        public static bool SetDefaultAudioOutputDevice(string deviceId)
        {
            try
            {
                var policyConfig = new _CPolicyConfigClient() as IPolicyConfig;
                if (policyConfig != null)
                {
                    policyConfig.SetDefaultEndpoint(deviceId, ERole.eConsole);
                    policyConfig.SetDefaultEndpoint(deviceId, ERole.eMultimedia);
                    policyConfig.SetDefaultEndpoint(deviceId, ERole.eCommunications);

                    StartAudioMonitoring();
                    AudioDeviceChanged?.Invoke();
                    VolumeChanged?.Invoke(GetVolume());
                    return true;
                }
            }
            catch { }
            return false;
        }

        public static int GetVolume()
        {
            var device = GetDefaultAudioDevice();
            if (device != null)
            {
                try
                {
                    return (int)Math.Round(device.AudioEndpointVolume.MasterVolumeLevelScalar * 100);
                }
                catch { }
            }
            return 50;
        }

        public static void SetVolume(int volume)
        {
            var device = GetDefaultAudioDevice();
            if (device != null)
            {
                try
                {
                    float val = Math.Clamp(volume / 100f, 0f, 1f);
                    device.AudioEndpointVolume.MasterVolumeLevelScalar = val;
                    if (val > 0 && device.AudioEndpointVolume.Mute)
                    {
                        device.AudioEndpointVolume.Mute = false;
                    }
                }
                catch { }
            }
        }

        public static bool IsMuted()
        {
            var device = GetDefaultAudioDevice();
            if (device != null)
            {
                try
                {
                    return device.AudioEndpointVolume.Mute;
                }
                catch { }
            }
            return false;
        }

        public static void ToggleMute()
        {
            var device = GetDefaultAudioDevice();
            if (device != null)
            {
                try
                {
                    device.AudioEndpointVolume.Mute = !device.AudioEndpointVolume.Mute;
                    AudioDeviceChanged?.Invoke();
                    VolumeChanged?.Invoke(GetVolume());
                }
                catch { }
            }
        }

        // -------------------------
        // Brightness
        // -------------------------
        public static int GetBrightness()
        {
            try
            {
                using var searcher = new ManagementObjectSearcher("root\\WMI", "SELECT * FROM WmiMonitorBrightness");
                using var instances = searcher.Get();
                foreach (ManagementObject instance in instances)
                {
                    return Convert.ToInt32(instance["CurrentBrightness"]);
                }
            }
            catch { }
            return 50;
        }

        public static void SetBrightness(int brightness)
        {
            try
            {
                brightness = Math.Clamp(brightness, 0, 100);

                using var searcher = new ManagementObjectSearcher("root\\WMI", "SELECT * FROM WmiMonitorBrightnessMethods");
                using var instances = searcher.Get();
                foreach (ManagementObject instance in instances)
                {
                    object[] args = new object[] { 1, brightness };
                    instance.InvokeMethod("WmiSetBrightness", args);
                    break;
                }
            }
            catch { }
        }

        // -------------------------
        // Wi-Fi
        // -------------------------
        public static async System.Threading.Tasks.Task<bool> IsWifiEnabledAsync()
        {
            try
            {
                var access = await Windows.Devices.WiFi.WiFiAdapter.RequestAccessAsync();
                if (access == Windows.Devices.WiFi.WiFiAccessStatus.Allowed)
                {
                    var result = await Windows.Devices.Enumeration.DeviceInformation.FindAllAsync(Windows.Devices.WiFi.WiFiAdapter.GetDeviceSelector());
                    if (result.Count > 0)
                    {
                        var adapter = await Windows.Devices.WiFi.WiFiAdapter.FromIdAsync(result[0].Id);
                        // Windows API does not directly expose 'IsOn' for the radio via WiFiAdapter easily without Radio API.
                        // We will use Radio API.
                        var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
                        foreach (var radio in radios)
                        {
                            if (radio.Kind == Windows.Devices.Radios.RadioKind.WiFi)
                            {
                                return radio.State == Windows.Devices.Radios.RadioState.On;
                            }
                        }
                    }
                }
            }
            catch { }
            return false;
        }

        public static async System.Threading.Tasks.Task SetWifiEnabledAsync(bool enabled)
        {
            try
            {
                var access = await Windows.Devices.Radios.Radio.RequestAccessAsync();
                if (access == Windows.Devices.Radios.RadioAccessStatus.Allowed)
                {
                    var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
                    foreach (var radio in radios)
                    {
                        if (radio.Kind == Windows.Devices.Radios.RadioKind.WiFi)
                        {
                            await radio.SetStateAsync(enabled ? Windows.Devices.Radios.RadioState.On : Windows.Devices.Radios.RadioState.Off);
                        }
                    }
                }
            }
            catch { }
        }

        // -------------------------
        // Bluetooth
        // -------------------------
        public static async System.Threading.Tasks.Task<bool> IsBluetoothEnabledAsync()
        {
            try
            {
                var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
                foreach (var radio in radios)
                {
                    if (radio.Kind == Windows.Devices.Radios.RadioKind.Bluetooth)
                    {
                        return radio.State == Windows.Devices.Radios.RadioState.On;
                    }
                }
            }
            catch { }
            return false;
        }

        public static async System.Threading.Tasks.Task SetBluetoothEnabledAsync(bool enabled)
        {
            try
            {
                var access = await Windows.Devices.Radios.Radio.RequestAccessAsync();
                if (access == Windows.Devices.Radios.RadioAccessStatus.Allowed)
                {
                    var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
                    foreach (var radio in radios)
                    {
                        if (radio.Kind == Windows.Devices.Radios.RadioKind.Bluetooth)
                        {
                            await radio.SetStateAsync(enabled ? Windows.Devices.Radios.RadioState.On : Windows.Devices.Radios.RadioState.Off);
                        }
                    }
                }
            }
            catch { }
        }
    }
}
