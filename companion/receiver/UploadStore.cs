using System.ComponentModel;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.Win32.SafeHandles;

namespace Companion;

internal sealed record UploadRequest(string MappingId,string ParentPath,string Name,string Size,string RequestId,string ConflictPolicy,string MappingRevision);
internal sealed record MkdirRequest(string MappingId,string ParentPath,string Name,string RequestId,string OnConflict);
internal sealed record CommitRequest(string Size,string Sha256,string RequestId);
internal sealed record Receipt(string Owner,string Id,string MappingId,string ParentPath,string Part,
    NtDirectory.Identity File,NtDirectory.Identity Root,
    long Size,string State,string? FinalName,string? Sha256,string? RequestId,string? CommitRequestId,DateTimeOffset RetainUntil, string? CreateDigest=null, long NextOffset=0);

internal sealed class Upload(Receipt doc,Mapping mapping,NtDirectory parent,SafeFileHandle file,FileStream stream,UploadRequest request,string revision) : IDisposable
{
    public Receipt Doc=doc;
    public readonly Mapping Mapping=mapping;
    public readonly NtDirectory Parent=parent;
    public readonly SafeFileHandle File=file;
    public readonly FileStream Stream=stream;
    public readonly UploadRequest Request=request;
    public readonly string Revision=revision;
    public readonly SemaphoreSlim Guard=new(1,1);
    public readonly IncrementalHash Hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
    public readonly CancellationTokenSource Stop=new();
    public readonly long Started=Environment.TickCount64;
    public long LastActivity=Environment.TickCount64;
    public long Next;
    public string? MeasuredHash;
    public bool Published;
    public int UserCancelled;
    public void Dispose() {Stream.Dispose();File.Dispose();Parent.Dispose();Hash.Dispose();}
}

internal sealed partial class UploadStore : IAsyncDisposable
{
    internal const int ChunkMax=1048576, ClientMax=2, GlobalMax=4;
    internal const long FileMax=34359738368;
    private readonly Policy policy;
    private readonly object sync=new();
    private readonly Dictionary<string,Upload> active=new(StringComparer.Ordinal);
    private readonly Dictionary<string,Receipt> terminal=new(StringComparer.Ordinal);
    private readonly Dictionary<(string,string),(MkdirRequest Request,string Path,DateTimeOffset Time)> directories=new();
    private readonly Dictionary<(string,string),string> createIds=new();
    private readonly CancellationTokenSource stop=new();
    private readonly Task sweep;
    private readonly NtDirectory journal;
    internal UploadStore(Policy policy)
    {
        this.policy=policy;
        journal=NtDirectory.PinAbsolute(policy.JournalPath);
        Recover();
        sweep=Sweep();
    }
    internal static long Int(string? raw)
    {
        if(string.IsNullOrEmpty(raw)||raw.Length>19||raw.Any(c=>c<'0'||c>'9')||
            !long.TryParse(raw,NumberStyles.None,CultureInfo.InvariantCulture,out long l)) throw new PolicyError(400,"invalid_integer");
        return l;
    }
    internal static string Dec(long size) => size.ToString(CultureInfo.InvariantCulture);
    private static string RequestId(string s)
    {
        if(s.Length is <1 or >128 || !s.All(c=>char.IsAsciiLetterOrDigit(c)||c is '-' or '_' or '.'))
            throw new PolicyError(400,"invalid_request_id");
        return s;
    }
    private static bool ExistsRace(Win32Exception e) => e.NativeErrorCode is 80 or 183;
    private void Save(Receipt r)
    {
        string temp=Path.Combine(policy.JournalPath,r.Id+"."+Guid.NewGuid().ToString("N")+".new");
        string path=Path.Combine(policy.JournalPath,r.Id+".json");
        bool created=false;
        try
        {
            using(var f=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            { created=true; JsonSerializer.Serialize(f,r,Policy.Json); f.Flush(true); }
            System.IO.File.Move(temp,path,true);
            created=false;
        }
        finally { if(created) System.IO.File.Delete(temp); }
    }
    private void Recover()
    {
        foreach(string p in Directory.EnumerateFiles(policy.JournalPath,"*.json",SearchOption.TopDirectoryOnly))
        {
            string id=Path.GetFileNameWithoutExtension(p);
            if(!ValidId(id) || System.IO.File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint)) continue;
            Receipt? r;
            try
            {
                using var fs=System.IO.File.OpenRead(p);
                if(fs.Length>32768) continue;
                r=JsonSerializer.Deserialize<Receipt>(fs,Policy.Json);
                if(r is null||r.Id!=id||!ValidId(r.Owner,64)||!NtDirectory.ValidPart(r.Part)) continue;
            }
            catch {continue;}
            try
            {
                if(r.State is "open" or "publishing")
                {
                    if(!policy.Mappings.TryGetValue(r.MappingId,out var m)||m.Identity!=r.Root) continue;
                    try
                    {
                        using var dir=m.Root.OpenParent(r.ParentPath,m.Identity);
                        if(r.State=="publishing" && r.FinalName!=null && dir.IsSamePublishedFile(r.FinalName,r.File))
                        {
                            r=r with {State="committed",RetainUntil=DateTimeOffset.UtcNow.AddHours(25),NextOffset=r.Size};
                        }
                        else
                        {
                            try { using var f=dir.OpenOwnedPart(r.Part,r.File);NtDirectory.DeleteOnClose(f); }
                            catch(Win32Exception ex) when(ex.NativeErrorCode is 2 or 3){}
                            r=r with {State="expired",FinalName=null,Sha256=null,RetainUntil=DateTimeOffset.UtcNow.AddHours(25)};
                        }
                    }
                    catch(PolicyError pe) when(pe.Code=="unsafe_path")
                    {
                        r=r with {State="expired",FinalName=null,Sha256=null,RetainUntil=DateTimeOffset.UtcNow.AddHours(25)};
                    }
                    catch(Win32Exception ex) when(ex.NativeErrorCode is 2 or 3)
                    {
                        r=r with {State="expired",FinalName=null,Sha256=null,RetainUntil=DateTimeOffset.UtcNow.AddHours(25)};
                    }
                    Save(r);
                }
                if(r.State is not ("committed" or "cancelled" or "expired")) continue;
                if(r.RetainUntil<=DateTimeOffset.UtcNow) {System.IO.File.Delete(p);continue;}
                terminal[id]=r;
                if(r.RequestId!=null) createIds[(r.Owner,r.RequestId)]=id;
            }
            catch { throw new PolicyError(503,"journal_unavailable"); }
        }
    }
    internal static bool ValidId(string? id,int n=32) => id?.Length==n && id.All(c=> c is >= '0' and <= '9' or >= 'a' and <= 'f');
    internal Snapshot Snapshot()
    {
        try {return policy.Load();}
        catch {AbortInvalid(null);throw;}
    }
    internal void OnSnapshot(Snapshot s) => AbortInvalid(s);
    private void AbortInvalid(Snapshot? s)
    {
        Upload[] abort;
        lock(sync) abort=active.Values.Where(u=>s==null||s.Revision!=u.Revision||!s.Allowed(u.Doc.Owner,u.Doc.MappingId)).ToArray();
        foreach(var u in abort) {u.Stop.Cancel();_ = AbortQueued(u,"expired");}
    }
    private bool Permitted(Upload u,string owner)
    {
        var snap=Snapshot();
        if (u.Revision!=snap.Revision || !snap.Allowed(owner,u.Doc.MappingId))
        {u.Stop.Cancel();return false;}
        return !u.Stop.IsCancellationRequested;
    }
    private async Task AbortQueued(Upload u,string state)
    {
        await u.Guard.WaitAsync().ConfigureAwait(false);
        try {if (u.Doc.State=="open") StopLocked(u,state); }
        catch { /* journal remains available for verified recovery */ }
        finally {u.Guard.Release();}
    }
    private async Task Sweep()
    {
        using var ticks=new PeriodicTimer(TimeSpan.FromSeconds(1));
        try
        {
            while(await ticks.WaitForNextTickAsync(stop.Token))
            {
                try {OnSnapshot(Snapshot());} catch(PolicyError){}
                Upload[] expired;
                KeyValuePair<string,Receipt>[] old;
                lock(sync) {
                    expired=active.Values.Where(Expired).ToArray();
                    old=terminal.Where(p=>p.Value.RetainUntil<DateTimeOffset.UtcNow).ToArray();
                    foreach(var t in old) {terminal.Remove(t.Key); if(t.Value.RequestId!=null) createIds.Remove((t.Value.Owner,t.Value.RequestId)); }
                    foreach(var key in directories.Where(p=>p.Value.Time<DateTimeOffset.UtcNow.AddHours(-25)).Select(p=>p.Key).ToArray()) directories.Remove(key);
                }
                foreach(var u in expired) {u.Stop.Cancel();await AbortQueued(u,"expired");}
                foreach(var t in old) try{System.IO.File.Delete(Path.Combine(policy.JournalPath,t.Key+".json"));}catch(IOException){}
            }
        }
        catch(OperationCanceledException) when(stop.IsCancellationRequested){}
    }
    private bool Expired(Upload u) =>
        Environment.TickCount64-Volatile.Read(ref u.LastActivity)>=policy.Idle*1000L ||
        Environment.TickCount64-u.Started>=policy.Lifetime*1000L;
    private void StopLocked(Upload u,string state)
    {
        if(u.Doc.State!="open"||u.Published) return;
        u.Stream.Dispose();
        NtDirectory.DeleteOnClose(u.File);
        u.Dispose();
        var next=u.Doc with {State=state, FinalName=null,Sha256=null, RetainUntil=DateTimeOffset.UtcNow.AddHours(25),NextOffset=u.Next};
        u.Doc=next;
        lock(sync){active.Remove(next.Id);terminal[next.Id]=next;}
        Save(next);
    }
    private void CheckLocked(Upload u,string owner)
    {
        if(u.Doc.State!="open") throw new PolicyError(410,"expired");
        if(Expired(u)) {StopLocked(u,"expired");throw new PolicyError(410,"expired");}
        if(!Permitted(u,owner)) {StopLocked(u,"expired");throw new PolicyError(409,"mapping_revision_changed");}
        try {u.Mapping.Root.VerifyParent(u.Doc.ParentPath,u.Mapping.Identity,u.Parent.Id);}
        catch(PolicyError){StopLocked(u,"expired");throw;}
        catch(Win32Exception ex) when(ex.NativeErrorCode is 2 or 3 or 5 or 32 or 4390 or 4394)
        {StopLocked(u,"expired");throw new PolicyError(403,"unsafe_path");}
    }
    private void Quota(Mapping m,long more)
    {
        var di=new DriveInfo(m.Root.Drive);
        long reserve=policy.Reserve??Math.Max(1L<<30,di.TotalSize/50);
        long available=di.AvailableFreeSpace;
        long outstanding=0;
        lock(sync) foreach(var u in active.Values)
            if (u.Mapping.Identity.Volume==m.Identity.Volume)
                outstanding=checked(outstanding+u.Doc.Size-Volatile.Read(ref u.Next));
        if(reserve>available || more>available-reserve || outstanding>available-reserve-more)
            throw new PolicyError(507,"insufficient_storage",true);
    }
    internal IResult Mkdir(string owner,Snapshot snap,MkdirRequest q)
    {
        if(!snap.Allowed(owner,q.MappingId)) throw new PolicyError(403,"mapping_not_writable");
        RequestId(q.RequestId);Names.Part(q.Name);Names.Relative(q.ParentPath);
        if(q.OnConflict is not ("rename" or "fail" or "reuse")) throw new PolicyError(400,"invalid_conflict_policy");
        lock(sync)
        {
            if(directories.TryGetValue((owner,q.RequestId),out var replay))
            {
                if(replay.Request!=q) throw new PolicyError(409,"request_conflict");
                return Results.Json(new{path=replay.Path,created=false});
            }
            if(directories.Count>=100_000) throw new PolicyError(429,"directory_limit",true);
            var m=policy.Mappings[q.MappingId];
            using var p=m.Root.OpenParent(q.ParentPath,m.Identity);
            if(policy.Load().Revision!=snap.Revision) throw new PolicyError(409,"mapping_revision_changed");
            for(int i=0;i<1024;++i)
            {
                string name=Names.Candidate(q.Name,i,true);
                try
                {
                    p.CreateChild(name);
                    string rel=Names.Combine(q.ParentPath,name);
                    directories.Add((owner,q.RequestId),(q,rel,DateTimeOffset.UtcNow));
                    return Results.Json(new{path=rel,created=true},statusCode:201);
                }
                catch(Win32Exception ex) when(ExistsRace(ex))
                {
                    if(q.OnConflict!="rename") throw new PolicyError(409,"name_conflict");
                }
            }
        }
        throw new PolicyError(409,"name_conflict");
    }
    internal IResult Create(string owner,Snapshot snap,UploadRequest q)
    {
        if(!snap.Allowed(owner,q.MappingId)) throw new PolicyError(403,"mapping_not_writable");
        if(snap.Revision!=q.MappingRevision) throw new PolicyError(409,"mapping_revision_changed");
        RequestId(q.RequestId);Names.Part(q.Name);Names.Relative(q.ParentPath);
        if(q.ConflictPolicy is not("rename" or "fail")) throw new PolicyError(400,"invalid_conflict_policy");
        long declared=Int(q.Size);if(declared>FileMax)throw new PolicyError(413,"file_too_large");
        string digest=Convert.ToHexStringLower(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(q,Policy.Json)));
        lock(sync)
        {
            if(createIds.TryGetValue((owner,q.RequestId),out string? found))
            {
                if(active.TryGetValue(found,out var prev))
                {
                    if(prev.Request!=q) throw new PolicyError(409,"request_conflict");
                    return Created(prev,200);
                }
                if(!terminal.TryGetValue(found,out var ended)||ended.CreateDigest!=digest)
                    throw new PolicyError(409,"request_conflict");
                return Results.Json(new{id=ended.Id,nextOffset=Dec(ended.NextOffset),maxChunkBytes=ChunkMax,expiresInSec=policy.Idle});
            }
            if(active.Count>=GlobalMax || active.Values.Count(x=>x.Doc.Owner==owner)>=ClientMax || terminal.Count>=100_000)
                throw new PolicyError(429,"upload_limit",true);
            var m=policy.Mappings[q.MappingId];
            Quota(m,declared);
            var p=m.Root.OpenParent(q.ParentPath,m.Identity);
            SafeFileHandle? f=null;FileStream? stream=null;
            string id=Convert.ToHexStringLower(RandomNumberGenerator.GetBytes(16)), part=".moonlight-upload."+id+".part";
            try
            {
                if(policy.Load().Revision!=snap.Revision) throw new PolicyError(409,"mapping_revision_changed");
                p.RejectReparseChild(q.Name);
                f=p.CreatePart(part);
                stream=new FileStream(new SafeFileHandle(f.DangerousGetHandle(),false),FileAccess.Write,65536,false);
                var r=new Receipt(owner,id,q.MappingId,q.ParentPath,part,NtDirectory.GetId(f),m.Identity,
                    declared,"open",null,null,q.RequestId,null,DateTimeOffset.UtcNow.AddHours(25),digest);
                Save(r);
                var u=new Upload(r,m,p,f,stream,q,snap.Revision);
                active.Add(id,u);createIds.Add((owner,q.RequestId),id);
                return Created(u,201);
            }
            catch
            {
                stream?.Dispose();
                if(f!=null) {try{NtDirectory.DeleteOnClose(f);}finally{f.Dispose();}}
                p.Dispose();throw;
            }
        }
    }
    private IResult Created(Upload u,int status) => Results.Json(new {id=u.Doc.Id,nextOffset=Dec(Volatile.Read(ref u.Next)),
        maxChunkBytes=ChunkMax,expiresInSec=policy.Idle},statusCode:status);
    private (Upload? U,Receipt? R) Find(string owner,string id)
    {
        if(!ValidId(id)) throw new PolicyError(404,"upload_not_found");
        lock(sync)
        {
            if(active.TryGetValue(id,out var u)&&u.Doc.Owner==owner)return(u,null);
            if(terminal.TryGetValue(id,out var r)&&r.Owner==owner)return(null,r);
        }
        throw new PolicyError(404,"upload_not_found");
    }
    internal IResult Status(string owner,string id)
    {
        var (u,r)=Find(owner,id);
        if(r!=null) return StatusResult(r,r.State=="committed"?r.Size:r.NextOffset);
        var current=u!.Doc;
        if(current.State=="open"&&Expired(u))throw new PolicyError(410,"expired");
        return StatusResult(current,Volatile.Read(ref u.Next));
    }
    private static IResult StatusResult(Receipt r,long next) => Results.Json(new {state=r.State,nextOffset=Dec(next),mappingId=r.MappingId,
        finalPath=r.FinalName==null?null:Names.Combine(r.ParentPath,r.FinalName),size=Dec(r.Size),sha256=r.Sha256});
    private static IResult Final(Receipt r,int status) => Results.Json(new {state="committed",mappingId=r.MappingId,
        finalPath=Names.Combine(r.ParentPath,r.FinalName!),size=Dec(r.Size),sha256=r.Sha256},statusCode:status);

    internal async Task<IResult> Chunk(string owner,string id,HttpRequest request,CancellationToken cancellation)
    {
        var (u,r)=Find(owner,id);
        if(r!=null) throw new PolicyError(r.State=="expired"?410:409,r.State=="expired"?"expired":"upload_closed");
        long offset=Int(request.Query["offset"].Count==1?request.Query["offset"][0]:null);
        if(request.Headers.ContainsKey("Content-Encoding")||request.Headers.ContainsKey("Transfer-Encoding")||
            !string.Equals(request.ContentType,"application/octet-stream",StringComparison.OrdinalIgnoreCase)||
            request.ContentLength is not long len || len<1) throw new PolicyError(400,"invalid_chunk");
        if(len>ChunkMax) throw new PolicyError(413,"chunk_too_large");
        if(!u!.Guard.Wait(0)) throw new PolicyError(409,"chunk_in_flight",true);
        try
        {
            CheckLocked(u,owner);
            if(offset!=u.Next) return Results.Json(new{code="offset_mismatch",retryable=false,nextOffset=Dec(u.Next)},statusCode:409);
            if(len>u.Doc.Size-u.Next) throw new PolicyError(413,"size_exceeded");
            Quota(u.Mapping,0);
            using var linked=CancellationTokenSource.CreateLinkedTokenSource(cancellation,u.Stop.Token);
            linked.CancelAfter(TimeSpan.FromSeconds(policy.Idle));
            byte[] buffer=System.Buffers.ArrayPool<byte>.Shared.Rent((int)Math.Min(65536,len));
            try
            {
                long remain=len;
                while(remain>0)
                {
                    int n=await request.Body.ReadAsync(buffer.AsMemory(0,(int)Math.Min(buffer.Length,remain)),linked.Token);
                    if(n==0) throw new IOException();
                    linked.CancelAfter(TimeSpan.FromSeconds(policy.Idle));
                    linked.Token.ThrowIfCancellationRequested();
                    u.Stream.Write(buffer.AsSpan(0,n));
                    u.Hash.AppendData(buffer.AsSpan(0,n));remain-=n;
                    Volatile.Write(ref u.LastActivity,Environment.TickCount64);
                }
                if(!Permitted(u,owner)) throw new OperationCanceledException();
                Interlocked.Add(ref u.Next,len);
            }
            catch
            {
                StopLocked(u,u.Stop.IsCancellationRequested && Volatile.Read(ref u.UserCancelled)==0?"expired":"cancelled");
                throw new PolicyError(410,"upload_interrupted");
            }
            finally {System.Buffers.ArrayPool<byte>.Shared.Return(buffer,clearArray:true);}
            return Results.Json(new {nextOffset=Dec(u.Next)});
        }
        finally {u.Guard.Release();}
    }
    internal async Task<IResult> Commit(string owner,string id,CommitRequest q,CancellationToken ct)
    {
        long size=Int(q.Size);
        RequestId(q.RequestId);
        if(!ValidId(q.Sha256,64))throw new PolicyError(400,"invalid_sha256");
        var (u,r)=Find(owner,id);
        if(r!=null)
        {
            if(r.State=="expired")throw new PolicyError(410,"expired");
            if(r.State!="committed")throw new PolicyError(409,"upload_closed");
            if(!Snapshot().Allowed(owner,r.MappingId))throw new PolicyError(403,"mapping_not_writable");
            if(r.Size!=size||r.Sha256!=q.Sha256||r.CommitRequestId!=q.RequestId)throw new PolicyError(409,"request_conflict");
            return Final(r,200);
        }
        await u!.Guard.WaitAsync(ct);
        try
        {
            if(u.Doc.State=="committed")
            {
                if(u.Doc.Size==size&&u.Doc.Sha256==q.Sha256&&u.Doc.CommitRequestId==q.RequestId)return Final(u.Doc,200);
                throw new PolicyError(409,"request_conflict");
            }
            CheckLocked(u,owner);
            if(u.Next!=u.Doc.Size||size!=u.Doc.Size)throw new PolicyError(422,"size_mismatch");
            u.MeasuredHash??=Convert.ToHexStringLower(u.Hash.GetHashAndReset());
            if(u.MeasuredHash!=q.Sha256)throw new PolicyError(422,"sha256_mismatch");
            if(!u.Published)
            {
                if(u.Stream.CanWrite){u.Stream.Flush(true);u.Stream.Dispose();}
                Receipt publishing=u.Doc;
                bool done=false;
                for(int i=0;i<1024;++i)
                {
                    CheckLocked(u,owner);
                    var name=Names.Candidate(u.Request.Name,i,false);
                    publishing=u.Doc with {State="publishing",FinalName=name,Sha256=q.Sha256,CommitRequestId=q.RequestId,
                        RetainUntil=DateTimeOffset.UtcNow.AddHours(25),NextOffset=u.Next};
                    Save(publishing);
                    CheckLocked(u,owner);
                    try {u.Parent.RejectReparseChild(name);}
                    catch(PolicyError){StopLocked(u,"cancelled");throw;}
                    try {u.Parent.Publish(u.File,name,u.Doc.File);u.Published=true;done=true;break;}
                    catch(Win32Exception e) when(ExistsRace(e)) {
                        if(u.Request.ConflictPolicy=="fail"){StopLocked(u,"cancelled");throw new PolicyError(409,"name_conflict");}
                    }
                }
                if(!done){StopLocked(u,"cancelled");throw new PolicyError(409,"name_conflict");}
                u.Doc=publishing with {State="committed"};
                u.Dispose();
                lock(sync){active.Remove(id);terminal[id]=u.Doc;}
                Save(u.Doc);
            }
            return Final(u.Doc,201);
        }
        finally {u.Guard.Release();}
    }
    internal async Task<IResult> Cancel(string owner,string id,CancellationToken ct)
    {
        var(u,r)=Find(owner,id);
        if(u==null)return CancelResult(r!);
        Interlocked.Exchange(ref u.UserCancelled,1);
        u.Stop.Cancel();
        await u.Guard.WaitAsync(ct);
        try {if(u.Doc.State=="open")StopLocked(u,"cancelled");return CancelResult(u.Doc);}
        finally {u.Guard.Release();}
    }
    private static IResult CancelResult(Receipt r) => r.State=="committed"
        ? Results.Json(new{code="already_committed",retryable=false,state="committed",finalPath=Names.Combine(r.ParentPath,r.FinalName!)},statusCode:409)
        : Results.NoContent();
    public async ValueTask DisposeAsync()
    {
        stop.Cancel();
        await sweep;
        Upload[] items;
        lock(sync) items=active.Values.ToArray();
        foreach(var u in items){u.Stop.Cancel();await AbortQueued(u,"expired");}
        journal.Dispose();stop.Dispose();
    }
}
