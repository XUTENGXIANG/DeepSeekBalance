using DeepSeekBalance.Models;
using DeepSeekBalance.Services;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;

namespace DeepSeekBalance;

/// <summary>
/// Settings page built from real WinUI 3 controls over a Mica backdrop:
/// PasswordBox (with reveal), preset RadioButtons + custom NumberBox,
/// threshold NumberBox, ToggleSwitches, accent Save button.
/// Closing the window hides it — the app lives in the tray.
/// </summary>
public sealed partial class SettingsWindow : Window
{
    private bool _syncingInterval;
    private bool _allowClose;

    public SettingsWindow()
    {
        InitializeComponent();

        SystemBackdrop = new MicaBackdrop();

        var appWindow = WindowHelper.GetAppWindow(this);
        var scale = WindowHelper.GetScale(this);
        appWindow.Resize(new SizeInt32(
            (int)Math.Round(580 * scale),
            (int)Math.Round(820 * scale)));

        Closed += (_, args) =>
        {
            if (_allowClose) return;
            args.Handled = true;
            appWindow.Hide();
        };
    }

    /// <summary>Called by App right before the window is shown.</summary>
    public void LoadFromSettings(AppSettings settings, string? apiKey, BalanceResult? lastResult)
    {
        KeyPasswordBox.Password = apiKey ?? string.Empty;

        _syncingInterval = true;
        IntervalNumberBox.Value = settings.IntervalSec;
        SyncPresetSelection(settings.IntervalSec);
        _syncingInterval = false;

        ThresholdNumberBox.Value = (double)settings.Threshold;
        AutostartToggle.IsOn = settings.Autostart;
        ShowPillToggle.IsOn = settings.ShowPill;
        HeaderBalanceText.Text = lastResult?.PillText ?? "DS --";
        StatusInfoBar.IsOpen = false;
    }

    public void UpdateHeaderBalance(BalanceResult result) =>
        HeaderBalanceText.Text = result.PillText;

    /// <summary>Really close (app exit), bypassing the hide-on-close behavior.</summary>
    public void CloseForExit()
    {
        _allowClose = true;
        Close();
    }

    private void SyncPresetSelection(int intervalSec)
    {
        var presets = new[] { 30, 60, 300, 900 };
        IntervalPresetRadioButtons.SelectedIndex = Array.IndexOf(presets, intervalSec);
    }

    private void IntervalPreset_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingInterval) return;
        if (IntervalPresetRadioButtons.SelectedItem is RadioButton { Tag: string tag }
            && int.TryParse(tag, out var seconds))
        {
            _syncingInterval = true;
            IntervalNumberBox.Value = seconds;
            _syncingInterval = false;
        }
    }

    private void IntervalNumberBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (_syncingInterval || double.IsNaN(args.NewValue)) return;
        _syncingInterval = true;
        SyncPresetSelection((int)Math.Round(args.NewValue));
        _syncingInterval = false;
    }

    private void Save_Click(object sender, RoutedEventArgs e)
    {
        var key = KeyPasswordBox.Password?.Trim() ?? string.Empty;
        if (key.Length == 0)
        {
            ShowError("请先填写 API Key。");
            return;
        }

        var intervalValue = IntervalNumberBox.Value;
        if (double.IsNaN(intervalValue) || intervalValue < 30 || intervalValue > 3600)
        {
            ShowError("刷新间隔要在 30–3600 秒之间。");
            return;
        }

        var thresholdValue = ThresholdNumberBox.Value;
        if (double.IsNaN(thresholdValue) || thresholdValue < 0)
        {
            ShowError("低余额阈值不能小于 0。");
            return;
        }

        var app = App.Instance;
        if (app is null) return;

        var updated = app.Settings.Clone();
        updated.IntervalSec = (int)Math.Round(intervalValue);
        updated.Threshold = (decimal)thresholdValue;
        updated.Autostart = AutostartToggle.IsOn;
        updated.ShowPill = ShowPillToggle.IsOn;

        if (!app.SaveSettingsAndKey(updated, key))
        {
            ShowError("保存失败：API Key 加密存储出错，请重试。");
            return;
        }

        StatusInfoBar.Severity = InfoBarSeverity.Success;
        StatusInfoBar.Title = "已保存";
        StatusInfoBar.Message = "设置立即生效，正在刷新余额…";
        StatusInfoBar.IsOpen = true;

        WindowHelper.GetAppWindow(this).Hide();
    }

    private void Cancel_Click(object sender, RoutedEventArgs e)
    {
        StatusInfoBar.IsOpen = false;
        WindowHelper.GetAppWindow(this).Hide();
    }

    private void OpenPlatform_Click(object sender, RoutedEventArgs e) =>
        App.Instance?.OpenPlatform();

    private void ShowError(string message)
    {
        StatusInfoBar.Severity = InfoBarSeverity.Error;
        StatusInfoBar.Title = "没保存";
        StatusInfoBar.Message = message;
        StatusInfoBar.IsOpen = true;
    }
}
