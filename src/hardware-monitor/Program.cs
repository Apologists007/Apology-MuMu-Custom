using System.Globalization;
using System.Text.Json;
using LibreHardwareMonitor.Hardware;

static bool Is(ISensor sensor, SensorType type, string name) =>
    sensor.SensorType == type && sensor.Name.Equals(name, StringComparison.OrdinalIgnoreCase);

static double? Value(ISensor sensor) =>
    sensor.Value is float value && float.IsFinite(value) ? value : null;

var computer = new Computer { IsCpuEnabled = true };
try
{
    computer.Open();
    var cpus = computer.Hardware.Where(h => h.HardwareType == HardwareType.Cpu).ToArray();
    while (Console.ReadLine() is { } line)
    {
        if (!uint.TryParse(line, NumberStyles.None, CultureInfo.InvariantCulture, out uint mask))
            break;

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
                s.Name.Contains("Effective", StringComparison.OrdinalIgnoreCase));
            var perCore = sensors.Where(s => s.SensorType == SensorType.Clock &&
                (s.Name.StartsWith("CPU Core #", StringComparison.OrdinalIgnoreCase) ||
                 s.Name.StartsWith("Core #", StringComparison.OrdinalIgnoreCase)));
            result["ghz"] = (Pick(effective, 100, 12000) ?? Pick(perCore, 100, 12000)) / 1000;
        }
        if (Requested(3))
            result["hottest"] = Pick(sensors.Where(s => Is(s, SensorType.Temperature, "Core Max") ||
                s.SensorType == SensorType.Temperature &&
                !s.Name.Contains("Distance", StringComparison.OrdinalIgnoreCase) &&
                (s.Name.StartsWith("CPU Core #", StringComparison.OrdinalIgnoreCase) ||
                 s.Name.StartsWith("Core #", StringComparison.OrdinalIgnoreCase))), 1, 125);
        if (Requested(4))
            result["throttle"] = Pick(sensors.Where(s => Is(s, SensorType.Level, "Thermal Throttling") ||
                Is(s, SensorType.Level, "Core Thermal Throttling") ||
                Is(s, SensorType.Level, "CPU Package Thermal Throttling")), 0, 100);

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
