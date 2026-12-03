using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using System;
using NextValleyDock.Helpers;
using WinUIEx;

namespace NextValleyDock.Views
{
    public sealed partial class QuickSettingsWindow : WindowEx
    {
        private bool _isUpdatingFromSystem = true;
        private DispatcherTimer? _liveTimer;
        private long _lastUserVolumeInteraction = 0;
        private long _lastUserBrightnessInteraction = 0;
        private long _lastUserBatterySaverInteraction = 0;

        public QuickSettingsWindow()
        {
            _isUpdatingFromSystem = true;
            this.InitializeComponent();

            this.SystemBackdrop = new Microsoft.UI.Xaml.Media.MicaBackdrop() 
            { 
                Kind = Microsoft.UI.Composition.SystemBackdrops.MicaKind.BaseAlt 
            };

            this.IsTitleBarVisible = false;

            ApplyCurrentTheme();

            SettingsManager.SettingChanged += OnSettingChanged;
            this.Closed += QuickSettingsWindow_Closed;

            this.Activated += QuickSettingsWindow_Activated;

            HardwareService.VolumeChanged += OnHardwareVolumeChanged;
            HardwareService.BrightnessChanged += OnHardwareBrightnessChanged;
            HardwareService.AudioDeviceChanged += OnHardwareAudioDeviceChanged;
            HardwareService.PowerModeChanged += OnHardwarePowerModeChanged;

            if (this.Content is FrameworkElement root)
            {
                root.KeyDown += (s, e) =>
                {
                    if (e.Key == Windows.System.VirtualKey.Escape)
                    {
                        this.Close();
                    }
                };
            }

            LoadCurrentHardwareStates();

            // Periodic live sync while Action Center remains open (catches fn-keys, external changes)
            _liveTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(300) };
            _liveTimer.Tick += LiveTimer_Tick;
            _liveTimer.Start();
        }

        private void QuickSettingsWindow_Closed(object sender, WindowEventArgs args)
        {
            _liveTimer?.Stop();
            SettingsManager.SettingChanged -= OnSettingChanged;
            HardwareService.VolumeChanged -= OnHardwareVolumeChanged;
            HardwareService.BrightnessChanged -= OnHardwareBrightnessChanged;
            HardwareService.AudioDeviceChanged -= OnHardwareAudioDeviceChanged;
            HardwareService.PowerModeChanged -= OnHardwarePowerModeChanged;
        }

        private void QuickSettingsWindow_Activated(object sender, WindowActivatedEventArgs args)
        {
            if (args.WindowActivationState == WindowActivationState.Deactivated)
            {
                this.Close();
            }
        }

        private async void LiveTimer_Tick(object? sender, object e)
        {
            // Update brightness if user isn't actively sliding
            if (Environment.TickCount64 - _lastUserBrightnessInteraction > 800)
            {
                int b = await System.Threading.Tasks.Task.Run(() => HardwareService.GetBrightness());
                if (Environment.TickCount64 - _lastUserBrightnessInteraction > 800)
                {
                    if (Math.Abs(BrightnessSlider.Value - b) >= 1)
                    {
                        _isUpdatingFromSystem = true;
                        BrightnessSlider.Value = b;
                        _isUpdatingFromSystem = false;
                    }
                }
            }

            // Update volume fallback if user isn't actively sliding
            if (Environment.TickCount64 - _lastUserVolumeInteraction > 500)
            {
                int v = HardwareService.GetVolume();
                if (Environment.TickCount64 - _lastUserVolumeInteraction > 500)
                {
                    if (Math.Abs(VolumeSlider.Value - v) >= 1)
                    {
                        _isUpdatingFromSystem = true;
                        VolumeSlider.Value = v;
                        _isUpdatingFromSystem = false;
                    }
                }
            }

            // Live update battery status, audio icon, and power mode
            UpdateBatteryStatus();
            UpdateAudioIcon();
            UpdatePowerModeUI();
        }

        private void UpdateBatteryStatus()
        {
            try
            {
                var info = HardwareService.GetBatteryInfo();
                if (!info.HasBattery)
                {
                    BatteryPanel.Visibility = Visibility.Collapsed;
                    return;
                }

                BatteryPanel.Visibility = Visibility.Visible;
                BatteryPercentageText.Text = $"{info.Percent}%";

                double fillWidth = Math.Max(2, (info.Percent / 100.0) * 16.0);
                BatteryFillBar.Width = fillWidth;

                // Synchronize BatterySaverToggle without re-triggering events.
                // Skip briefly after a user click: Windows needs a moment before SystemStatusFlag reflects the change.
                if (Environment.TickCount64 - _lastUserBatterySaverInteraction > 4000)
                {
                    _isUpdatingFromSystem = true;
                    BatterySaverToggle.IsChecked = info.IsBatterySaverOn || (info.IsCharging && HardwareService.IsBatterySaverForcedByApp);
                    _isUpdatingFromSystem = false;
                }

                if (info.IsCharging)
                {
                    BatteryPlugIcon.Visibility = Visibility.Visible;
                }
                else
                {
                    BatteryPlugIcon.Visibility = Visibility.Collapsed;
                }

                if (info.IsBatterySaverOn)
                {
                    BatteryFillBar.Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 245, 158, 11));
                }
                else if (!info.IsCharging && info.Percent <= 20)
                {
                    BatteryFillBar.Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 232, 17, 35));
                }
                else
                {
                    if (Application.Current.Resources.TryGetValue("TextFillColorPrimaryBrush", out var brushObj) && brushObj is Brush textBrush)
                    {
                        BatteryFillBar.Background = textBrush;
                    }
                    else
                    {
                        BatteryFillBar.Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 255, 255, 255));
                    }
                }
            }
            catch { }
        }

        private void SettingsButton_Click(object sender, RoutedEventArgs e)
        {
            this.Close();
            try
            {
                new Views.SettingsWindow().Activate();
            }
            catch
            {
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("ms-settings:") { UseShellExecute = true });
            }
        }

        private void OnHardwareVolumeChanged(int newVolume)
        {
            if (Environment.TickCount64 - _lastUserVolumeInteraction < 500) return;

            DispatcherQueue.TryEnqueue(() =>
            {
                UpdateAudioIcon();
                if (Math.Abs(VolumeSlider.Value - newVolume) >= 1)
                {
                    _isUpdatingFromSystem = true;
                    VolumeSlider.Value = newVolume;
                    _isUpdatingFromSystem = false;
                }
            });
        }

        private void OnHardwareBrightnessChanged(int newBrightness)
        {
            if (Environment.TickCount64 - _lastUserBrightnessInteraction < 800) return;

            DispatcherQueue.TryEnqueue(() =>
            {
                if (Math.Abs(BrightnessSlider.Value - newBrightness) >= 1)
                {
                    _isUpdatingFromSystem = true;
                    BrightnessSlider.Value = newBrightness;
                    _isUpdatingFromSystem = false;
                }
            });
        }

        private async void LoadCurrentHardwareStates()
        {
            _isUpdatingFromSystem = true;
            
            try
            {
                // Load Volume & Audio Icon
                int volume = HardwareService.GetVolume();
                VolumeSlider.Value = volume;
                UpdateAudioIcon();

                // Load Brightness
                int brightness = HardwareService.GetBrightness();
                BrightnessSlider.Value = brightness;

                // Load Radios
                WifiToggle.IsChecked = await HardwareService.IsWifiEnabledAsync();
                BluetoothToggle.IsChecked = await HardwareService.IsBluetoothEnabledAsync();

                // Load Battery & Saver
                UpdateBatteryStatus();

                // Load Power Mode
                UpdatePowerModeUI();
            }
            finally
            {
                // Attach event handlers only AFTER system values are completely loaded
                VolumeSlider.ValueChanged += VolumeSlider_ValueChanged;
                BrightnessSlider.ValueChanged += BrightnessSlider_ValueChanged;

                WifiToggle.Checked += WifiToggle_Checked;
                WifiToggle.Unchecked += WifiToggle_Unchecked;
                BluetoothToggle.Checked += BluetoothToggle_Checked;
                BluetoothToggle.Unchecked += BluetoothToggle_Unchecked;

                BatterySaverToggle.Checked += BatterySaverToggle_Checked;
                BatterySaverToggle.Unchecked += BatterySaverToggle_Unchecked;

                _isUpdatingFromSystem = false;
            }
        }

        private void OnSettingChanged(object? sender, string settingName)
        {
            if (settingName == "Theme")
            {
                DispatcherQueue.TryEnqueue(ApplyCurrentTheme);
            }
        }

        private void ApplyCurrentTheme()
        {
            try
            {
                ThemeRoot.RequestedTheme = SettingsManager.GetResolvedTheme();
            }
            catch { }
        }

        private void VolumeSlider_ValueChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
        {
            if (!_isUpdatingFromSystem)
            {
                _lastUserVolumeInteraction = Environment.TickCount64;
                HardwareService.SetVolume((int)Math.Round(e.NewValue));
            }
        }

        private void BrightnessSlider_ValueChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
        {
            if (!_isUpdatingFromSystem)
            {
                _lastUserBrightnessInteraction = Environment.TickCount64;
                int val = (int)Math.Round(e.NewValue);
                System.Threading.Tasks.Task.Run(() => HardwareService.SetBrightness(val));
            }
        }

        private async void WifiToggle_Checked(object sender, RoutedEventArgs e)
        {
            if (!_isUpdatingFromSystem) await HardwareService.SetWifiEnabledAsync(true);
        }

        private async void WifiToggle_Unchecked(object sender, RoutedEventArgs e)
        {
            if (!_isUpdatingFromSystem) await HardwareService.SetWifiEnabledAsync(false);
        }

        private async void BluetoothToggle_Checked(object sender, RoutedEventArgs e)
        {
            if (!_isUpdatingFromSystem) await HardwareService.SetBluetoothEnabledAsync(true);
        }

        private async void BluetoothToggle_Unchecked(object sender, RoutedEventArgs e)
        {
            if (!_isUpdatingFromSystem) await HardwareService.SetBluetoothEnabledAsync(false);
        }

        private void OnHardwareAudioDeviceChanged()
        {
            DispatcherQueue.TryEnqueue(() =>
            {
                UpdateAudioIcon();
                if (Environment.TickCount64 - _lastUserVolumeInteraction > 500)
                {
                    _isUpdatingFromSystem = true;
                    VolumeSlider.Value = HardwareService.GetVolume();
                    _isUpdatingFromSystem = false;
                }
            });
        }

        private void UpdateAudioIcon()
        {
            try
            {
                if (HardwareService.IsMuted())
                {
                    VolumeSpeakerIcon.Glyph = "\xE74F";
                }
                else
                {
                    VolumeSpeakerIcon.Glyph = HardwareService.GetCurrentAudioDeviceIcon();
                }
            }
            catch { }
        }

        private void VolumeMuteButton_Click(object sender, RoutedEventArgs e)
        {
            HardwareService.ToggleMute();
            UpdateAudioIcon();
        }

        private void AudioDevicesFlyout_Opening(object? sender, object e)
        {
            PopulateAudioDevicesMenu();
        }

        private void AudioOutputButton_Click(object sender, RoutedEventArgs e)
        {
            PopulateAudioDevicesMenu();
        }

        private void PopulateAudioDevicesMenu()
        {
            try
            {
                AudioDevicesFlyout.Items.Clear();

                var devices = HardwareService.GetAudioOutputDevices();
                foreach (var device in devices)
                {
                    var item = new RadioMenuFlyoutItem
                    {
                        Text = device.Name,
                        IsChecked = device.IsDefault,
                        GroupName = "AudioOutputDevices",
                        Tag = device.Id,
                        Icon = new FontIcon { Glyph = device.IconGlyph, FontSize = 16 }
                    };

                    item.Click += (s, args) =>
                    {
                        if (s is RadioMenuFlyoutItem clicked && clicked.Tag is string devId)
                        {
                            HardwareService.SetDefaultAudioOutputDevice(devId);
                            UpdateAudioIcon();
                            _isUpdatingFromSystem = true;
                            VolumeSlider.Value = HardwareService.GetVolume();
                            _isUpdatingFromSystem = false;
                        }
                    };

                    AudioDevicesFlyout.Items.Add(item);
                }

                if (devices.Count > 0)
                {
                    AudioDevicesFlyout.Items.Add(new MenuFlyoutSeparator());
                }

                var settingsItem = new MenuFlyoutItem
                {
                    Text = "Meer geluidsinstellingen",
                    Icon = new FontIcon { Glyph = "\xE713", FontSize = 14 }
                };
                settingsItem.Click += (s, args) =>
                {
                    this.Close();
                    try
                    {
                        System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("ms-settings:sound") { UseShellExecute = true });
                    }
                    catch { }
                };
                AudioDevicesFlyout.Items.Add(settingsItem);
            }
            catch { }
        }

        private void BatterySaverToggle_Checked(object sender, RoutedEventArgs e) => ApplyBatterySaverToggle(true);

        private void BatterySaverToggle_Unchecked(object sender, RoutedEventArgs e) => ApplyBatterySaverToggle(false);

        private void ApplyBatterySaverToggle(bool enable)
        {
            if (_isUpdatingFromSystem) return;

            _lastUserBatterySaverInteraction = Environment.TickCount64;
            if (!HardwareService.SetBatterySaverEnabled(enable))
            {
                // Failed to apply: put the toggle back to the real state right away
                _lastUserBatterySaverInteraction = 0;
                UpdateBatteryStatus();
            }
        }

        private void PowerModeButton_Click(object sender, RoutedEventArgs e)
        {
            PopulatePowerModeMenu();
        }

        private void PowerModeFlyout_Opening(object? sender, object e)
        {
            PopulatePowerModeMenu();
        }

        private void PopulatePowerModeMenu()
        {
            try
            {
                PowerModeFlyout.Items.Clear();

                var currentMode = HardwareService.GetCurrentPowerMode();

                var modes = new[]
                {
                    (HardwareService.SystemPowerMode.BestPowerEfficiency, "Beste energie-efficiëntie", "\xE8BE"),
                    (HardwareService.SystemPowerMode.Balanced, "Gebalanceerd", "\xE7E3"),
                    (HardwareService.SystemPowerMode.BestPerformance, "Beste prestaties", "\xEC4A")
                };

                foreach (var (mode, label, glyph) in modes)
                {
                    var radioItem = new RadioMenuFlyoutItem
                    {
                        Text = label,
                        IsChecked = (mode == currentMode),
                        GroupName = "PowerModeGroup",
                        Icon = new FontIcon { Glyph = glyph, FontSize = 16 }
                    };

                    radioItem.Click += (s, args) =>
                    {
                        HardwareService.SetPowerMode(mode);
                        UpdatePowerModeUI();
                    };

                    PowerModeFlyout.Items.Add(radioItem);
                }

                PowerModeFlyout.Items.Add(new MenuFlyoutSeparator());

                var morePowerSettings = new MenuFlyoutItem
                {
                    Text = "Meer energie-instellingen",
                    Icon = new FontIcon { Glyph = "\xE713", FontSize = 14 }
                };
                morePowerSettings.Click += (s, args) =>
                {
                    this.Close();
                    try
                    {
                        System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("ms-settings:powersleep") { UseShellExecute = true });
                    }
                    catch { }
                };
                PowerModeFlyout.Items.Add(morePowerSettings);
            }
            catch { }
        }

        private void UpdatePowerModeUI()
        {
            try
            {
                var mode = HardwareService.GetCurrentPowerMode();
                PowerModeSubtext.Text = HardwareService.GetPowerModeDisplayName(mode);
                PowerModeIcon.Glyph = HardwareService.GetPowerModeGlyph(mode);
            }
            catch { }
        }

        private void OnHardwarePowerModeChanged(HardwareService.SystemPowerMode mode)
        {
            DispatcherQueue.TryEnqueue(() =>
            {
                UpdatePowerModeUI();
            });
        }
    }
}
