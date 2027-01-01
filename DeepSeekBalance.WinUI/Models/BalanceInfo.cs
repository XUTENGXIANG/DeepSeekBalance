using System.Globalization;
using System.Text;

namespace DeepSeekBalance.Models;

/// <summary>One currency row from GET /user/balance.</summary>
public sealed record BalanceEntry(
    string Currency,
    decimal Total,
    decimal Granted,
    decimal ToppedUp)
{
    public string Symbol => Currency == "USD" ? "$" : "¥";
}

/// <summary>Result of one balance query (success or a classified failure).</summary>
public sealed class BalanceResult
{
    public bool Success { get; init; }
    public bool IsAvailable { get; init; }
    public IReadOnlyList<BalanceEntry> Entries { get; init; } = Array.Empty<BalanceEntry>();

    /// <summary>Short human-readable failure category, e.g. "网络连接失败".</summary>
    public string? Error { get; init; }

    public DateTimeOffset UpdatedAt { get; init; } = DateTimeOffset.Now;

    /// <summary>CNY first, USD as fallback — same rule as the legacy build.</summary>
    public BalanceEntry? Primary =>
        Entries.FirstOrDefault(e => e.Currency == "CNY") ?? Entries.FirstOrDefault();

    public static BalanceResult Failed(string error) => new() { Success = false, Error = error };

    /// <summary>Text shown on the pill, e.g. "DS ¥12.34" or "DS --".</summary>
    public string PillText
    {
        get
        {
            if (!Success || Primary is null) return "DS --";
            return string.Create(CultureInfo.InvariantCulture, $"DS {Primary.Symbol}{Primary.Total:0.00}");
        }
    }

    /// <summary>Multi-line detail for the tray tooltip (kept under the
    /// 128-character NOTIFYICONDATA limit).</summary>
    public string TooltipText
    {
        get
        {
            if (!Success)
                return $"DeepSeek 余额\n查询失败：{Error ?? "未知错误"}";

            var sb = new StringBuilder("DeepSeek 余额");
            foreach (var e in Entries)
            {
                sb.Append(CultureInfo.InvariantCulture,
                    $"\n{e.Symbol}{e.Total:0.00}（赠送 {e.Granted:0.00} / 充值 {e.ToppedUp:0.00}）");
            }
            sb.Append(CultureInfo.InvariantCulture, $"\n更新于 {UpdatedAt:HH:mm:ss}");
            var text = sb.ToString();
            return text.Length <= 127 ? text : text[..127];
        }
    }
}
