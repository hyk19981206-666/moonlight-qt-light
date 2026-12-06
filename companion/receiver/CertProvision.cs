using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Companion;

internal static class CertProvision
{
    private static readonly Regex ThumbprintRegex = new(@"^[0-9A-Fa-f]{40}\z", RegexOptions.Compiled);

    internal static int RunProvision(string[] args)
    {
        if (!TryParseProvisionArgs(args, out string certPath, out string keyPath, out StoreLocation storeLocation, out string? grantAccount))
        {
            Console.Error.WriteLine("arguments_invalid");
            return 2;
        }

        if (!IsSafeLocalFile(certPath) || !IsSafeLocalFile(keyPath))
        {
            Console.Error.WriteLine("cert_file_invalid");
            return 2;
        }

        try
        {
            using var raw = X509Certificate2.CreateFromPemFile(certPath, keyPath);
            if (!raw.HasPrivateKey)
            {
                Console.Error.WriteLine("private_key_missing");
                return 2;
            }

            string thumbprint = raw.Thumbprint.ToUpperInvariant();
            if (!ThumbprintRegex.IsMatch(thumbprint))
            {
                Console.Error.WriteLine("thumbprint_invalid");
                return 2;
            }

            using var store = new X509Store(StoreName.My, storeLocation);
            store.Open(OpenFlags.ReadWrite);

            var existing = store.Certificates.Find(X509FindType.FindByThumbprint, thumbprint, false);
            var owned = new List<X509Certificate2>();
            X509Certificate2? target = null;
            bool reused = false;

            try
            {
                foreach (var cert in existing)
                {
                    owned.Add(cert);
                    if (cert.HasPrivateKey && target == null)
                    {
                        target = cert;
                        reused = true;
                    }
                }

                if (target == null)
                {
                    foreach (var stale in owned)
                    {
                        store.Remove(stale);
                    }

                    byte[] pfx = raw.Export(X509ContentType.Pkcs12);
                    X509Certificate2 imported;
                    try
                    {
                        X509KeyStorageFlags flags = (storeLocation == StoreLocation.LocalMachine
                            ? X509KeyStorageFlags.MachineKeySet
                            : X509KeyStorageFlags.UserKeySet) | X509KeyStorageFlags.PersistKeySet;
                        imported = X509CertificateLoader.LoadPkcs12(pfx, null, flags);
                    }
                    finally
                    {
                        CryptographicOperations.ZeroMemory(pfx);
                    }

                    owned.Add(imported);
                    store.Add(imported);
                    target = imported;
                }

                string? keyPathOnDisk = TryResolveKeyFilePath(target, storeLocation);
                bool keyPathFound = keyPathOnDisk != null;
                bool keyAclGranted = false;

                if (!string.IsNullOrEmpty(grantAccount))
                {
                    if (keyPathOnDisk == null)
                    {
                        Console.Error.WriteLine("key_path_not_found");
                        return 2;
                    }

                    GrantReadAcl(keyPathOnDisk, grantAccount);
                    keyAclGranted = true;
                }

                Console.WriteLine(JsonSerializer.Serialize(new
                {
                    thumbprint,
                    reused,
                    keyAclGranted,
                    keyPathFound
                }, Policy.Json));
                return 0;
            }
            finally
            {
                foreach (var cert in owned)
                {
                    cert.Dispose();
                }
            }
        }
        catch (UnauthorizedAccessException)
        {
            Console.Error.WriteLine("permission_denied");
            return 2;
        }
        catch (IdentityNotMappedException)
        {
            Console.Error.WriteLine("account_invalid");
            return 2;
        }
        catch (CryptographicException)
        {
            Console.Error.WriteLine("certificate_provision_failed");
            return 2;
        }
        catch (Exception)
        {
            Console.Error.WriteLine("provision_failed");
            return 2;
        }
    }

    internal static int RunRemove(string[] args)
    {
        if (!TryParseRemoveArgs(args, out string thumbprint, out StoreLocation storeLocation))
        {
            Console.Error.WriteLine("arguments_invalid");
            return 2;
        }

        try
        {
            using var store = new X509Store(StoreName.My, storeLocation);
            store.Open(OpenFlags.ReadWrite);

            var matches = store.Certificates.Find(X509FindType.FindByThumbprint, thumbprint, false);
            bool removed = false;

            foreach (var cert in matches)
            {
                try
                {
                    store.Remove(cert);
                    removed = true;
                    TryDeletePrivateKeyContainer(cert);
                }
                finally
                {
                    cert.Dispose();
                }
            }

            Console.WriteLine(JsonSerializer.Serialize(new { removed }, Policy.Json));
            return 0;
        }
        catch (UnauthorizedAccessException)
        {
            Console.Error.WriteLine("permission_denied");
            return 2;
        }
        catch (CryptographicException)
        {
            Console.Error.WriteLine("certificate_remove_failed");
            return 2;
        }
        catch (Exception)
        {
            Console.Error.WriteLine("remove_failed");
            return 2;
        }
    }

    private static bool TryParseProvisionArgs(
        string[] args,
        out string certPath,
        out string keyPath,
        out StoreLocation storeLocation,
        out string? grantAccount)
    {
        certPath = "";
        keyPath = "";
        storeLocation = StoreLocation.LocalMachine;
        grantAccount = null;

        bool sawFlag = false, sawCert = false, sawKey = false, sawStore = false, sawGrant = false;
        for (int i = 0; i < args.Length; i++)
        {
            switch (args[i])
            {
                case "--provision-cert":
                    if (sawFlag) return false;
                    sawFlag = true;
                    break;
                case "--cert":
                    if (sawCert || i + 1 >= args.Length) return false;
                    certPath = args[++i];
                    sawCert = true;
                    break;
                case "--key":
                    if (sawKey || i + 1 >= args.Length) return false;
                    keyPath = args[++i];
                    sawKey = true;
                    break;
                case "--store":
                    if (sawStore || i + 1 >= args.Length || !TryParseStore(args[++i], out storeLocation)) return false;
                    sawStore = true;
                    break;
                case "--grant-account":
                    if (sawGrant || i + 1 >= args.Length) return false;
                    grantAccount = args[++i];
                    if (string.IsNullOrWhiteSpace(grantAccount) || grantAccount.Length > 256 || grantAccount.Any(char.IsControl))
                        return false;
                    sawGrant = true;
                    break;
                default:
                    return false;
            }
        }

        return sawFlag && sawCert && sawKey;
    }

    private static bool TryParseRemoveArgs(string[] args, out string thumbprint, out StoreLocation storeLocation)
    {
        thumbprint = "";
        storeLocation = StoreLocation.LocalMachine;

        bool sawFlag = false, sawThumbprint = false, sawStore = false;
        for (int i = 0; i < args.Length; i++)
        {
            switch (args[i])
            {
                case "--remove-cert":
                    if (sawFlag) return false;
                    sawFlag = true;
                    break;
                case "--thumbprint":
                    if (sawThumbprint || i + 1 >= args.Length) return false;
                    thumbprint = args[++i].Trim();
                    sawThumbprint = true;
                    break;
                case "--store":
                    if (sawStore || i + 1 >= args.Length || !TryParseStore(args[++i], out storeLocation)) return false;
                    sawStore = true;
                    break;
                default:
                    return false;
            }
        }

        if (!sawFlag || !sawThumbprint || !ThumbprintRegex.IsMatch(thumbprint))
            return false;

        thumbprint = thumbprint.ToUpperInvariant();
        return true;
    }

    private static bool TryParseStore(string value, out StoreLocation location)
    {
        switch (value)
        {
            case "LocalMachine":
                location = StoreLocation.LocalMachine;
                return true;
            case "CurrentUser":
                location = StoreLocation.CurrentUser;
                return true;
            default:
                location = StoreLocation.LocalMachine;
                return false;
        }
    }

    private static bool IsSafeLocalFile(string path)
    {
        if (string.IsNullOrWhiteSpace(path) || !Path.IsPathFullyQualified(path) || path.StartsWith("\\\\", StringComparison.Ordinal))
            return false;
        return File.Exists(path);
    }

    private static string? TryResolveKeyFilePath(X509Certificate2 cert, StoreLocation storeLocation)
    {
        string? uniqueName = null;
        bool isMachineKey = storeLocation == StoreLocation.LocalMachine;
        bool isCsp = false;

        using (var rsa = cert.GetRSAPrivateKey())
        {
            if (rsa is RSACng rsaCng)
            {
                uniqueName = rsaCng.Key.UniqueName;
                isMachineKey = rsaCng.Key.IsMachineKey;
            }
            else if (rsa is RSACryptoServiceProvider rsaCsp)
            {
                uniqueName = rsaCsp.CspKeyContainerInfo.UniqueKeyContainerName;
                isMachineKey = rsaCsp.CspKeyContainerInfo.MachineKeyStore;
                isCsp = true;
            }
        }

        if (string.IsNullOrEmpty(uniqueName))
        {
            using var ecdsa = cert.GetECDsaPrivateKey();
            if (ecdsa is ECDsaCng ecdsaCng)
            {
                uniqueName = ecdsaCng.Key.UniqueName;
                isMachineKey = ecdsaCng.Key.IsMachineKey;
            }
        }

        if (string.IsNullOrWhiteSpace(uniqueName) ||
            uniqueName.Contains('\\') ||
            uniqueName.Contains('/') ||
            uniqueName.Contains("..", StringComparison.Ordinal) ||
            !string.Equals(Path.GetFileName(uniqueName), uniqueName, StringComparison.Ordinal))
        {
            return null;
        }

        var candidates = new List<string>();
        string programData = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);

        if (isMachineKey)
        {
            if (!isCsp)
            {
                candidates.Add(Path.Combine(programData, "Microsoft", "Crypto", "Keys", uniqueName));
                candidates.Add(Path.Combine(programData, "Microsoft", "Crypto", "RSA", "MachineKeys", uniqueName));
            }
            else
            {
                candidates.Add(Path.Combine(programData, "Microsoft", "Crypto", "RSA", "MachineKeys", uniqueName));
                candidates.Add(Path.Combine(programData, "Microsoft", "Crypto", "Keys", uniqueName));
            }
            candidates.Add(Path.Combine(programData, "Microsoft", "Crypto", "SystemKeys", uniqueName));
        }
        else
        {
            string? userSid = WindowsIdentity.GetCurrent().User?.Value;
            if (!isCsp)
            {
                candidates.Add(Path.Combine(appData, "Microsoft", "Crypto", "Keys", uniqueName));
                if (!string.IsNullOrEmpty(userSid))
                    candidates.Add(Path.Combine(appData, "Microsoft", "Crypto", "RSA", userSid, uniqueName));
            }
            else
            {
                if (!string.IsNullOrEmpty(userSid))
                    candidates.Add(Path.Combine(appData, "Microsoft", "Crypto", "RSA", userSid, uniqueName));
                candidates.Add(Path.Combine(appData, "Microsoft", "Crypto", "Keys", uniqueName));
            }
        }

        foreach (string candidate in candidates)
        {
            if (File.Exists(candidate))
                return candidate;
        }

        return null;
    }

    private static void GrantReadAcl(string keyFilePath, string grantAccount)
    {
        SecurityIdentifier sid = ResolveAccountSid(grantAccount);
        var info = new FileInfo(keyFilePath);
        FileSecurity security = info.GetAccessControl();
        security.AddAccessRule(new FileSystemAccessRule(sid, FileSystemRights.Read, AccessControlType.Allow));
        info.SetAccessControl(security);
    }

    private static SecurityIdentifier ResolveAccountSid(string account)
    {
        string trimmed = account.Trim();
        if (trimmed.StartsWith("S-1-", StringComparison.OrdinalIgnoreCase))
            return new SecurityIdentifier(trimmed);

        try
        {
            return (SecurityIdentifier)new NTAccount(trimmed).Translate(typeof(SecurityIdentifier));
        }
        catch (IdentityNotMappedException)
        {
            const string ntServicePrefix = @"NT SERVICE\";
            if (trimmed.StartsWith(ntServicePrefix, StringComparison.OrdinalIgnoreCase))
            {
                string serviceName = trimmed[ntServicePrefix.Length..].Trim();
                if (serviceName.Length > 0 && serviceName.Length <= 256 &&
                    !serviceName.Contains('\\') && !serviceName.Contains('/') && !serviceName.Any(char.IsControl))
                {
                    return ComputeServiceSid(serviceName);
                }
            }
            throw;
        }
    }

    private static SecurityIdentifier ComputeServiceSid(string serviceName)
    {
        byte[] hash = SHA1.HashData(Encoding.Unicode.GetBytes(serviceName.ToUpperInvariant()));
        uint r0 = BitConverter.ToUInt32(hash, 0);
        uint r1 = BitConverter.ToUInt32(hash, 4);
        uint r2 = BitConverter.ToUInt32(hash, 8);
        uint r3 = BitConverter.ToUInt32(hash, 12);
        uint r4 = BitConverter.ToUInt32(hash, 16);
        return new SecurityIdentifier($"S-1-5-80-{r0}-{r1}-{r2}-{r3}-{r4}");
    }

    private static void TryDeletePrivateKeyContainer(X509Certificate2 cert)
    {
        try
        {
            using var rsa = cert.GetRSAPrivateKey();
            if (rsa is RSACng rsaCng)
            {
                rsaCng.Key.Delete();
                return;
            }
            if (rsa is RSACryptoServiceProvider rsaCsp)
            {
                rsaCsp.PersistKeyInCsp = false;
                return;
            }
        }
        catch { }

        try
        {
            using var ecdsa = cert.GetECDsaPrivateKey();
            if (ecdsa is ECDsaCng ecdsaCng)
            {
                ecdsaCng.Key.Delete();
            }
        }
        catch { }
    }
}
