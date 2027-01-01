using Microsoft.Win32;

namespace DeepSeekBalance.Services;

/// <summary>
/// Start-with-Windows via HKCU\...\Run — same value name and quoted-path
/// format as the legacy build. Re-applying on every launch self-heals
/// the path after the exe is moved.
/// </summary>
public static class AutostartService
{
    private const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string ValueName = "DeepSeekBalance";

    public static void Apply(bool enabled)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: true);
            if (key is null) return;

            if (enabled)
            {
                var exePath = Environment.ProcessPath;
                if (!string.IsNullOrEmpty(exePath))
                    key.SetValue(ValueName, $"\"{exePath}\"");
            }
            else
            {
                key.DeleteValue(ValueName, throwOnMissingValue: false);
            }
        }
        catch (Exception ex) when (ex is UnauthorizedAccessException or IOException)
        {
            // Autostart is best-effort; never crash the app over it.
        }
    }
}
