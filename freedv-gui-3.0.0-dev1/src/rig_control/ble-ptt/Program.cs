// SPDX-License-Identifier: LGPL-2.1-only
// WinRT transport for Horizon FreeDV's optional BLE PTT input.
// No radio or CAT commands are issued by this helper.
using System.Collections.Concurrent;
using System.Globalization;
using System.Text;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.Advertisement;
using Windows.Devices.Bluetooth.GenericAttributeProfile;
using Windows.Storage.Streams;

internal static class Program
{
    private static readonly object OutputLock = new();
    private static void Send(string text)
    {
        lock (OutputLock)
        {
            Console.WriteLine(text);
            Console.Out.Flush();
        }
    }

    private static bool IsCandidate(BluetoothLEAdvertisementReceivedEventArgs e) =>
        BlePttProtocol.IsCandidate(e.Advertisement.LocalName ?? string.Empty, e.Advertisement.ServiceUuids);

    private static string Token(ulong address, BluetoothAddressType type) =>
        (type == BluetoothAddressType.Random ? "R" : type == BluetoothAddressType.Public ? "P" : "U") +
        address.ToString("X12", CultureInfo.InvariantCulture);

    private static async Task Scan()
    {
        var devices = new ConcurrentDictionary<string, string>();
        var watcher = new BluetoothLEAdvertisementWatcher
        {
            ScanningMode = BluetoothLEScanningMode.Active
        };
        watcher.Received += (_, e) =>
        {
            if (!IsCandidate(e)) return;
            string name = e.Advertisement.LocalName ?? string.Empty;
            name = string.Concat(name.Where(c => !char.IsControl(c))).Trim();
            if (name.Length == 0 && e.Advertisement.ServiceUuids.Contains(BlePttProtocol.Service(BlePttProfile.Bp02)))
                name = "FF01 BLE (BP-02 candidate)";
            if (name.Length > 80) name = name[..80];
            string id = Token(e.BluetoothAddress, e.BluetoothAddressType);
            devices.AddOrUpdate(id, name, (key, old) => name.Length > 0 ? name : old);
        };
        watcher.Start();
        try
        {
            await Task.Delay(TimeSpan.FromSeconds(7));
            if (watcher.Status == BluetoothLEAdvertisementWatcherStatus.Aborted)
                throw new InvalidOperationException("Bluetooth scan aborted.");
        }
        finally { watcher.Stop(); }
        foreach (var item in devices.OrderBy(d => d.Value).ThenBy(d => d.Key))
            Send($"DEVICE {item.Key} {(item.Value.Length == 0 ? "BLE PTT" : item.Value)}");
        Send("DONE");
    }

    // Advertising first makes Windows aware of unpaired devices. No OS-level
    // pairing or Bluetooth audio profile is required for open GATT services.
    private static async Task<bool> WaitForAdvertisement(ulong address, BluetoothAddressType type)
    {
        var found = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        var watcher = new BluetoothLEAdvertisementWatcher { ScanningMode = BluetoothLEScanningMode.Active };
        watcher.Received += (_, e) =>
        {
            if (e.BluetoothAddress == address && (type == BluetoothAddressType.Unspecified || e.BluetoothAddressType == type))
                found.TrySetResult(true);
        };
        watcher.Stopped += (_, _) => found.TrySetResult(false);
        watcher.Start();
        try
        {
            return await found.Task.WaitAsync(TimeSpan.FromSeconds(12));
        }
        catch (TimeoutException) { return false; }
        finally { watcher.Stop(); }
    }

    private static async Task MonitorOnce(ulong address, BluetoothAddressType addressType)
    {
        if (!await WaitForAdvertisement(address, addressType))
            return;

        using var device = addressType == BluetoothAddressType.Unspecified
            ? await BluetoothLEDevice.FromBluetoothAddressAsync(address)
            : await BluetoothLEDevice.FromBluetoothAddressAsync(address, addressType);
        if (device == null) return;

        // A selected address may be one of either model.  Discover the exact
        // profile, prioritizing the BP-02 for its ELET-PTT / BP-02 name.
        foreach (var profile in BlePttProtocol.ProfileOrder(device.Name ?? string.Empty))
            if (await MonitorProfile(device, profile)) return;
    }

    private static async Task<bool> MonitorProfile(BluetoothLEDevice device, BlePttProfile profile)
    {
        var services = await device.GetGattServicesForUuidAsync(BlePttProtocol.Service(profile), BluetoothCacheMode.Uncached);
        try
        {
            if (services.Status != GattCommunicationStatus.Success || services.Services.Count == 0)
                return false;
            GattCharacteristic? characteristic = null;
            foreach (var service in services.Services)
            {
                var chars = await service.GetCharacteristicsForUuidAsync(BlePttProtocol.Characteristic(profile), BluetoothCacheMode.Uncached);
                if (chars.Status != GattCommunicationStatus.Success) continue;
                characteristic = chars.Characteristics.FirstOrDefault(c => c.CharacteristicProperties.HasFlag(GattCharacteristicProperties.Notify));
                if (characteristic != null) break;
            }
            if (characteristic == null) return false;

            var sync = new object();
            bool ready = false;
            bool lost = false;
            void Disconnect()
            {
                lock (sync)
                {
                    if (lost) return;
                    lost = true;
                    ready = false;
                    Send("LOST");
                }
            }
            void OnStatus(BluetoothLEDevice sender, object args)
            {
                if (sender.ConnectionStatus == BluetoothConnectionStatus.Disconnected)
                    Disconnect();
            }
            void OnValue(GattCharacteristic sender, GattValueChangedEventArgs args)
            {
                using var reader = DataReader.FromBuffer(args.CharacteristicValue);
                if (reader.UnconsumedBufferLength is not (1 or 5)) return;
                var payload = new byte[reader.UnconsumedBufferLength];
                reader.ReadBytes(payload);
                var action = BlePttProtocol.Decode(profile, payload);
                lock (sync)
                {
                    if (!ready || lost) return;
                    if (action == BlePttEvent.Press) Send("PRESS");
                    else if (action == BlePttEvent.Release) Send("RELEASE");
                }
            }
            device.ConnectionStatusChanged += OnStatus;
            characteristic.ValueChanged += OnValue;
            try
            {
                var subscribed = await characteristic.WriteClientCharacteristicConfigurationDescriptorAsync(
                    GattClientCharacteristicConfigurationDescriptorValue.Notify);
                if (subscribed != GattCommunicationStatus.Success) return false;
                lock (sync)
                {
                    if (!lost && device.ConnectionStatus == BluetoothConnectionStatus.Connected)
                    {
                        Send($"PROFILE {(profile == BlePttProfile.Bp02 ? "BP-02" : "PRYME")}");
                        Send("READY");
                        ready = true;
                    }
                    else lost = true;
                }
                while (true)
                {
                    await Task.Delay(250);
                    lock (sync)
                    {
                        if (lost || !ready || device.ConnectionStatus != BluetoothConnectionStatus.Connected)
                            break;
                        Send("HEARTBEAT");
                    }
                }
            }
            finally
            {
                Disconnect();
                characteristic.ValueChanged -= OnValue;
                device.ConnectionStatusChanged -= OnStatus;
                // Disposing service/device releases the GATT connection; avoid a
                // potentially unbounded synchronous unsubscribe on link loss.
            }
            return true;
        }
        finally
        {
            foreach (var service in services.Services) service.Dispose();
        }
    }

    private static async Task<int> Main(string[] args)
    {
        Console.OutputEncoding = new UTF8Encoding(false);
        try
        {
            if (args.Length == 1 && args[0] == "scan")
            {
                await Scan();
                return 0;
            }
            if (args.Length != 2 || args[0] != "monitor" || args[1].Length != 13
                || (args[1][0] != 'P' && args[1][0] != 'R' && args[1][0] != 'U')
                || !ulong.TryParse(args[1][1..], NumberStyles.AllowHexSpecifier,
                    CultureInfo.InvariantCulture, out ulong address))
                return 2;

            BluetoothAddressType type = args[1][0] == 'R' ? BluetoothAddressType.Random
                : args[1][0] == 'P' ? BluetoothAddressType.Public : BluetoothAddressType.Unspecified;
            while (true)
            {
                Send("LOST");
                try { await MonitorOnce(address, type); }
                catch (Exception) { Send("LOST"); }
                await Task.Delay(1500);
            }
        }
        catch (Exception)
        {
            Send("ERROR");
            return 1;
        }
    }
}
