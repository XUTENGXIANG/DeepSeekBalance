using System.Globalization;
using System.Net;
using System.Net.Http.Headers;
using System.Text.Json;
using DeepSeekBalance.Models;

namespace DeepSeekBalance.Services;

/// <summary>Queries GET https://api.deepseek.com/user/balance.</summary>
public sealed class BalanceService
{
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(15) };

    public async Task<BalanceResult> FetchAsync(string? apiKey, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(apiKey))
            return BalanceResult.Failed("尚未填写 API Key");

        try
        {
            using var request = new HttpRequestMessage(
                HttpMethod.Get, "https://api.deepseek.com/user/balance");
            request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", apiKey.Trim());
            request.Headers.Accept.ParseAdd("application/json");

            using var response = await Http.SendAsync(request, ct).ConfigureAwait(false);

            if (response.StatusCode == HttpStatusCode.Unauthorized)
                return BalanceResult.Failed("API Key 无效（401）");
            if ((int)response.StatusCode == 402)
                return BalanceResult.Failed("余额不足（402）");
            if (!response.IsSuccessStatusCode)
                return BalanceResult.Failed($"接口返回 {(int)response.StatusCode}");

            var json = await response.Content.ReadAsStringAsync(ct).ConfigureAwait(false);
            return Parse(json);
        }
        catch (TaskCanceledException)
        {
            return BalanceResult.Failed("请求超时");
        }
        catch (HttpRequestException)
        {
            return BalanceResult.Failed("网络连接失败");
        }
        catch (JsonException)
        {
            return BalanceResult.Failed("接口返回格式异常");
        }
    }

    private static BalanceResult Parse(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var root = doc.RootElement;

        var isAvailable = root.TryGetProperty("is_available", out var avail)
                          && avail.ValueKind == JsonValueKind.True;

        var entries = new List<BalanceEntry>();
        if (root.TryGetProperty("balance_infos", out var infos)
            && infos.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in infos.EnumerateArray())
            {
                var currency = item.TryGetProperty("currency", out var cur)
                    ? cur.GetString() ?? "CNY"
                    : "CNY";
                entries.Add(new BalanceEntry(
                    currency,
                    ReadDecimal(item, "total_balance"),
                    ReadDecimal(item, "granted_balance"),
                    ReadDecimal(item, "topped_up_balance")));
            }
        }

        if (entries.Count == 0)
            return BalanceResult.Failed("接口未返回余额");

        return new BalanceResult
        {
            Success = true,
            IsAvailable = isAvailable,
            Entries = entries,
            UpdatedAt = DateTimeOffset.Now,
        };
    }

    private static decimal ReadDecimal(JsonElement obj, string property)
    {
        if (!obj.TryGetProperty(property, out var value)) return 0m;
        return value.ValueKind switch
        {
            JsonValueKind.String when decimal.TryParse(
                value.GetString(), NumberStyles.Number, CultureInfo.InvariantCulture, out var d) => d,
            JsonValueKind.Number when value.TryGetDecimal(out var n) => n,
            _ => 0m,
        };
    }
}
