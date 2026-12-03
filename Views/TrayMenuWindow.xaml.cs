using Microsoft.UI.Xaml;
using NextValleyDock.Helpers;
using WinUIEx;

namespace NextValleyDock.Views
{
    public sealed partial class TrayMenuWindow : WindowEx
    {
        public System.Collections.ObjectModel.ObservableCollection<TrayIconData> TrayIcons => TrayService.Instance.Icons;

        public TrayMenuWindow()
        {
            this.InitializeComponent();

            this.SystemBackdrop = new Helpers.AlwaysActiveDesktopAcrylic();

            this.IsTitleBarVisible = false;

            ApplyCurrentTheme();

            SettingsManager.SettingChanged += OnSettingChanged;
            this.Closed += (s, e) => SettingsManager.SettingChanged -= OnSettingChanged;
            
            this.Activated += TrayMenuWindow_Activated;

            UpdateWindowSize();
            TrayIcons.CollectionChanged += (s, e) => UpdateWindowSize();
        }

        public void UpdateWindowSize()
        {
            var appWindow = this.AppWindow;
            if (appWindow != null)
            {
                int iconCount = TrayIcons.Count;
                if (iconCount == 0) iconCount = 0; // Show empty or small

                int maxCols = 6;
                int columns = Math.Min(iconCount > 0 ? iconCount : 1, maxCols);
                int rows = (int)Math.Ceiling((double)iconCount / (double)maxCols);
                if (rows == 0) rows = 1;
                
                int paddingX = 24; // Padding for border and margins
                int paddingY = 24;
                
                int itemSize = 44; // 40 width + 4 margin
                int windowWidth = (columns * itemSize) + paddingX;
                int windowHeight = (rows * itemSize) + paddingY;

                double scale = WinUIEx.WindowExtensions.GetDpiForWindow(this) / 96.0;
                
                var displayArea = Microsoft.UI.Windowing.DisplayArea.GetFromWindowId(this.AppWindow.Id, Microsoft.UI.Windowing.DisplayAreaFallback.Primary);
                var workArea = displayArea.WorkArea;

                // Position relative to the tray button in MainWindow
                // For now, let's put it at the top right area if panel is shown
                int x = workArea.X + workArea.Width - (int)(windowWidth * scale) - 12;
                int y = workArea.Y + 12;
                
                if (Helpers.SettingsManager.ShowTopPanel)
                {
                    y = workArea.Y + Helpers.SettingsManager.PanelHeight + 8;
                }
                else
                {
                    // If no top panel, maybe it's at the bottom?
                    y = workArea.Y + workArea.Height - (int)(windowHeight * scale) - 12;
                }

                appWindow.MoveAndResize(new Windows.Graphics.RectInt32(x, y, (int)(windowWidth * scale), (int)(windowHeight * scale)));
            }
        }

        private void TrayMenuWindow_Activated(object sender, WindowActivatedEventArgs args)
        {
            if (args.WindowActivationState == WindowActivationState.Deactivated)
            {
                this.Close();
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
    }
}
