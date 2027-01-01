using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using DeepSeekBalance.Models;

namespace DeepSeekBalance.Services;

/// <summary>
/// Persists settings and the API key under %APPDATA%\DeepSeekBalance\.
/// File names and formats are identical to the legacy Win32 build:
///   config.ini  [settings] intervalSec / threshold / showPill /
///               autostart / hasPos / posX / posY
///   key.dat     DPAPI (current user) blob of the key's UTF-8 bytes,
///               no entropy — decryptable by either build.
/// </summary>
public sealed class SettingsStore
{
    public string AppDir { get; }
    public string ConfigPath { get; }
    public string KeyPath { get; }

    public SettingsStore()
    {
        var appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        AppDir = Path.Combine(appData, "DeepSeekBalance");
        Directory.CreateDirectory(AppDir);
        ConfigPath = Path.Combine(AppDir, "config.ini");
        KeyPath = Path.Combine(AppDir, "key.dat");
    }

    public bool ConfigExists => File.Exists(ConfigPath);
    public bool HasKey => File.Exists(KeyPath) && new FileInfo(KeyPath).Length > 0;

    public AppSettings Load()
    {
        var settings = new AppSettings();
        if (!ConfigExists) return settings;

        try
        {
            foreach (var rawLine in File.ReadAllLines(ConfigPath))
            {
                var line = rawLine.Trim();
                var eq = line.IndexOf('=');
                if (eq <= 0) continue;
                var name = line[..eq].Trim();
                var value = line[(eq + 1)..].Trim();
                switch (name)
                {
                    case "intervalSec" when int.TryParse(value, out var interval):
                        settings.IntervalSec = interval;
                        break;
                    case "threshold" when decimal.TryParse(
                        value, NumberStyles.Number, CultureInfo.InvariantCulture, out var threshold):
                        settings.Threshold = threshold;
                        break;
                    case "showPill":
                        settings.ShowPill = value != "0";
                        break;
                    case "autostart":
                        settings.Autostart = value != "0";
                        break;
                    case "hasPos":
                        settings.HasPos = value != "0";
                        break;
                    case "posX" when int.TryParse(value, out var posX):
                        settings.PosX = posX;
                        break;
                    case "posY" when int.TryParse(value, out var posY):
                        settings.PosY = posY;
                        break;
                }
            }
        }
        catch (IOException)
        {
            // Corrupt/unreadable config: fall back to defaults rather than crash.
        }

        settings.Normalize();
        return settings;
    }

    public void Save(AppSettings s)
    {
        s.Normalize();
        var text = string.Create(CultureInfo.InvariantCulture, $"""
            [settings]
            intervalSec={s.IntervalSec}
            threshold={s.Threshold:0.00}
            showPill={(s.ShowPill ? 1 : 0)}
            autostart={(s.Autostart ? 1 : 0)}
            hasPos={(s.HasPos ? 1 : 0)}
            posX={s.PosX}
            posY={s.PosY}
            """);
        File.WriteAllText(ConfigPath, text + Environment.NewLine);
    }

    // ---- DPAPI key storage (compatible with the legacy build) ----

    public bool SaveKey(string key)
    {
        var bytes = Encoding.UTF8.GetBytes(key.Trim());
        var inBlob = new NativeMethods.DATA_BLOB
        {
            cbData = bytes.Length,
            pbData = Marshal.AllocHGlobal(bytes.Length),
        };
        try
        {
            Marshal.Copy(bytes, 0, inBlob.pbData, bytes.Length);
            if (!NativeMethods.CryptProtectData(
                    ref inBlob, "DeepSeekBalance", IntPtr.Zero, IntPtr.Zero,
                    IntPtr.Zero, 0, out var outBlob))
                return false;
            try
            {
                var cipher = new byte[outBlob.cbData];
                Marshal.Copy(outBlob.pbData, cipher, 0, cipher.Length);
                File.WriteAllBytes(KeyPath, cipher);
                return true;
            }
            finally
            {
                NativeMethods.LocalFree(outBlob.pbData);
            }
        }
        finally
        {
            Marshal.FreeHGlobal(inBlob.pbData);
            Array.Clear(bytes);
        }
    }

    public string? LoadKey()
    {
        if (!HasKey) return null;
        byte[] cipher;
        try
        {
            cipher = File.ReadAllBytes(KeyPath);
        }
        catch (IOException)
        {
            return null;
        }
        if (cipher.Length == 0 || cipher.Length > 65536) return null;

        var inBlob = new NativeMethods.DATA_BLOB
        {
            cbData = cipher.Length,
            pbData = Marshal.AllocHGlobal(cipher.Length),
        };
        try
        {
            Marshal.Copy(cipher, 0, inBlob.pbData, cipher.Length);
            if (!NativeMethods.CryptUnprotectData(
                    ref inBlob, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero,
                    IntPtr.Zero, 0, out var outBlob))
                return null;
            try
            {
                var plain = new byte[outBlob.cbData];
                Marshal.Copy(outBlob.pbData, plain, 0, plain.Length);
                var key = Encoding.UTF8.GetString(plain);
                Array.Clear(plain);
                return string.IsNullOrWhiteSpace(key) ? null : key.Trim();
            }
            finally
            {
                NativeMethods.LocalFree(outBlob.pbData);
            }
        }
        finally
        {
            Marshal.FreeHGlobal(inBlob.pbData);
        }
    }
}
