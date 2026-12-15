using Microsoft.UI.Dispatching;
using System;
using System.Threading;

namespace NextValleyDock
{
    public static class Program
    {
        public static bool SettingsOnly { get; private set; }

        [STAThread]
        static void Main(string[] args)
        {
            foreach (var arg in args)
            {
                if (string.Equals(arg, "--settings-only", StringComparison.OrdinalIgnoreCase))
                {
                    SettingsOnly = true;
                    break;
                }
            }

            global::WinRT.ComWrappersSupport.InitializeComWrappers();
            global::Microsoft.UI.Xaml.Application.Start((p) => {
                var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
                SynchronizationContext.SetSynchronizationContext(context);
                new App();
            });
        }
    }
}
