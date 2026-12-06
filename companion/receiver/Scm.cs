using System.Runtime.InteropServices;

namespace Companion;

// Standard SCM hosting without registering a service at build/test time.
internal sealed class Scm(Func<CancellationToken,Task<int>> service)
{
    private const string Name="MoonlightUUCompanion";
    private readonly CancellationTokenSource stop=new();
    private Handler? handler;
    private ServiceMain? serviceMain;
    private IntPtr statusHandle;
    private int exit=2;
    internal static int Run(Func<CancellationToken,Task<int>> service) => new Scm(service).Dispatch();
    private int Dispatch()
    {
        serviceMain=Start;
        var table=new Entry[]{new(){Name=Name,Main=Marshal.GetFunctionPointerForDelegate(serviceMain)},new()};
        if(!StartServiceCtrlDispatcherW(table)) return 2;
        GC.KeepAlive(serviceMain);GC.KeepAlive(handler);
        stop.Dispose();return exit;
    }
    private void Start(uint argc,IntPtr argv)
    {
        handler=Control;
        statusHandle=RegisterServiceCtrlHandlerExW(Name,handler,IntPtr.Zero);
        if(statusHandle==IntPtr.Zero)return;
        Set(2,0,30000);
        try
        {
            // Health checks precede service registration; Kestrel's process still fails closed.
            Set(4,1,0);
            exit=service(stop.Token).GetAwaiter().GetResult();
        }
        catch {exit=2;}
        Set(1,0,0);
    }
    private uint Control(uint control,uint type,IntPtr data,IntPtr context)
    {
        if(control!=1)return 0;
        Set(3,0,15000);
        stop.Cancel();
        return 0;
    }
    private void Set(uint state,uint accepts,uint wait)
    {
        var s=new Status{Type=0x10,State=state,Accepted=accepts,Hint=wait,Checkpoint=wait>0?1u:0u,
            Error=state==1&&exit!=0?1066u:0, Specific=state==1?(uint)exit:0};
        _=SetServiceStatus(statusHandle,ref s);
    }
    [UnmanagedFunctionPointer(CallingConvention.Winapi)] private delegate void ServiceMain(uint argc,IntPtr argv);
    [UnmanagedFunctionPointer(CallingConvention.Winapi)] private delegate uint Handler(uint control,uint type,IntPtr data,IntPtr context);
    [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)] private struct Entry {public string? Name;public IntPtr Main;}
    [StructLayout(LayoutKind.Sequential)] private struct Status {public uint Type,State,Accepted,Error,Specific,Checkpoint,Hint;}
    [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)]private static extern bool StartServiceCtrlDispatcherW([In] Entry[] table);
    [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)]private static extern IntPtr RegisterServiceCtrlHandlerExW(string name,Handler cb,IntPtr context);
    [DllImport("advapi32.dll",SetLastError=true)]private static extern bool SetServiceStatus(IntPtr handle,ref Status status);
}
