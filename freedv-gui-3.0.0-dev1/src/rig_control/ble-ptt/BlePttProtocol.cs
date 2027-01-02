// SPDX-License-Identifier: LGPL-2.1-only
// Exact payload decoders. No data from an unsupported characteristic can key PTT.
internal enum BlePttProfile { Pryme, Bp02 }
internal enum BlePttEvent { Ignore, Press, Release }

internal static class BlePttProtocol
{
    // BP-02 profile documented from an actual AnyTone BP-02 capture by F4INU:
    // https://github.com/f4inu/anytone-ptt (service FF01, characteristic FF02,
    // ASCII ELET1/ELET2). Battery/status messages are not PTT events.
    internal static Guid Service(BlePttProfile profile) => profile switch
    {
        BlePttProfile.Pryme => new("0000ffe0-0000-1000-8000-00805f9b34fb"),
        BlePttProfile.Bp02 => new("0000ff01-0000-1000-8000-00805f9b34fb"),
        _ => throw new ArgumentOutOfRangeException(nameof(profile))
    };
    internal static Guid Characteristic(BlePttProfile profile) => profile switch
    {
        BlePttProfile.Pryme => new("0000ffe1-0000-1000-8000-00805f9b34fb"),
        BlePttProfile.Bp02 => new("0000ff02-0000-1000-8000-00805f9b34fb"),
        _ => throw new ArgumentOutOfRangeException(nameof(profile))
    };
    internal static bool IsBp02Name(string name) =>
        name.Contains("ELET-PTT", StringComparison.OrdinalIgnoreCase) ||
        name.Contains("ELET PTT", StringComparison.OrdinalIgnoreCase) ||
        name.Contains("BP02", StringComparison.OrdinalIgnoreCase) ||
        name.Contains("BP-02", StringComparison.OrdinalIgnoreCase);

    internal static bool IsCandidate(string name, IEnumerable<Guid> services) =>
        IsBp02Name(name) || name.StartsWith("PTT", StringComparison.OrdinalIgnoreCase) ||
        name.Contains("PRYME", StringComparison.OrdinalIgnoreCase) ||
        services.Contains(Service(BlePttProfile.Pryme)) || services.Contains(Service(BlePttProfile.Bp02));

    internal static BlePttProfile[] ProfileOrder(string name) => IsBp02Name(name)
        ? new[] { BlePttProfile.Bp02, BlePttProfile.Pryme }
        : new[] { BlePttProfile.Pryme, BlePttProfile.Bp02 };

    internal static BlePttEvent Decode(BlePttProfile profile, ReadOnlySpan<byte> payload)
    {
        if (profile == BlePttProfile.Pryme && payload.Length == 1)
            return payload[0] switch { 1 => BlePttEvent.Press, 0 => BlePttEvent.Release, _ => BlePttEvent.Ignore };
        if (profile == BlePttProfile.Bp02)
        {
            if (payload.SequenceEqual("ELET1"u8)) return BlePttEvent.Press;
            if (payload.SequenceEqual("ELET2"u8)) return BlePttEvent.Release;
        }
        return BlePttEvent.Ignore;
    }
}
