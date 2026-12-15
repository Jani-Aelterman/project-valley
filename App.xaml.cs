using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Navigation;
using System;

namespace NextValleyDock
{
    /// <summary>
    /// Provides application-specific behavior to supplement the default Application class.
    /// </summary>
    public partial class App : Application
    {
        public App()
        {
            this.InitializeComponent();

            try
            {
                string lang = Helpers.SettingsManager.Language;
                if (lang != "Default")
                {
                    Windows.Globalization.ApplicationLanguages.PrimaryLanguageOverride = lang;
                }
            }
            catch { }
        }

        protected override void OnLaunched(LaunchActivatedEventArgs e)
        {
            try
            {
                if (Program.SettingsOnly)
                {
                    Helpers.SettingsManager.SettingChanged += (_, _) => Helpers.FluidDockService.BroadcastReloadSettings();
                    var sw = new Views.SettingsWindow();
                    sw.Activate();
                    return;
                }

                m_window = new MainWindow();
                WinUIEx.WindowExtensions.SetIcon(m_window, "Assets/Project-Valley-Logo.png");
                bool showLegacyPanel = Helpers.SettingsManager.ShowTopPanel && !Helpers.SettingsManager.UseNativeTopPanel;
                if (showLegacyPanel)
                {
                    m_window.EnsurePanelVisibility();
                    m_window.Activate();
                }
                else
                {
                    m_window.EnsurePanelVisibility();
                }

                // System tray is now handled natively by NextValleyFluidDock (zero Explorer DLL injection)

                Helpers.SettingsManager.SettingChanged += OnSettingChanged;
                ApplyDockSettings();
            }
            catch (Exception ex)
            {
                System.IO.File.WriteAllText(System.IO.Path.Combine(AppContext.BaseDirectory, "startup_error.txt"), ex.ToString());
                System.Diagnostics.Debug.WriteLine($"INIT ERROR: {ex.Message}");
            }
        }

        private void OnSettingChanged(object? sender, string settingName)
        {
            if (settingName == "ShowDock" || settingName == "HideTaskbar" ||
                settingName == "ShowTopPanel" || settingName == "UseNativeTopPanel")
            {
                m_window?.DispatcherQueue.TryEnqueue(() => ApplyDockSettings());
                Helpers.FluidDockService.Instance.NotifySettingsChanged();
            }
            else if (settingName.StartsWith("Dock", StringComparison.Ordinal) ||
                     settingName.StartsWith("Search", StringComparison.Ordinal) ||
                     settingName.StartsWith("Panel", StringComparison.Ordinal) ||
                     settingName == "ShowBatteryPercentage" ||
                     settingName == "UseCustomTrayMenu" ||
                     settingName == "UseCustomActionCenter" ||
                     settingName == "Latitude" ||
                     settingName == "Longitude" ||
                     settingName == "Theme" || settingName == "Language")
            {
                Helpers.FluidDockService.Instance.NotifySettingsChanged();
            }
        }

        private bool _isStartup = true;

        private void ApplyDockSettings()
        {
            bool showDock = Helpers.SettingsManager.ShowDock;
            bool needHost = showDock || (Helpers.SettingsManager.ShowTopPanel && Helpers.SettingsManager.UseNativeTopPanel);

            if (needHost)
            {
                IntPtr parentHwnd = m_window?.MessageHwnd ?? IntPtr.Zero;
                IntPtr topBg = m_window?.TopPanelBackdropHwnd ?? IntPtr.Zero;
                IntPtr dockBg = m_window?.DockBackdropHwnd ?? IntPtr.Zero;
                Helpers.FluidDockService.Instance.Start(parentHwnd, topBg, dockBg);
            }
            else
            {
                if (!_isStartup)
                {
                    Helpers.TaskbarManager.Show();
                }
                Helpers.FluidDockService.Instance.Stop();
            }

            _isStartup = false;
        }

        private MainWindow? m_window;

        /// <summary>
        /// Invoked when Navigation to a certain page fails
        /// </summary>
        /// <param name="sender">The Frame which failed navigation</param>
        /// <param name="e">Details about the navigation failure</param>
        void OnNavigationFailed(object sender, NavigationFailedEventArgs e)
        {
            throw new Exception("Failed to load Page " + e.SourcePageType.FullName);
        }
    }
}
