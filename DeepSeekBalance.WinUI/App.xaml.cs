using System.Diagnostics;
using DeepSeekBalance.Models;
using DeepSeekBalance.Services;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;

namespace DeepSeekBalance;

/// <summary>
/// App entry point and coordinator: single instance, tray icon, pill,
/// settings window, refresh timer, fullscreen auto-hide, low-balance
/// one-shot notification. All UI work happens on the dispatcher thread;
/// the HTTP fetch itself runs async off-thread.
/// </summary>
public partial class App : Application
{
    public static App? Instance { get; private set; }

    public AppSettings Settings { get; private set; } = new();

    private readonly SettingsStore _store = new();
    private readonly BalanceService _balanceService = new();
    private TrayIcon? _tray;
    private PillWindow? _pill;
    private SettingsWindow? _settingsWindow;
    private DispatcherQueue? _dispatcher;
    private DispatcherQueueTimer? _refreshTimer;
    private DispatcherQueueTimer? _fullscreenTimer;
    private BalanceResult? _lastResult;
    private bool _refreshing;
    private bool _wasLow;
    private bool _exiting;

    private Mutex? _singleInstanceMutex;
    private EventWaitHandle? _showSettingsEvent;

    public App()
    {
        InitializeComponent();
        Instance = this;
        UnhandledException += (_, e) =>
        {
            // A tray widget should never take the desktop down with it.
            try
            {
                var dir = Path.Combine(
                    Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                    "DeepSeekBalance");
                Directory.CreateDirectory(dir);
                File.AppendAllText(Path.Combine(dir, "crash.log"),
                    $"{DateTime.Now:yyyy-MM-dd HH:mm:ss} HRESULT=0x{e.Exception.HResult:X8} " +
                    $"Message={e.Exception.Message} Inner={e.Exception.InnerException}\n{e.Exception}\n\n");
            }
            catch { }
            e.Handled = true;
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        _dispatcher = DispatcherQueue.GetForCurrentThread();

        // ---- single instance: second launch wakes the first one's settings ----
        _singleInstanceMutex = new Mutex(true, @"Local\DeepSeekBalance.SingleInstance", out var isFirst);
        _showSettingsEvent = new EventWaitHandle(
            false, EventResetMode.AutoReset, @"Local\DeepSeekBalance.ShowSettings");
        if (!isFirst)
        {
            _showSettingsEvent.Set();
            Exit();
            return;
        }
        StartShowSettingsListener();

        // ---- settings + autostart self-heal ----
        var firstRun = !_store.ConfigExists;
        Settings = _store.Load();
        if (firstRun)
        {
            Settings.Autostart = true;
            _store.Save(Settings);
        }
        AutostartService.Apply(Settings.Autostart);

        // ---- windows ----
        _pill = new PillWindow();
        if (Settings.HasPos)
            _pill.MoveTo(Settings.PosX, Settings.PosY);
        else
            _pill.MoveToDefaultPosition();
        if (Settings.ShowPill)
            _pill.ShowNoActivate();

        _settingsWindow = new SettingsWindow();

        // ---- tray ----
        _tray = new TrayIcon
        {
            IsPillShown = () => Settings.ShowPill,
            IsAutostartOn = () => Settings.Autostart,
        };
        _tray.RefreshRequested += RequestRefresh;
        _tray.SettingsRequested += ShowSettings;
        _tray.TogglePillRequested += () =>
        {
            Settings.ShowPill = !Settings.ShowPill;
            _store.Save(Settings);
            ApplyPillVisibility();
        };
        _tray.ToggleAutostartRequested += () =>
        {
            Settings.Autostart = !Settings.Autostart;
            _store.Save(Settings);
            AutostartService.Apply(Settings.Autostart);
        };
        _tray.OpenPlatformRequested += OpenPlatform;
        _tray.ExitRequested += ExitApp;
        _tray.Create();

        // ---- timers ----
        _refreshTimer = _dispatcher.CreateTimer();
        _refreshTimer.Tick += (_, _) => RequestRefresh();
        RestartRefreshTimer();

        _fullscreenTimer = _dispatcher.CreateTimer();
        _fullscreenTimer.Interval = TimeSpan.FromSeconds(2);
        _fullscreenTimer.Tick += (_, _) => ApplyPillVisibility();
        _fullscreenTimer.Start();

        // First run (or key missing): open settings so the user can paste the key.
        if (firstRun || !_store.HasKey)
            ShowSettings();

        RequestRefresh();
    }

    // ---- public surface used by windows / tray ----

    public void RequestRefresh()
    {
        if (_refreshing || _exiting) return;
        _refreshing = true;
        _ = RefreshAsync();
    }

    public void ShowSettings()
    {
        if (_settingsWindow is null) return;
        _settingsWindow.LoadFromSettings(Settings, _store.LoadKey(), _lastResult);
        _settingsWindow.Activate();
    }

    public void OpenPlatform()
    {
        try
        {
            Process.Start(new ProcessStartInfo("https://platform.deepseek.com/")
            {
                UseShellExecute = true,
            });
        }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            // No browser available; ignore.
        }
    }

    /// <summary>Called by the settings page. Returns false if key storage failed.</summary>
    public bool SaveSettingsAndKey(AppSettings updated, string apiKey)
    {
        if (!_store.SaveKey(apiKey)) return false;

        // Preserve pill position across settings saves.
        updated.HasPos = Settings.HasPos;
        updated.PosX = Settings.PosX;
        updated.PosY = Settings.PosY;
        Settings = updated;
        _store.Save(Settings);

        AutostartService.Apply(Settings.Autostart);
        ApplyPillVisibility();
        RestartRefreshTimer();
        RequestRefresh();
        return true;
    }

    public void SavePillPosition(int x, int y)
    {
        Settings.HasPos = true;
        Settings.PosX = x;
        Settings.PosY = y;
        _store.Save(Settings);
    }

    public void ExitApp()
    {
        _exiting = true;
        _refreshTimer?.Stop();
        _fullscreenTimer?.Stop();
        _tray?.Dispose();
        _settingsWindow?.CloseForExit();
        _pill?.Close();
        _singleInstanceMutex?.ReleaseMutex();
        Exit();
    }

    // ---- internals ----

    private async Task RefreshAsync()
    {
        try
        {
            var result = await _balanceService.FetchAsync(_store.LoadKey());
            _lastResult = result;

            _pill?.UpdateBalance(result, Settings.Threshold);
            _settingsWindow?.UpdateHeaderBalance(result);
            _tray?.UpdateTooltip(result.TooltipText);

            // Low-balance balloon: once per drop below the threshold.
            if (result.Success && result.Primary is not null)
            {
                var isLow = result.Primary.Total < Settings.Threshold;
                if (isLow && !_wasLow)
                {
                    _tray?.ShowBalloon(
                        "DeepSeek 余额不足",
                        $"当前余额 {result.Primary.Symbol}{result.Primary.Total:0.00}，低于提醒阈值 {Settings.Threshold:0.00}。");
                }
                _wasLow = isLow;
            }
        }
        finally
        {
            _refreshing = false;
        }
    }

    private void RestartRefreshTimer()
    {
        if (_refreshTimer is null) return;
        _refreshTimer.Stop();
        _refreshTimer.Interval = TimeSpan.FromSeconds(Settings.IntervalSec);
        _refreshTimer.Start();
    }

    private void ApplyPillVisibility()
    {
        if (_pill is null || _exiting) return;

        var shouldShow = Settings.ShowPill
            && !NativeMethods.IsFullscreenAppActive(WindowHelper.GetHwnd(_pill));

        if (shouldShow && !_pill.IsVisible)
            _pill.ShowNoActivate();
        else if (!shouldShow && _pill.IsVisible)
            _pill.HidePill();
    }

    private void StartShowSettingsListener()
    {
        var waitHandle = _showSettingsEvent;
        if (waitHandle is null) return;
        var thread = new Thread(() =>
        {
            while (!_exiting)
            {
                if (waitHandle.WaitOne())
                    _dispatcher?.TryEnqueue(ShowSettings);
            }
        })
        {
            IsBackground = true,
            Name = "ShowSettingsListener",
        };
        thread.Start();
    }
}
