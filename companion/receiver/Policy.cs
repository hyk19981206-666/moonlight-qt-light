using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Net;

namespace Companion;

internal sealed record Config
{
    public string ListenAddress { get; init; } = "127.0.0.1";
    public int Port { get; init; } = 48021;
    public string SunshineConfig { get; init; } = "";
    public string SunshineState { get; init; } = "";
    public string JournalDirectory { get; init; } = "";
    public string ServerCertificatePem { get; init; } = "";
    public string ServerPrivateKeyPem { get; init; } = "";
    public string ServerStoreThumbprint { get; init; } = "";
    public string ServerStoreLocation { get; init; } = "LocalMachine";
    public string[] WritableMappingIds { get; init; } = [];
    public Dictionary<string,string[]> ClientWritableMappingIds { get; init; } = new(StringComparer.Ordinal);
    public long? TestReserveBytes { get; init; }
    public int? TestIdleTimeoutSec { get; init; }
    public int? TestLifetimeSec { get; init; }
}

internal sealed record Mapping(string Id, string Path, NtDirectory Root, NtDirectory.Identity Identity);
internal sealed record Snapshot(string Revision, HashSet<string> Clients, Dictionary<string,HashSet<string>> WriteIds)
{
    public bool Paired(string? id) => id != null && Clients.Contains(id);
    public bool Allowed(string id, string mapping) => Paired(id) && WriteIds.TryGetValue(id,out var ids) && ids.Contains(mapping);
}

internal sealed class Policy : IDisposable
{
    internal static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web)
    {
        UnmappedMemberHandling = System.Text.Json.Serialization.JsonUnmappedMemberHandling.Disallow
    };
    private static readonly UTF8Encoding Utf8 = new(false, true);
    private readonly string filename;
    private readonly Config startup;
    private readonly byte[] initialServerIdentity;
    private readonly bool fixture;
    internal readonly IPAddress Address;
    internal readonly X509Certificate2 Server;
    internal readonly Dictionary<string,Mapping> Mappings = new(StringComparer.Ordinal);
    internal int Port => startup.Port;
    internal string JournalPath => startup.JournalDirectory;
    internal int Idle => startup.TestIdleTimeoutSec ?? 60;
    internal int Lifetime => startup.TestLifetimeSec ?? 86400;
    internal long? Reserve => startup.TestReserveBytes;

    internal Policy(string filename, bool fixture)
    {
        this.filename = filename; this.fixture = fixture;
        startup = ReadConfig(filename);
        if (!IPAddress.TryParse(startup.ListenAddress, out var ip) || startup.Port is < 0 or > 65535 ||
            (fixture && !IPAddress.IsLoopback(ip)) ||
            ((!fixture || !IPAddress.IsLoopback(ip)) && (startup.Port == 0 || startup.TestReserveBytes != null ||
              startup.TestIdleTimeoutSec != null || startup.TestLifetimeSec != null)) ||
            startup.TestIdleTimeoutSec is <= 0 or > 60 || startup.TestLifetimeSec is <= 0 or > 86400 || startup.TestReserveBytes is < 0)
            throw new PolicyError(503,"configuration_invalid");
        Address = ip;
        if (!Path.IsPathFullyQualified(startup.JournalDirectory) || startup.JournalDirectory.StartsWith("\\\\",StringComparison.Ordinal) ||
            !Directory.Exists(startup.JournalDirectory) ||
            File.GetAttributes(startup.JournalDirectory).HasFlag(FileAttributes.ReparsePoint))
            throw new PolicyError(503,"journal_unavailable");
        Server = LoadServer(startup);
        initialServerIdentity = ServerIdentity(startup);
        try
        {
            var configured = ReadMappings(startup);
            foreach (string id in startup.WritableMappingIds)
            {
                if (!configured.TryGetValue(id,out var path) || Mappings.ContainsKey(id))
                    throw new PolicyError(503,"mapping_unavailable");
                RejectSystemPath(path,startup);
                var dir = NtDirectory.PinAbsolute(path);
                try { Mappings.Add(id,new Mapping(id,path,dir,dir.Id)); }
                catch { dir.Dispose(); throw; }
            }
            Load();
        }
        catch { Dispose(); throw; }
    }

    internal Snapshot Load()
    {
        try
        {
            byte[] configBytes = ReadLimited(filename, 1 << 20);
            var c = JsonSerializer.Deserialize<Config>(configBytes, Json) ?? throw new InvalidDataException();
            if (c.ListenAddress != startup.ListenAddress || c.Port != startup.Port ||
                c.JournalDirectory != startup.JournalDirectory || c.SunshineConfig != startup.SunshineConfig ||
                c.SunshineState != startup.SunshineState || c.ServerCertificatePem != startup.ServerCertificatePem ||
                c.ServerPrivateKeyPem != startup.ServerPrivateKeyPem || c.ServerStoreThumbprint != startup.ServerStoreThumbprint ||
                c.ServerStoreLocation != startup.ServerStoreLocation || c.TestReserveBytes != startup.TestReserveBytes ||
                c.TestIdleTimeoutSec != startup.TestIdleTimeoutSec || c.TestLifetimeSec != startup.TestLifetimeSec ||
                !CryptographicOperations.FixedTimeEquals(initialServerIdentity,ServerIdentity(c)) || !Current(Server))
                throw new InvalidDataException();
            byte[] mappingsBytes = ReadLimited(c.SunshineConfig, 2 << 20);
            byte[] stateBytes = ReadLimited(c.SunshineState, 16 << 20);
            var current = ParseMappings(mappingsBytes);
            var allowed = new HashSet<string>(StringComparer.Ordinal);
            foreach (var id in c.WritableMappingIds)
            {
                if (!allowed.Add(id) || !Mappings.TryGetValue(id,out var fixedRoot) ||
                    !current.TryGetValue(id,out string? newPath) || !newPath.Equals(fixedRoot.Path,StringComparison.OrdinalIgnoreCase) ||
                    fixedRoot.Root.Id != fixedRoot.Identity)
                    throw new InvalidDataException();
            }
            var clients = ReadClients(stateBytes);
            var write = new Dictionary<string,HashSet<string>>(StringComparer.Ordinal);
            foreach (var pair in c.ClientWritableMappingIds)
            {
                if (!Regex.IsMatch(pair.Key,@"^[0-9a-f]{64}\z")) throw new InvalidDataException();
                var ids = new HashSet<string>(StringComparer.Ordinal);
                foreach (string id in pair.Value)
                    if (!allowed.Contains(id) || !ids.Add(id)) throw new InvalidDataException();
                if (clients.Contains(pair.Key)) write.Add(pair.Key, ids);
            }
            using var sha = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            sha.AppendData(SHA256.HashData(configBytes)); sha.AppendData(SHA256.HashData(mappingsBytes)); sha.AppendData(SHA256.HashData(stateBytes));
            return new(Convert.ToHexStringLower(sha.GetHashAndReset()),clients,write);
        }
        catch { throw new PolicyError(503,"policy_unavailable",true); }
    }

    private static byte[] ReadLimited(string path,int size)
    {
        if (!Path.IsPathFullyQualified(path) || path.StartsWith("\\\\",StringComparison.Ordinal))
            throw new InvalidDataException();
        using var file = File.Open(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite | FileShare.Delete);
        if (file.Length > size) throw new InvalidDataException();
        var data = new byte[(int)file.Length];
        file.ReadExactly(data);
        if (file.ReadByte() != -1) throw new InvalidDataException();
        return data.AsSpan().StartsWith(new byte[]{0xef,0xbb,0xbf}) ? data[3..] : data;
    }
    private static Config ReadConfig(string p) => JsonSerializer.Deserialize<Config>(ReadLimited(p,1<<20),Json) ?? throw new InvalidDataException();
    private static X509Certificate2 LoadServer(Config c)
    {
        bool store = !string.IsNullOrEmpty(c.ServerStoreThumbprint);
        if (store && (!string.IsNullOrEmpty(c.ServerCertificatePem) || !string.IsNullOrEmpty(c.ServerPrivateKeyPem)))
            throw new InvalidDataException();
        X509Certificate2 server;
        if (store)
        {
            if (!Regex.IsMatch(c.ServerStoreThumbprint,@"^[0-9A-Fa-f]{40}\z")) throw new InvalidDataException();
            using var container = new X509Store(StoreName.My, c.ServerStoreLocation switch {
                "LocalMachine" => StoreLocation.LocalMachine,"CurrentUser" => StoreLocation.CurrentUser,_ => throw new InvalidDataException()
            });
            container.Open(OpenFlags.ReadOnly | OpenFlags.OpenExistingOnly);
            var matches = container.Certificates.Find(X509FindType.FindByThumbprint,c.ServerStoreThumbprint, false);
            if (matches.Count != 1) throw new InvalidDataException();
            server = matches[0];
        }
        else
        {
            using var raw = X509Certificate2.CreateFromPemFile(c.ServerCertificatePem,c.ServerPrivateKeyPem);
            byte[] opaque = raw.Export(X509ContentType.Pkcs12);
            try { server = X509CertificateLoader.LoadPkcs12(opaque, null, X509KeyStorageFlags.DefaultKeySet); }
            finally { CryptographicOperations.ZeroMemory(opaque); }
        }
        if (!Current(server) || !server.HasPrivateKey) { server.Dispose(); throw new InvalidDataException(); }
        return server;
    }
    private static byte[] ServerIdentity(Config c)
    {
        if (!string.IsNullOrEmpty(c.ServerStoreThumbprint))
            return SHA256.HashData(Encoding.UTF8.GetBytes(c.ServerStoreLocation + ":" + c.ServerStoreThumbprint));
        // Verify source versions without printing private material. Clear key bytes immediately.
        byte[] key = ReadLimited(c.ServerPrivateKeyPem,1<<20);
        try
        {
            using var h = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            h.AppendData(SHA256.HashData(ReadLimited(c.ServerCertificatePem,1<<20)));
            h.AppendData(SHA256.HashData(key));
            return h.GetHashAndReset();
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }
    private static Dictionary<string,string> ReadMappings(Config c) => ParseMappings(ReadLimited(c.SunshineConfig,2<<20));
    private static Dictionary<string,string> ParseMappings(byte[] bytes)
    {
        var lines = Utf8.GetString(bytes).Split('\n');
        var fields = lines.Select(l => l.Trim()).Where(l=>Regex.IsMatch(l,@"^file_mappings\s*=")).ToArray();
        if (fields.Length != 1) throw new InvalidDataException();
        string value = fields[0][(fields[0].IndexOf('=')+1)..].Trim();
        if (!value.StartsWith("base64:",StringComparison.Ordinal)) throw new InvalidDataException();
        using var doc = JsonDocument.Parse(Convert.FromBase64String(value[7..]));
        var output = new Dictionary<string,string>(StringComparer.Ordinal);
        foreach (var m in doc.RootElement.EnumerateArray())
        {
            var id=m.GetProperty("id").GetString() ?? "";
            var name=m.GetProperty("name").GetString() ?? "";
            var path=m.GetProperty("path").GetString() ?? "";
            var mode=m.GetProperty("mode").GetString();
            if (id.Length is <1 or >128 || id.Any(char.IsControl) || name.Length==0 || path.Length==0 ||
                mode is not ("read" or "write" or "readwrite") || !output.TryAdd(id,path))
                throw new InvalidDataException();
        }
        return output;
    }
    private static HashSet<string> ReadClients(byte[] bytes)
    {
        using var doc=JsonDocument.Parse(bytes);
        var result=new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in doc.RootElement.GetProperty("root").GetProperty("named_devices").EnumerateArray())
        {
            using var c=X509Certificate2.CreateFromPem(m.GetProperty("cert").GetString() ?? "");
            if (Current(c)) result.Add(Fingerprint(c));
        }
        return result;
    }
    internal static bool Current(X509Certificate2 c) => c.NotBefore.ToUniversalTime() <= DateTime.UtcNow && DateTime.UtcNow < c.NotAfter.ToUniversalTime();
    internal static string Fingerprint(X509Certificate2 c) => c.GetCertHashString(HashAlgorithmName.SHA256).ToLowerInvariant();
    private static void RejectSystemPath(string path,Config c)
    {
        string[] blocked = [Environment.GetFolderPath(Environment.SpecialFolder.Windows), Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
            Environment.GetFolderPath(Environment.SpecialFolder.CommonStartup),Environment.GetFolderPath(Environment.SpecialFolder.Startup),
            Path.GetDirectoryName(c.SunshineConfig) ?? "",Path.GetDirectoryName(c.SunshineState) ?? "",c.JournalDirectory];
        foreach (var root in blocked.Where(x=>x.Length>3))
        {
            string p=path.TrimEnd('\\'), r=root.TrimEnd('\\');
            if (p.Equals(r,StringComparison.OrdinalIgnoreCase) || p.StartsWith(r+"\\",StringComparison.OrdinalIgnoreCase) ||
                r.StartsWith(p+"\\",StringComparison.OrdinalIgnoreCase)) throw new PolicyError(503,"unsafe_mapping");
        }
        if(path.Split('\\').Any(s=>new[]{"Windows","Program Files","Program Files (x86)","ProgramData","Startup","Sunshine"}.Contains(s,StringComparer.OrdinalIgnoreCase)))
            throw new PolicyError(503,"unsafe_mapping");
    }
    public void Dispose() {foreach (var m in Mappings.Values) m.Root.Dispose();Server.Dispose();}
}
