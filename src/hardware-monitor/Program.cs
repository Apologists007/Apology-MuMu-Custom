using System.Globalization;
using System.Text;
using System.Text.Json;
using LibreHardwareMonitor.Hardware;

static bool Is(ISensor sensor, SensorType type, string name) =>
    sensor.SensorType == type && sensor.Name.Equals(name, StringComparison.OrdinalIgnoreCase);

static double? Value(ISensor sensor) =>
    sensor.Value is float value && float.IsFinite(value) ? value : null;

static bool IsCore(string name) =>
    name.StartsWith("CPU Core #", StringComparison.OrdinalIgnoreCase) ||
    name.StartsWith("Core #", StringComparison.OrdinalIgnoreCase) ||
    name.StartsWith("P-Core #", StringComparison.OrdinalIgnoreCase) ||
    name.StartsWith("E-Core #", StringComparison.OrdinalIgnoreCase);

var computer = new Computer();
Console.InputEncoding = new UTF8Encoding(false);
Console.OutputEncoding = new UTF8Encoding(false);
try
{
    computer.Open();

    while (Console.ReadLine() is { } line)
    {
        uint mask;
        uint gpuMask = 0, vendor = 0;
        string gpuName = "";
        if (!uint.TryParse(line, NumberStyles.None, CultureInfo.InvariantCulture, out mask))
        {
            using var request = JsonDocument.Parse(line);
            var root = request.RootElement;
            mask = root.GetProperty("cpu").GetUInt32();
            gpuMask = root.GetProperty("gpu").GetUInt32();
            vendor = root.GetProperty("vendor").GetUInt32();
            gpuName = root.GetProperty("name").GetString() ?? "";
        }
        if (!computer.IsCpuEnabled && (mask != 0 || (gpuMask != 0 && vendor == 0x8086)))
        {
            // Intel GPU discovery needs the CPU group to be present when the GPU group opens.
            if (computer.IsGpuEnabled) computer.IsGpuEnabled = false;
            computer.IsCpuEnabled = true;
        }
        if (gpuMask != 0) computer.IsGpuEnabled = true;
        var cpus = mask == 0 ? Array.Empty<IHardware>() :
            computer.Hardware.Where(h => h.HardwareType == HardwareType.Cpu).ToArray();
        foreach (var cpu in cpus)
            cpu.Update();

        var sensors = cpus.SelectMany(cpu => cpu.Sensors).ToArray();
        bool Requested(int bit) => (mask & (1u << bit)) != 0;
        double? Pick(IEnumerable<ISensor> matching, double lower, double upper) =>
            matching.Select(Value).Where(value => value is double v && v >= lower && v <= upper).Max();

        var result = new Dictionary<string, double?>();
        if (Requested(0))
            result["package"] = Pick(sensors.Where(s => Is(s, SensorType.Temperature, "CPU Package") ||
                Is(s, SensorType.Temperature, "Core (Tctl/Tdie)") || Is(s, SensorType.Temperature, "CPU (Tctl/Tdie)")), 1, 125);
        if (Requested(1))
            result["watts"] = Pick(sensors.Where(s => Is(s, SensorType.Power, "CPU Package") ||
                Is(s, SensorType.Power, "Package")), 0.01, 1500);
        if (Requested(2))
        {
            var effective = sensors.Where(s => s.SensorType == SensorType.Clock &&
                IsCore(s.Name) && s.Name.Contains("Effective", StringComparison.OrdinalIgnoreCase));
            var perCore = sensors.Where(s => s.SensorType == SensorType.Clock && IsCore(s.Name));
            result["ghz"] = (Pick(effective, 100, 12000) ?? Pick(perCore, 100, 12000)) / 1000;
        }
        if (Requested(3))
            result["hottest"] = Pick(sensors.Where(s => Is(s, SensorType.Temperature, "Core Max") ||
                s.SensorType == SensorType.Temperature &&
                !s.Name.Contains("Distance", StringComparison.OrdinalIgnoreCase) &&
                IsCore(s.Name)), 1, 125);
        if (Requested(4))
            result["throttle"] = Pick(sensors.Where(s => Is(s, SensorType.Level, "Thermal Throttling") ||
                Is(s, SensorType.Level, "Core Thermal Throttling") ||
                Is(s, SensorType.Level, "CPU Package Thermal Throttling")), 0, 100);

        if (gpuMask != 0 && gpuName.Length != 0)
        {
            // Exact (case-insensitive) name + vendor, and only a unique match.
            // Never return the first GPU on an Optimus or multi-adapter system.
            var type = vendor switch {
                0x10de => HardwareType.GpuNvidia,
                0x1002 => HardwareType.GpuAmd,
                0x8086 => HardwareType.GpuIntel,
                _ => (HardwareType?)null
            };
            var matches = computer.Hardware.Where(h => h.HardwareType == type &&
                h.Name.Trim().Equals(gpuName.Trim(), StringComparison.OrdinalIgnoreCase)).ToArray();
            if (matches.Length == 1)
            {
                matches[0].Update();
                var gpu = matches[0].Sensors;
                if ((gpuMask & 1) != 0)
                    result["gpuTemp"] = Pick(gpu.Where(s => Is(s, SensorType.Temperature, "GPU Core")), 1, 150);
                if ((gpuMask & 2) != 0)
                    result["gpuClock"] = Pick(gpu.Where(s => Is(s, SensorType.Clock, "GPU Core")), 0, 10000);
                if ((gpuMask & 4) != 0)
                    result["gpuPower"] = Pick(gpu.Where(s => Is(s, SensorType.Power, "GPU Total") ||
                        Is(s, SensorType.Power, "GPU Board Power") || Is(s, SensorType.Power, "GPU Total Board Power")), 0, 2000)
                        ?? Pick(gpu.Where(s => Is(s, SensorType.Power, "GPU Package")), 0, 2000);
                if ((gpuMask & 8) != 0)
                    result["gpuLoad"] = Pick(gpu.Where(s => Is(s, SensorType.Load, "GPU Core")), 0, 100);
            }
        }

        Console.WriteLine(JsonSerializer.Serialize(result));
    }
}
catch (Exception ex)
{
    Console.Error.WriteLine(ex.GetType().Name + ": " + ex.Message);
    Environment.ExitCode = 1;
}
finally
{
    computer.Close();
}
