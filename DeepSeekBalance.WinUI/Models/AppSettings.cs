namespace DeepSeekBalance.Models;

/// <summary>
/// User settings. Persisted to %APPDATA%\DeepSeekBalance\config.ini in the
/// exact same format the legacy Win32 build used, so switching versions
/// keeps every setting (and the DPAPI key) without re-entering anything.
/// </summary>
public sealed class AppSettings
{
    /// <summary>Auto-refresh interval in seconds. Valid range 30–3600.</summary>
    public int IntervalSec { get; set; } = 300;

    /// <summary>Low-balance warning threshold (in the primary currency).</summary>
    public decimal Threshold { get; set; } = 5m;

    /// <summary>Show the floating pill next to the taskbar.</summary>
    public bool ShowPill { get; set; } = true;

    /// <summary>Start with Windows (HKCU Run key). On by default.</summary>
    public bool Autostart { get; set; } = true;

    /// <summary>Whether the user has dragged the pill to a custom spot.</summary>
    public bool HasPos { get; set; }

    /// <summary>Pill window position in physical pixels.</summary>
    public int PosX { get; set; }
    public int PosY { get; set; }

    public AppSettings Clone() => (AppSettings)MemberwiseClone();

    public void Normalize()
    {
        IntervalSec = Math.Clamp(IntervalSec, 30, 3600);
        if (Threshold < 0) Threshold = 5m;
    }
}
