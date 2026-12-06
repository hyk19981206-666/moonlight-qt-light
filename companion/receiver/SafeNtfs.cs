using System.Runtime.InteropServices;
using System.ComponentModel;
using Microsoft.Win32.SafeHandles;
using System.Text.RegularExpressions;

namespace Companion;

internal sealed class PolicyError(int status, string code, bool retryable = false) : Exception(code)
{
    public int Status { get; } = status;
    public string Code { get; } = code;
    public bool Retryable { get; } = retryable;
}

internal static partial class Names
{
    [GeneratedRegex(@"^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]|CONIN\$|CONOUT\$|CLOCK\$)$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex Device();
    public static string Part(string name)
    {
        if (name.Length is < 1 or > 240 || name is "." or ".." || name.EndsWith('.') || name.EndsWith(' ') ||
            name.IndexOfAny(['\\', '/', ':', '<', '>', '"', '|', '?', '*']) >= 0 ||
            name.Any(char.IsControl) || Device().IsMatch(name.Split('.')[0].TrimEnd(' ')) ||
            name.StartsWith(".moonlight-upload.", StringComparison.OrdinalIgnoreCase))
            throw new PolicyError(400, "invalid_path");
        return name;
    }
    public static string[] Relative(string path)
    {
        if (path.Length > 4096) throw new PolicyError(400, "invalid_path");
        if (path.Length == 0) return [];
        string[] parts = path.Split('/');
        if (parts.Length > 64) throw new PolicyError(400, "invalid_path");
        foreach (string p in parts) Part(p);
        return parts;
    }
    public static string Candidate(string name, int i, bool directory)
    {
        if (i == 0) return name;
        string extension = directory ? "" : Path.GetExtension(name);
        string stem = name[..(name.Length - extension.Length)];
        string suffix = " (" + i.ToString(System.Globalization.CultureInfo.InvariantCulture) + ")";
        int max = 240 - suffix.Length - extension.Length;
        if (max < 1) throw new PolicyError(409, "name_conflict");
        if (stem.Length > max) stem = stem[..max];
        if (stem.Length > 0 && char.IsHighSurrogate(stem[^1])) stem = stem[..^1];
        return Part(stem + suffix + extension);
    }
    public static string Combine(string parent, string name) => parent.Length == 0 ? name : parent + "/" + name;
}

internal sealed partial class NtDirectory : IDisposable
{
    internal readonly record struct Identity(uint Volume, ulong FileId);
    internal readonly string Drive;
    internal SafeFileHandle Handle => handles[^1];
    internal Identity Id => GetId(Handle);
    private readonly List<SafeFileHandle> handles;
    private NtDirectory(string drive, List<SafeFileHandle> handles) { Drive = drive; this.handles = handles; }

    internal static NtDirectory PinAbsolute(string absolute)
    {
        if (!Regex.IsMatch(absolute, @"^[A-Za-z]:\\[^\\]") || absolute.Contains('/') ||
            absolute.Length > 4096 || !string.Equals(Path.GetFullPath(absolute), absolute, StringComparison.OrdinalIgnoreCase))
            throw new PolicyError(503, "mapping_unavailable");
        string drive = absolute[..3];
        var di = new DriveInfo(drive);
        if (di.DriveType != DriveType.Fixed || !di.DriveFormat.Equals("NTFS", StringComparison.OrdinalIgnoreCase))
            throw new PolicyError(503, "mapping_unavailable");
        var hs = new List<SafeFileHandle>();
        try
        {
            var root = CreateFileW(drive, DirectoryAccess, ShareReadWrite, IntPtr.Zero, 3, 0x02200000, IntPtr.Zero);
            hs.Add(root);
            Check(root, directory: true);
            uint volume = GetId(root).Volume;
            foreach (var part in absolute[3..].Split('\\'))
            {
                Names.Part(part);
                var h = OpenRelative(hs[^1], part, DirectoryAccess, 1, true, ShareReadWrite);
                hs.Add(h);
                Check(h, true, volume);
            }
            return new NtDirectory(drive, hs);
        }
        catch { foreach (var h in hs) h.Dispose(); throw; }
    }

    internal NtDirectory OpenParent(string r, Identity expected)
    {
        Check(Handle, true, expected.Volume);
        if (Id != expected) throw new PolicyError(503, "mapping_unavailable");
        var hs = new List<SafeFileHandle> { Duplicate(Handle) };
        try
        {
            foreach (var part in Names.Relative(r))
            {
                var h = OpenRelative(hs[^1], part, DirectoryAccess, 1, true, ShareReadWrite);
                hs.Add(h);
                Check(h, true, expected.Volume);
            }
            return new NtDirectory(Drive, hs);
        }
        catch { foreach (var h in hs) h.Dispose(); throw; }
    }
    internal void CreateChild(string name)
    {
        string part = Names.Part(name);
        try
        {
            using var h = OpenRelative(Handle, part, DirectoryAccess, 2, true, ShareReadWrite);
            Check(h, true, Id.Volume);
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode is 80 or 183)
        {
            RejectReparseChild(part);
            throw;
        }
    }
    internal void VerifyParent(string r, Identity rootExpected, Identity parentExpected)
    {
        using var current = OpenParent(r, rootExpected);
        if (current.Id != parentExpected) throw new PolicyError(403, "unsafe_path");
    }
    internal void RejectReparseChild(string name)
    {
        string part = Names.Part(name);
        try
        {
            using var h = OpenRelative(Handle, part, 0x00100080, 1, null, 7);
            if (h.IsInvalid || !GetFileInformationByHandle(h, out var info))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            if ((info.Attr & 0x400) != 0 || info.Volume != Id.Volume)
                throw new PolicyError(403, "unsafe_path");
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode is 2 or 3) { }
    }
    internal SafeFileHandle CreatePart(string name)
    {
        if (!ValidPart(name)) throw new PolicyError(500, "storage_error");
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW("D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)", 1, out var sd, out _))
            throw new Win32Exception(Marshal.GetLastWin32Error());
        try
        {
            var h = OpenRelative(Handle, name, 0x00110183, 2, false, 0, sd);
            try { Check(h, false, Id.Volume); return h; }
            catch { h.Dispose(); throw; }
        }
        finally { LocalFree(sd); }
    }
    internal static bool ValidPart(string name) => Regex.IsMatch(name, @"^\.moonlight-upload\.[0-9a-f]{32}\.part\z");
    internal SafeFileHandle OpenOwnedPart(string name, Identity expected)
    {
        if (!ValidPart(name)) throw new PolicyError(400, "invalid_path");
        var h = OpenRelative(Handle, name, 0x00110080, 1, false, 0);
        try { Check(h, false, Id.Volume); if (GetId(h) != expected) throw new PolicyError(409, "identity_changed"); return h; }
        catch { h.Dispose(); throw; }
    }
    internal bool IsSamePublishedFile(string name, Identity expected)
    {
        try
        {
            using var h = OpenRelative(Handle, Names.Part(name), 0x00100080, 1, false, ShareReadWrite);
            Check(h, false, Id.Volume);
            return GetId(h) == expected;
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode is 2 or 3) { return false; }
    }
    internal void Publish(SafeFileHandle file, string name, Identity expected)
    {
        Names.Part(name);
        Check(Handle, true, expected.Volume);
        Check(file, false, expected.Volume);
        if (GetId(file) != expected) throw new PolicyError(409, "identity_changed");
        byte[] bytes = System.Text.Encoding.Unicode.GetBytes(name);
        int ptr = IntPtr.Size == 8 ? 8 : 4;
        int length = ptr + IntPtr.Size;
        int end = length + sizeof(int);
        IntPtr mem = Marshal.AllocHGlobal(end + bytes.Length + 2);
        try
        {
            for (int i = 0; i < end + bytes.Length + 2; ++i) Marshal.WriteByte(mem, i, 0);
            Marshal.WriteIntPtr(mem, ptr, Handle.DangerousGetHandle());
            Marshal.WriteInt32(mem, length, bytes.Length);
            Marshal.Copy(bytes, 0, mem + end, bytes.Length);
            uint span = (uint)(end + bytes.Length + 2);
            if (!SetFileInformationByHandle(file, 3, mem, span))
            {
                int error=Marshal.GetLastWin32Error();
                if(error!=87) throw new Win32Exception(error);
                // On Windows versions rejecting the Win32 relative buffer, preserve
                // the parent handle with NT's FileRenameInformation; never use a path fallback.
                int ns=NtSetInformationFile(file,out _,mem,span,10);
                if(ns<0) throw new Win32Exception((int)RtlNtStatusToDosError(ns));
            }
        }
        finally { Marshal.FreeHGlobal(mem); }
    }
    internal static void DeleteOnClose(SafeFileHandle file)
    {
        IntPtr m = Marshal.AllocHGlobal(4);
        try
        {
            Marshal.WriteInt32(m, 1);
            if (!SetFileInformationByHandle(file, 4, m, 1)) throw new Win32Exception(Marshal.GetLastWin32Error());
        }
        finally { Marshal.FreeHGlobal(m); }
    }
    internal static Identity GetId(SafeFileHandle h)
    {
        if (!GetFileInformationByHandle(h, out var info)) throw new Win32Exception(Marshal.GetLastWin32Error());
        return new(info.Volume, ((ulong)info.FileIndexHigh << 32) | info.FileIndexLow);
    }
    private static void Check(SafeFileHandle h, bool directory, uint? volume = null)
    {
        if (h.IsInvalid || !GetFileInformationByHandle(h, out var info))
            throw new Win32Exception(Marshal.GetLastWin32Error());
        if (((info.Attr & 0x10) != 0) != directory || (info.Attr & 0x400) != 0 ||
            (volume is uint v && v != info.Volume) || (!directory && info.Links != 1))
            throw new PolicyError(403, "unsafe_path");
    }
    private static SafeFileHandle Duplicate(SafeFileHandle h)
    {
        if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), out var dup, 0, false, 2))
            throw new Win32Exception(Marshal.GetLastWin32Error());
        return dup;
    }
    private static unsafe SafeFileHandle OpenRelative(SafeFileHandle parent, string name, uint access,
        uint disposition, bool? dir, uint share, IntPtr security = default)
    {
        fixed (char* str = name)
        {
            var u = new Unicode { Length = checked((ushort)(name.Length * 2)), MaximumLength = checked((ushort)(name.Length * 2)), Buffer = (IntPtr)str };
            var oa = new ObjectAttributes { Length = (uint)sizeof(ObjectAttributes), RootDirectory = parent.DangerousGetHandle(),
                ObjectName = (IntPtr)(&u), Attributes = 0x1040, SecurityDescriptor = security };
            uint options = 0x00200020 | (dir switch { true => 1u, false => 0x40u, null => 0u });
            int rc = NtCreateFile(out var file, access, ref oa, out _, IntPtr.Zero,
                dir == false ? 0x80u : 0u, share, disposition, options, IntPtr.Zero, 0);
            if (rc < 0)
            {
                if (rc == unchecked((int)0xC000050B)) throw new PolicyError(403, "unsafe_path");
                throw new Win32Exception((int)RtlNtStatusToDosError(rc));
            }
            return new SafeFileHandle(file, true);
        }
    }
    public void Dispose() { for (int i = handles.Count - 1; i >= 0; --i) handles[i].Dispose(); }
    private const uint ShareReadWrite = 3, DirectoryAccess = 0x001000A0;
    [StructLayout(LayoutKind.Sequential)] private struct Unicode { public ushort Length, MaximumLength; public IntPtr Buffer; }
    [StructLayout(LayoutKind.Sequential)] private struct ObjectAttributes { public uint Length; public IntPtr RootDirectory, ObjectName; public uint Attributes; public IntPtr SecurityDescriptor, SecurityQualityOfService; }
    [StructLayout(LayoutKind.Sequential)] private struct IoStatus { public IntPtr Status, Information; }
    [StructLayout(LayoutKind.Sequential)] private struct FileTime { public uint Low, High; }
    [StructLayout(LayoutKind.Sequential)] private struct Info { public uint Attr; public FileTime Created, Accessed, Written; public uint Volume, SizeHi, SizeLo, Links, FileIndexHigh, FileIndexLow; }
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] private static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr security, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError=true)] private static extern bool GetFileInformationByHandle(SafeFileHandle file, out Info info);
    [DllImport("kernel32.dll", SetLastError=true)] private static extern bool SetFileInformationByHandle(SafeFileHandle file, int type, IntPtr data, uint length);
    [DllImport("kernel32.dll")] private static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll", SetLastError=true)] private static extern bool DuplicateHandle(IntPtr process, SafeFileHandle input, IntPtr target, out SafeFileHandle output, uint access, bool inherit, uint options);
    [DllImport("kernel32.dll")] private static extern IntPtr LocalFree(IntPtr value);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] private static extern bool ConvertStringSecurityDescriptorToSecurityDescriptorW(string sddl, uint revision, out IntPtr descriptor, out uint size);
    [DllImport("ntdll.dll")] private static extern int NtCreateFile(out IntPtr file, uint access, ref ObjectAttributes attributes, out IoStatus status, IntPtr size, uint attrs, uint sharing, uint disposition, uint options, IntPtr eaBuffer, uint eaLength);
    [DllImport("ntdll.dll")] private static extern int NtSetInformationFile(SafeFileHandle file,out IoStatus status,IntPtr data,uint length,int type);
    [DllImport("ntdll.dll")] private static extern uint RtlNtStatusToDosError(int status);
}
