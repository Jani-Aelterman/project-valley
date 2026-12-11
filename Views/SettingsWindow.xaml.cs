using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace NextValleyDock.Views
{
    public sealed partial class SettingsWindow : WinUIEx.WindowEx
    {
        private bool _isLoadingSettings = true;
        private bool _isRecordingShortcut = false;

        public SettingsWindow()
        {
            _isLoadingSettings = true;
            this.InitializeComponent();
            string iconPath = System.IO.Path.Combine(System.AppContext.BaseDirectory, "Assets", "Project-Valley-Logo-Rounded.ico");
            this.AppWindow.SetIcon(iconPath);
            this.ExtendsContentIntoTitleBar = true;

            // Mica backdrop
            this.SystemBackdrop = new Microsoft.UI.Xaml.Media.MicaBackdrop();

            // Select first nav item
            NavView.SelectedItem = GeneralItem;

            CheckStartupStatus();

            // Load settings via SettingsManager
            ShowBatteryPercentageToggle.IsOn = Helpers.SettingsManager.ShowBatteryPercentage;
            ShowTopPanelToggle.IsOn = Helpers.SettingsManager.ShowTopPanel;
            UseNativeTopPanelToggle.IsOn = Helpers.SettingsManager.UseNativeTopPanel;
            PanelLayoutCard.Opacity = Helpers.SettingsManager.UseNativeTopPanel ? 1.0 : 0.55;
            PanelLayoutCard.IsHitTestVisible = Helpers.SettingsManager.UseNativeTopPanel;
            RebuildPanelLayoutEditor();
            ShowDockToggle.IsOn = Helpers.SettingsManager.ShowDock;
            HideTaskbarToggle.IsOn = Helpers.SettingsManager.HideTaskbar;
            UseCustomTrayMenuToggle.IsOn = Helpers.SettingsManager.UseCustomTrayMenu;
            UseCustomActionCenterToggle.IsOn = Helpers.SettingsManager.UseCustomActionCenter;
            UseNativeActionCenterToggle.IsOn = Helpers.SettingsManager.UseNativeActionCenter;
            UseNativeActionCenterToggle.IsEnabled = UseCustomActionCenterToggle.IsOn;

            // Load FluidDock settings
            DockAutoHideToggle.IsOn = Helpers.SettingsManager.DockAutoHide;
            DockReserveSpaceToggle.IsOn = Helpers.SettingsManager.DockReserveSpace;
            DockShowPreviewsToggle.IsOn = Helpers.SettingsManager.DockShowPreviews;
            DockShowMediaPlayerToggle.IsOn = Helpers.SettingsManager.DockShowMediaPlayer;
            DockMultiMonitorToggle.IsOn = Helpers.SettingsManager.DockMultiMonitor;
            DockStartMenuToggle.IsOn = Helpers.SettingsManager.DockStartMenu;

            // Load Search & Copilot edge glow settings
            SearchEnabledToggle.IsOn = Helpers.SettingsManager.SearchEnabled;
            SearchEdgeGlowToggle.IsOn = Helpers.SettingsManager.SearchEdgeGlow;
            UpdateSearchShortcutLabel();
            ThemeRoot.PreviewKeyDown += ThemeRoot_PreviewKeyDown;

            SelectComboBoxByTag(DockPositionComboBox, Helpers.SettingsManager.DockPosition.ToString());
            SelectComboBoxByTag(DockCornersComboBox, Helpers.SettingsManager.DockCorners.ToString());

            DockIconSizeSlider.Value = Helpers.SettingsManager.DockIconSize;
            DockIconSizeValue.Text = $"{Helpers.SettingsManager.DockIconSize} px";
            DockIconSpacingSlider.Value = Helpers.SettingsManager.DockIconSpacing;
            DockIconSpacingValue.Text = $"{Helpers.SettingsManager.DockIconSpacing} px";

            DockGlassBlurSlider.Value = Helpers.SettingsManager.DockGlassBlur;
            DockGlassBlurValue.Text = $"{Helpers.SettingsManager.DockGlassBlur}";
            DockGlassOpacitySlider.Value = Helpers.SettingsManager.DockGlassOpacity;
            DockGlassOpacityValue.Text = $"{Helpers.SettingsManager.DockGlassOpacity}%";
            DockGlassSaturationSlider.Value = Helpers.SettingsManager.DockGlassSaturation;
            DockGlassSaturationValue.Text = $"{Helpers.SettingsManager.DockGlassSaturation}%";
            DockGlassEdgeLightSlider.Value = Helpers.SettingsManager.DockGlassEdgeLight;
            DockGlassEdgeLightValue.Text = $"{Helpers.SettingsManager.DockGlassEdgeLight}%";

            LatTextBox.Text = Helpers.SettingsManager.Latitude;
            LonTextBox.Text = Helpers.SettingsManager.Longitude;
            
            PanelHeightBox.Value = Helpers.SettingsManager.PanelHeight;

            // Load language setting
            SelectComboBoxByTag(LanguageComboBox, Helpers.SettingsManager.Language);

            // Load theme setting
            SelectComboBoxByTag(ThemeComboBox, Helpers.SettingsManager.Theme);

            _isLoadingSettings = false;

            Helpers.SettingsManager.SettingChanged += OnSettingChanged;
            this.Closed += (s, e) => Helpers.SettingsManager.SettingChanged -= OnSettingChanged;
        }

        private static void SelectComboBoxByTag(ComboBox comboBox, string tag)
        {
            foreach (ComboBoxItem item in comboBox.Items)
            {
                if (item.Tag is string itemTag && itemTag == tag)
                {
                    comboBox.SelectedItem = item;
                    break;
                }
            }
        }

        private void OnSettingChanged(object? sender, string settingName)
        {
            if (settingName == "Theme")
            {
                DispatcherQueue.TryEnqueue(() => 
                {
                    try
                    {
                        ThemeRoot.RequestedTheme = Helpers.SettingsManager.GetResolvedTheme();
                    }
                    catch (Exception ex)
                    {
                        System.IO.File.AppendAllText("theme_crash.log", "SettingsWindow Theme crash: " + ex.ToString() + "\n");
                    }
                });
            }
            else if (settingName == "DockPositionExternal")
            {
                DispatcherQueue.TryEnqueue(() =>
                {
                    _isLoadingSettings = true;
                    SelectComboBoxByTag(DockPositionComboBox, Helpers.SettingsManager.DockPosition.ToString());
                    _isLoadingSettings = false;
                });
            }
        }

        private const string RunKey = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run";
        private const string AppName = "NextValleyDock";

        private void CheckStartupStatus()
        {
            try
            {
                using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(RunKey, false);
                if (key?.GetValue(AppName) != null)
                    StartAtBootToggle.IsOn = true;
            }
            catch { }
        }

        private void ToggleStartAtBoot_Toggled(object sender, RoutedEventArgs e)
        {
            try
            {
                using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(RunKey, true);
                if (key == null) return;

                if (StartAtBootToggle.IsOn)
                {
                    var module = System.Diagnostics.Process.GetCurrentProcess().MainModule;
                    if (module != null)
                        key.SetValue(AppName, $"\"{module.FileName}\"");
                }
                else
                {
                    key.DeleteValue(AppName, false);
                }
            }
            catch { }
        }

        private void ToggleBatteryPercentage_Toggled(object sender, RoutedEventArgs e)
        {
            Helpers.SettingsManager.ShowBatteryPercentage = ShowBatteryPercentageToggle.IsOn;
        }

        private void ToggleShowTopPanel_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.ShowTopPanel = ShowTopPanelToggle.IsOn;
        }

        private void ToggleUseNativeTopPanel_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            bool on = UseNativeTopPanelToggle.IsOn;
            Helpers.SettingsManager.UseNativeTopPanel = on;
            if (PanelLayoutCard != null)
            {
                PanelLayoutCard.Opacity = on ? 1.0 : 0.55;
                PanelLayoutCard.IsHitTestVisible = on;
            }
        }

        private static readonly string[] AllPanelModuleKeys = { "weather", "search", "appname", "tray", "actioncenter", "datetime" };

        private static System.Collections.Generic.List<string> ParsePanelZone(string csv)
        {
            var list = new System.Collections.Generic.List<string>();
            if (string.IsNullOrWhiteSpace(csv)) return list;
            foreach (var raw in csv.Split(',', StringSplitOptions.RemoveEmptyEntries))
            {
                string tok = raw.Trim().ToLowerInvariant();
                if (Array.IndexOf(AllPanelModuleKeys, tok) >= 0 && !list.Contains(tok))
                    list.Add(tok);
            }
            return list;
        }

        private static (string Name, string Glyph, string BgHex) GetPanelModuleMeta(string key, bool nl) => key switch
        {
            "weather" => (nl ? "Weer" : "Weather", "\uE753", "#0284C7"),
            "search" => (nl ? "Zoeken" : "Search", "\uE721", "#2563EB"),
            "appname" => (nl ? "Actieve app" : "Active app", "\uE737", "#7C3AED"),
            "tray" => (nl ? "Systeemvak" : "System tray", "\uE70D", "#4B5563"),
            "actioncenter" => (nl ? "Actiecentrum" : "Action center", "\uE909", "#059669"),
            "datetime" => (nl ? "Datum & tijd" : "Date & time", "\uE787", "#D97706"),
            _ => (key, "\uE713", "#4B5563")
        };

        private static Microsoft.UI.Xaml.Media.SolidColorBrush BrushFromHex(string hex)
        {
            byte r = Convert.ToByte(hex.Substring(1, 2), 16);
            byte g = Convert.ToByte(hex.Substring(3, 2), 16);
            byte b = Convert.ToByte(hex.Substring(5, 2), 16);
            return new Microsoft.UI.Xaml.Media.SolidColorBrush(Windows.UI.Color.FromArgb(255, r, g, b));
        }

        private void RebuildPanelLayoutEditor()
        {
            if (PanelModulesList == null) return;
            PanelModulesList.Children.Clear();

            bool nl = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName
                .Equals("nl", StringComparison.OrdinalIgnoreCase);

            var left = ParsePanelZone(Helpers.SettingsManager.PanelLeftModules);
            var center = ParsePanelZone(Helpers.SettingsManager.PanelCenterModules);
            var right = ParsePanelZone(Helpers.SettingsManager.PanelRightModules);

            // Deduplicate across zones
            var seen = new System.Collections.Generic.HashSet<string>();
            left.RemoveAll(m => !seen.Add(m));
            center.RemoveAll(m => !seen.Add(m));
            right.RemoveAll(m => !seen.Add(m));
            var hidden = new System.Collections.Generic.List<string>();
            foreach (var k in AllPanelModuleKeys)
            {
                if (!seen.Contains(k)) hidden.Add(k);
            }

            void SaveZones()
            {
                Helpers.SettingsManager.PanelLeftModules = string.Join(",", left);
                Helpers.SettingsManager.PanelCenterModules = string.Join(",", center);
                Helpers.SettingsManager.PanelRightModules = string.Join(",", right);
                RebuildPanelLayoutEditor();
            }

            void AddZoneRows(System.Collections.Generic.List<string> zoneList, string zoneTag, string zoneTitle)
            {
                if (zoneList.Count == 0) return;
                PanelModulesList.Children.Add(new TextBlock
                {
                    Text = zoneTitle,
                    FontSize = 12,
                    FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
                    Margin = new Thickness(2, 4, 0, 2),
                    Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["TextFillColorSecondaryBrush"]
                });

                for (int idx = 0; idx < zoneList.Count; idx++)
                {
                    string modKey = zoneList[idx];
                    int curIdx = idx;
                    var (modName, glyph, bgHex) = GetPanelModuleMeta(modKey, nl);

                    var row = new Grid { ColumnSpacing = 10, Padding = new Thickness(8, 6, 8, 6) };
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                    var badge = new Border
                    {
                        Width = 28,
                        Height = 28,
                        CornerRadius = new CornerRadius(6),
                        Background = BrushFromHex(bgHex),
                        Child = new FontIcon
                        {
                            Glyph = glyph,
                            FontSize = 13,
                            Foreground = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.White)
                        }
                    };
                    Grid.SetColumn(badge, 0);
                    row.Children.Add(badge);

                    var label = new TextBlock
                    {
                        Text = modName,
                        FontSize = 13,
                        VerticalAlignment = VerticalAlignment.Center
                    };
                    Grid.SetColumn(label, 1);
                    row.Children.Add(label);

                    bool canReorder = zoneTag != "hidden";
                    var upBtn = new Button
                    {
                        Padding = new Thickness(6, 4, 6, 4),
                        IsEnabled = canReorder && curIdx > 0,
                        Content = new FontIcon { Glyph = "\uE70E", FontSize = 11 }
                    };
                    upBtn.Click += (_, _) =>
                    {
                        if (curIdx <= 0) return;
                        (zoneList[curIdx - 1], zoneList[curIdx]) = (zoneList[curIdx], zoneList[curIdx - 1]);
                        SaveZones();
                    };
                    Grid.SetColumn(upBtn, 2);
                    row.Children.Add(upBtn);

                    var downBtn = new Button
                    {
                        Padding = new Thickness(6, 4, 6, 4),
                        IsEnabled = canReorder && curIdx + 1 < zoneList.Count,
                        Content = new FontIcon { Glyph = "\uE70D", FontSize = 11 }
                    };
                    downBtn.Click += (_, _) =>
                    {
                        if (curIdx + 1 >= zoneList.Count) return;
                        (zoneList[curIdx + 1], zoneList[curIdx]) = (zoneList[curIdx], zoneList[curIdx + 1]);
                        SaveZones();
                    };
                    Grid.SetColumn(downBtn, 3);
                    row.Children.Add(downBtn);

                    var combo = new ComboBox { MinWidth = 115 };
                    combo.Items.Add(new ComboBoxItem { Content = nl ? "Links" : "Left", Tag = "left" });
                    combo.Items.Add(new ComboBoxItem { Content = nl ? "Midden" : "Center", Tag = "center" });
                    combo.Items.Add(new ComboBoxItem { Content = nl ? "Rechts" : "Right", Tag = "right" });
                    combo.Items.Add(new ComboBoxItem { Content = nl ? "Uit" : "Hidden", Tag = "hidden" });
                    SelectComboBoxByTag(combo, zoneTag);
                    combo.SelectionChanged += (_, _) =>
                    {
                        if (combo.SelectedItem is ComboBoxItem ci && ci.Tag is string target && target != zoneTag)
                        {
                            left.Remove(modKey);
                            center.Remove(modKey);
                            right.Remove(modKey);
                            if (target == "left") left.Add(modKey);
                            else if (target == "center") center.Add(modKey);
                            else if (target == "right") right.Add(modKey);
                            SaveZones();
                        }
                    };
                    Grid.SetColumn(combo, 4);
                    row.Children.Add(combo);

                    var card = new Border
                    {
                        CornerRadius = new CornerRadius(6),
                        Background = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["LayerFillColorDefaultBrush"],
                        BorderBrush = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                        BorderThickness = new Thickness(1),
                        Child = row
                    };
                    PanelModulesList.Children.Add(card);
                }
            }

            AddZoneRows(left, "left", nl ? "Links" : "Left");
            AddZoneRows(center, "center", nl ? "Midden" : "Center");
            AddZoneRows(right, "right", nl ? "Rechts" : "Right");
            AddZoneRows(hidden, "hidden", nl ? "Verborgen" : "Hidden");
        }

        private void ResetPanelLayoutButton_Click(object sender, RoutedEventArgs e)
        {
            Helpers.SettingsManager.PanelLeftModules = "weather";
            Helpers.SettingsManager.PanelCenterModules = "search,appname";
            Helpers.SettingsManager.PanelRightModules = "tray,actioncenter,datetime";
            RebuildPanelLayoutEditor();
        }

        private void ToggleShowDock_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.ShowDock = ShowDockToggle.IsOn;
        }

        private void ToggleHideTaskbar_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.HideTaskbar = HideTaskbarToggle.IsOn;
        }

        private void DockAutoHideToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockAutoHide = DockAutoHideToggle.IsOn;
        }

        private void DockReserveSpaceToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockReserveSpace = DockReserveSpaceToggle.IsOn;
        }

        private void DockShowPreviewsToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockShowPreviews = DockShowPreviewsToggle.IsOn;
        }

        private void DockShowMediaPlayerToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockShowMediaPlayer = DockShowMediaPlayerToggle.IsOn;
        }

        private void DockMultiMonitorToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockMultiMonitor = DockMultiMonitorToggle.IsOn;
        }

        private void DockStartMenuToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockStartMenu = DockStartMenuToggle.IsOn;
        }

        private void SearchEnabledToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.SearchEnabled = SearchEnabledToggle.IsOn;
        }

        private void SearchEdgeGlowToggle_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.SearchEdgeGlow = SearchEdgeGlowToggle.IsOn;
        }

        private void UpdateSearchShortcutLabel()
        {
            if (_isRecordingShortcut)
            {
                bool nl = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName.Equals("nl", System.StringComparison.OrdinalIgnoreCase);
                SearchShortcutButton.Content = nl ? "Druk sneltoets…" : "Press shortcut…";
            }
            else
            {
                SearchShortcutButton.Content = Helpers.SettingsManager.FormatShortcut(
                    Helpers.SettingsManager.SearchShortcutModifiers,
                    Helpers.SettingsManager.SearchShortcutKey);
            }
        }

        private void SearchShortcutButton_Click(object sender, RoutedEventArgs e)
        {
            _isRecordingShortcut = !_isRecordingShortcut;
            UpdateSearchShortcutLabel();
        }

        private void ResetSearchShortcutButton_Click(object sender, RoutedEventArgs e)
        {
            _isRecordingShortcut = false;
            Helpers.SettingsManager.SearchShortcutModifiers = 1; // Alt
            Helpers.SettingsManager.SearchShortcutKey = 0x20;    // Space
            UpdateSearchShortcutLabel();
        }

        private void ThemeRoot_PreviewKeyDown(object sender, Microsoft.UI.Xaml.Input.KeyRoutedEventArgs e)
        {
            if (!_isRecordingShortcut) return;

            var key = e.Key;
            if (key == Windows.System.VirtualKey.Escape)
            {
                _isRecordingShortcut = false;
                UpdateSearchShortcutLabel();
                e.Handled = true;
                return;
            }

            // Ignore bare modifier presses until a main key is pressed
            if (key == Windows.System.VirtualKey.Control ||
                key == Windows.System.VirtualKey.LeftControl ||
                key == Windows.System.VirtualKey.RightControl ||
                key == Windows.System.VirtualKey.Menu ||
                key == Windows.System.VirtualKey.LeftMenu ||
                key == Windows.System.VirtualKey.RightMenu ||
                key == Windows.System.VirtualKey.Shift ||
                key == Windows.System.VirtualKey.LeftShift ||
                key == Windows.System.VirtualKey.RightShift ||
                key == Windows.System.VirtualKey.LeftWindows ||
                key == Windows.System.VirtualKey.RightWindows)
            {
                return;
            }

            int mods = 0;
            var down = Windows.UI.Core.CoreVirtualKeyStates.Down;
            if ((Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(Windows.System.VirtualKey.Menu) & down) == down) mods |= 1;
            if ((Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(Windows.System.VirtualKey.Control) & down) == down) mods |= 2;
            if ((Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(Windows.System.VirtualKey.Shift) & down) == down) mods |= 4;
            if ((Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(Windows.System.VirtualKey.LeftWindows) & down) == down ||
                (Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(Windows.System.VirtualKey.RightWindows) & down) == down) mods |= 8;

            // Require at least one modifier so normal typing is never captured as a global shortcut
            if (mods == 0)
            {
                e.Handled = true;
                return;
            }

            int vk = (int)key;
            _isRecordingShortcut = false;
            Helpers.SettingsManager.SearchShortcutModifiers = mods;
            Helpers.SettingsManager.SearchShortcutKey = vk;
            UpdateSearchShortcutLabel();
            e.Handled = true;
        }

        private void DockPositionComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            if (_isLoadingSettings) return;
            if (DockPositionComboBox.SelectedItem is ComboBoxItem item && item.Tag is string s && int.TryParse(s, out int pos))
            {
                Helpers.SettingsManager.DockPosition = pos;
            }
        }

        private void DockCornersComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            if (_isLoadingSettings) return;
            if (DockCornersComboBox.SelectedItem is ComboBoxItem item && item.Tag is string s && int.TryParse(s, out int corners))
            {
                Helpers.SettingsManager.DockCorners = corners;
            }
        }

        private void DockIconSizeSlider_ValueChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
        {
            int val = (int)Math.Round(e.NewValue);
            if (DockIconSizeValue != null) DockIconSizeValue.Text = $"{val} px";
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockIconSize = val;
        }

        private void DockIconSpacingSlider_ValueChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
        {
            int val = (int)Math.Round(e.NewValue);
            if (DockIconSpacingValue != null) DockIconSpacingValue.Text = $"{val} px";
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.DockIconSpacing = val;
        }

        private void DockGlassSlider_ValueChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
        {
            int val = (int)Math.Round(e.NewValue);
            if (ReferenceEquals(sender, DockGlassBlurSlider))
            {
                if (DockGlassBlurValue != null) DockGlassBlurValue.Text = $"{val}";
                if (!_isLoadingSettings) Helpers.SettingsManager.DockGlassBlur = val;
            }
            else if (ReferenceEquals(sender, DockGlassOpacitySlider))
            {
                if (DockGlassOpacityValue != null) DockGlassOpacityValue.Text = $"{val}%";
                if (!_isLoadingSettings) Helpers.SettingsManager.DockGlassOpacity = val;
            }
            else if (ReferenceEquals(sender, DockGlassSaturationSlider))
            {
                if (DockGlassSaturationValue != null) DockGlassSaturationValue.Text = $"{val}%";
                if (!_isLoadingSettings) Helpers.SettingsManager.DockGlassSaturation = val;
            }
            else if (ReferenceEquals(sender, DockGlassEdgeLightSlider))
            {
                if (DockGlassEdgeLightValue != null) DockGlassEdgeLightValue.Text = $"{val}%";
                if (!_isLoadingSettings) Helpers.SettingsManager.DockGlassEdgeLight = val;
            }
        }

        private void ToggleUseCustomTrayMenu_Toggled(object sender, RoutedEventArgs e)
        {
            Helpers.SettingsManager.UseCustomTrayMenu = UseCustomTrayMenuToggle.IsOn;
        }

        private void ToggleUseCustomActionCenter_Toggled(object sender, RoutedEventArgs e)
        {
            Helpers.SettingsManager.UseCustomActionCenter = UseCustomActionCenterToggle.IsOn;
            if (UseNativeActionCenterToggle != null)
            {
                UseNativeActionCenterToggle.IsEnabled = UseCustomActionCenterToggle.IsOn;
            }
        }

        private void ToggleUseNativeActionCenter_Toggled(object sender, RoutedEventArgs e)
        {
            if (_isLoadingSettings) return;
            Helpers.SettingsManager.UseNativeActionCenter = UseNativeActionCenterToggle.IsOn;
        }

        private void NavView_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
        {
            var tag = (args.SelectedItem as NavigationViewItem)?.Tag?.ToString();

            if (_isRecordingShortcut)
            {
                _isRecordingShortcut = false;
                UpdateSearchShortcutLabel();
            }

            GeneralPage.Visibility      = tag == "General"       ? Visibility.Visible : Visibility.Collapsed;
            PanelPage.Visibility        = tag == "Panel"         ? Visibility.Visible : Visibility.Collapsed;
            DockPage.Visibility         = tag == "Dock"          ? Visibility.Visible : Visibility.Collapsed;
            StartMenuPage.Visibility    = tag == "StartMenu"     ? Visibility.Visible : Visibility.Collapsed;
            SearchPage.Visibility       = tag == "Search"        ? Visibility.Visible : Visibility.Collapsed;
            DynamicDockPage.Visibility  = tag == "DynamicDock"   ? Visibility.Visible : Visibility.Collapsed;
        }

        private void Location_TextChanged(object sender, TextChangedEventArgs e)
        {
            Helpers.SettingsManager.Latitude = LatTextBox.Text;
            Helpers.SettingsManager.Longitude = LonTextBox.Text;
        }

        private void PanelHeightBox_ValueChanged(Microsoft.UI.Xaml.Controls.NumberBox sender, Microsoft.UI.Xaml.Controls.NumberBoxValueChangedEventArgs args)
        {
            if (double.IsNaN(sender.Value)) return;
            Helpers.SettingsManager.PanelHeight = (int)sender.Value;
        }

        private void LanguageComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            if (_isLoadingSettings) return;
            if (LanguageComboBox.SelectedItem is ComboBoxItem item)
            {
                string tag = (string)item.Tag;
                if (Helpers.SettingsManager.Language != tag)
                {
                    Helpers.SettingsManager.Language = tag;
                    // Usually requires restart, can prompt or ignore
                }
            }
        }

        private void ThemeComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            if (_isLoadingSettings) return;
            if (ThemeComboBox.SelectedItem is ComboBoxItem item)
            {
                string tag = (string)item.Tag;
                if (Helpers.SettingsManager.Theme != tag)
                {
                    Helpers.SettingsManager.Theme = tag;
                    // Update theme dynamically
                    try
                    {
                        ThemeRoot.RequestedTheme = Helpers.SettingsManager.GetResolvedTheme();
                    }
                    catch (Exception ex)
                    {
                        System.IO.File.AppendAllText("theme_crash.log", "SettingsWindow ComboBox crash: " + ex.ToString() + "\n");
                    }
                }
            }
        }
    }
}
