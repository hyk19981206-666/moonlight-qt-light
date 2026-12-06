using System.Diagnostics;
using System.Net;
using System.Net.Http.Json;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;

static class Loopback
{
    const long Large=(3L<<30)+17;
    const int Block=1048576;
    static readonly string Prefix="/api/v1/companion";
    static string work="", receiver="", setup="", policy="", state="", mapping="", journal="";
    static X509Certificate2 server=null!,a=null!,b=null!,c=null!;
    static object Config(long? reserve=null,bool productionHealth=false)=>new {port=productionHealth?48021:0,sunshineConfig=setup,sunshineState=state,journalDirectory=journal,
        serverCertificatePem=Path.Combine(work,"local-cert.pem"),serverPrivateKeyPem=Path.Combine(work,"local-key.pem"),
        writableMappingIds=new[]{"m1"},clientWritableMappingIds=new Dictionary<string,string[]>{[Pin(a)]=["m1"],[Pin(b)]=["m1"]},
        testReserveBytes=reserve,testIdleTimeoutSec=productionHealth?(int?)null:8,testLifetimeSec=productionHealth?(int?)null:86400};
    static int passed,failed,skipped;
    static readonly List<string> skippedNames=new();
    static Fixture host=null!;
    static string size(long n)=>n.ToString(System.Globalization.CultureInfo.InvariantCulture);
    static void Assert(bool ok,string code="assertion_failed"){if(!ok)throw new InvalidOperationException(code);}
    static string Pin(X509Certificate2 cert)=>cert.GetCertHashString(HashAlgorithmName.SHA256).ToLowerInvariant();
    static X509Certificate2 Cert(string cn,bool isServer)
    {
        using var key=RSA.Create(2048);
        var req=new CertificateRequest("CN="+cn,key,HashAlgorithmName.SHA256,RSASignaturePadding.Pkcs1);
        req.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.DigitalSignature|X509KeyUsageFlags.KeyEncipherment,true));
        req.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection{new(isServer?"1.3.6.1.5.5.7.3.1":"1.3.6.1.5.5.7.3.2")},true));
        using var raw=req.CreateSelfSigned(DateTimeOffset.UtcNow.AddMinutes(-5),DateTimeOffset.UtcNow.AddDays(1));
        byte[] pfx=raw.Export(X509ContentType.Pkcs12);
        try{return X509CertificateLoader.LoadPkcs12(pfx,null,X509KeyStorageFlags.DefaultKeySet|X509KeyStorageFlags.Exportable);}
        finally {CryptographicOperations.ZeroMemory(pfx);}
    }
    static void Atomic(string path,string value)
    {
        File.WriteAllText(path+".next",value,new UTF8Encoding(false));File.Move(path+".next",path,true);
    }
    static void State(params X509Certificate2[] clients)=>Atomic(state,JsonSerializer.Serialize(new {root=new {named_devices=clients.Select(k=>new{cert=k.ExportCertificatePem()})}}));
    sealed class Fixture : IDisposable
    {
        public Process Child=null!;
        public int Port;
        public static async Task<Fixture> Start()
        {
            var result=new Fixture();
            var p=new ProcessStartInfo(receiver) {CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=work};
            if(receiver.EndsWith("dotnet.exe",StringComparison.OrdinalIgnoreCase))p.ArgumentList.Add(Loopback.Args[2]);
            foreach(var q in new[]{"--fixture","--config",policy})p.ArgumentList.Add(q);
            result.Child=Process.Start(p)!;
            try {
                string? line=await result.Child.StandardOutput.ReadLineAsync().WaitAsync(TimeSpan.FromSeconds(15));
                if(line==null||!line.StartsWith("ready port=",StringComparison.Ordinal)||!int.TryParse(line[11..],out result.Port))
                {
                    string err=(await result.Child.StandardError.ReadLineAsync().WaitAsync(TimeSpan.FromSeconds(2)))??"no_status";
                    throw new InvalidOperationException(new[]{"policy_unavailable","startup_unavailable","journal_unavailable",
                      "configuration_invalid","unsafe_mapping","mapping_unavailable"}.Contains(err)?err:"receiver_unavailable");
                }
                return result;
            }catch{result.Dispose();throw;}
        }
        public HttpClient Client(X509Certificate2? cert,string? expected=null)
        {
            var h=new HttpClientHandler{AllowAutoRedirect=false,UseProxy=false,ClientCertificateOptions=ClientCertificateOption.Manual,
                ServerCertificateCustomValidationCallback=(_,srv,_,_)=>srv!=null&&Pin(srv)==(expected??Pin(server))};
            if(cert!=null) h.ClientCertificates.Add(cert);
            return new HttpClient(h){BaseAddress=new Uri("https://127.0.0.1:"+Port+Prefix+"/"),DefaultRequestVersion=HttpVersion.Version11,
                DefaultVersionPolicy=HttpVersionPolicy.RequestVersionExact,Timeout=TimeSpan.FromSeconds(30)};
        }
        public void Dispose(){if(Child==null)return;try{if(!Child.HasExited){Child.Kill();Child.WaitForExit(10000);}}finally{Child.Dispose();}}
    }
    static async Task<JsonElement> Send(HttpClient h,HttpMethod method,string path,int n,object? value=null,HttpContent? raw=null)
    {
        using var q=new HttpRequestMessage(method,path){Content=raw??(value!=null?JsonContent.Create(value):null)};
        if(raw?.Headers.ContentLength > Block) q.Headers.ExpectContinue=true;
        using var reply=await h.SendAsync(q);
        Assert((int)reply.StatusCode==n,"status_expected_"+n+"_actual_"+(int)reply.StatusCode);
        if(n==204)return default;
        using var d=JsonDocument.Parse(await reply.Content.ReadAsStringAsync());
        return d.RootElement.Clone();
    }
    static async Task<(int Status,string Body)> SendRaw(HttpClient h,HttpMethod method,string path,object? value=null,HttpContent? raw=null)
    {
        using var q=new HttpRequestMessage(method,path){Content=raw??(value!=null?JsonContent.Create(value):null)};
        using var reply=await h.SendAsync(q);
        return ((int)reply.StatusCode,await reply.Content.ReadAsStringAsync());
    }
    static void AssertNoHostLeak(string body,string outside)
    {
        string workParent=Path.GetDirectoryName(work)??"";
        string[] forbidden=[workParent,workParent.Replace('\\','/'),work,work.Replace('\\','/'),mapping,mapping.Replace('\\','/'),outside,outside.Replace('\\','/')];
        foreach(var token in forbidden)
            if(token.Length>0) Assert(!body.Contains(token,StringComparison.OrdinalIgnoreCase),"host_path_leaked_in_response");
    }
    static void AssertSentinelIntact(string outside,string sentinelPath,byte[] expectedBytes,string expectedSha)
    {
        var entries=Directory.EnumerateFileSystemEntries(outside,"*",SearchOption.AllDirectories).ToArray();
        Assert(entries.Length==1&&string.Equals(entries[0],sentinelPath,StringComparison.OrdinalIgnoreCase),"outside_dir_modified");
        Assert(File.ReadAllBytes(sentinelPath).SequenceEqual(expectedBytes),"sentinel_bytes_changed");
        Assert(FileSha(sentinelPath)==expectedSha,"sentinel_sha_changed");
    }
    static void CreateJunction(string linkPath,string targetPath)
    {
        var psi=new ProcessStartInfo("cmd.exe"){CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true};
        psi.ArgumentList.Add("/c");psi.ArgumentList.Add("mklink");psi.ArgumentList.Add("/J");psi.ArgumentList.Add(linkPath);psi.ArgumentList.Add(targetPath);
        using var proc=Process.Start(psi)!;
        proc.WaitForExit(10000);
        Assert(proc.ExitCode==0,"mklink_junction_failed");
        Assert(File.GetAttributes(linkPath).HasFlag(FileAttributes.ReparsePoint),"junction_not_reparse_point");
    }
    static void SafeRemoveJunction(string linkPath)
    {
        try
        {
            if(Directory.Exists(linkPath)&&File.GetAttributes(linkPath).HasFlag(FileAttributes.ReparsePoint))
                Directory.Delete(linkPath,false);
        }
        catch{}
    }
    static async Task<string> Rev(HttpClient h)
    {
        var c=await Send(h,HttpMethod.Get,"capability",200);
        Assert(c.GetProperty("version").GetInt32()==1&&c.GetProperty("writableMappingIds")[0].GetString()=="m1");
        return c.GetProperty("mappingRevision").GetString()!;
    }
    static string Request()=>Guid.NewGuid().ToString("N");
    static object Init(string name,long length,string rev,string req,string parent="",string mode="rename",string id="m1")=>
        new {mappingId=id,parentPath=parent,name,size=size(length),requestId=req,conflictPolicy=mode,mappingRevision=rev};
    static async Task<string> Create(HttpClient h,string name,long length,string parent="")=>
        (await Send(h,HttpMethod.Post,"uploads",201,Init(name,length,await Rev(h),Request(),parent))).GetProperty("id").GetString()!;
    static async Task<JsonElement> Chunk(HttpClient h,string id,long offset,byte[] bytes,int count,int expected=200)
    {
        using var content=new ByteArrayContent(bytes,0,count);
        content.Headers.ContentType=new("application/octet-stream");
        content.Headers.ContentLength=count;
        return await Send(h,HttpMethod.Put,"uploads/"+id+"/chunks?offset="+size(offset),expected,raw:content);
    }
    static object Commit(long len,string hash,string? request=null)=>new {size=size(len),sha256=hash,requestId=request??Request()};
    static string FileSha(string path){using var f=File.OpenRead(path);return Convert.ToHexStringLower(SHA256.HashData(f));}
    static async Task<string> Transfer(HttpClient h,string name,byte[] bytes,string parent="")
    {
        string id=await Create(h,name,bytes.Length,parent);
        if(bytes.Length>0) await Chunk(h,id,0,bytes,bytes.Length);
        string hash=Convert.ToHexStringLower(SHA256.HashData(bytes));
        var body=Commit(bytes.Length,hash);
        var final=await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",201,body);
        string rel=final.GetProperty("finalPath").GetString()!;
        Assert(File.ReadAllBytes(Path.Combine(mapping,rel)).SequenceEqual(bytes));
        Assert(FileSha(Path.Combine(mapping,rel))==hash);
        var replay=await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",200,body);
        Assert(replay.GetProperty("finalPath").GetString()==rel);
        return rel;
    }
    sealed class CancelledUserUpload : HttpContent
    {
        public readonly TaskCompletionSource Sent=new(TaskCreationOptions.RunContinuationsAsynchronously);
        public CancelledUserUpload(){Headers.ContentType=new("application/octet-stream");}
        protected override bool TryComputeLength(out long length){length=131072;return true;}
        protected override Task SerializeToStreamAsync(Stream stream,TransportContext? c)=>SerializeToStreamAsync(stream,c,CancellationToken.None);
        protected override async Task SerializeToStreamAsync(Stream stream,TransportContext? c,CancellationToken ct)
        {
            await stream.WriteAsync(new byte[65536],ct);
            await stream.FlushAsync(ct);
            Sent.TrySetResult();
            await Task.Delay(Timeout.InfiniteTimeSpan,ct);
        }
    }
    static async Task Refused(HttpClient h)
    {
        try{using var r=await h.GetAsync("capability");}
        catch(HttpRequestException){return;}
        throw new InvalidOperationException("tls_should_fail");
    }
    static async Task Test(string name,Func<Task> run)
    {
        try{await run();passed++;Console.WriteLine("PASS "+name);}
        catch(Exception e){failed++;string reason=e is InvalidOperationException && System.Text.RegularExpressions.Regex.IsMatch(e.Message,@"^[A-Za-z0-9_]{1,90}\z")?e.Message:e.GetType().Name;Console.WriteLine("FAIL "+name+" "+reason);}
    }
    static void Skip(string name){skipped++;skippedNames.Add(name);Console.WriteLine("SKIP "+name);}
    static string[] Args=[];
    static async Task<int> Main(string[] args)
    {
        Args=args;
        if(args.Length<2)return 2;
        work=Path.GetFullPath(args[0]);receiver=Path.GetFullPath(args[1]);
        string? workRoot=Path.GetPathRoot(work);
        Assert(!string.IsNullOrWhiteSpace(work)&&!string.Equals(work.TrimEnd('\\'),workRoot?.TrimEnd('\\'),StringComparison.OrdinalIgnoreCase),"fixture_invalid_work_dir");
        setup=Path.Combine(work,"fixture-sources","sunshine.conf");
        state=Path.Combine(work,"fixture-sources","sunshine_state.json");
        policy=Path.Combine(work,"fixture-sources","companion.json");
        mapping=Path.Combine(work,"fixture-data");
        journal=Path.Combine(work,"fixture-journal");
        foreach(var d in new[]{Path.GetDirectoryName(setup)!,mapping,journal})Directory.CreateDirectory(d);
        using var ca=Cert("FixtureA",false);using var cb=Cert("FixtureB",false);using var cc=Cert("FixtureC",false);using var cs=Cert("FixtureServer",true);
        a=ca;b=cb;c=cc;server=cs;
        File.WriteAllText(Path.Combine(work,"local-cert.pem"),server.ExportCertificatePem());
        using(var priv=server.GetRSAPrivateKey()!)File.WriteAllText(Path.Combine(work,"local-key.pem"),priv.ExportPkcs8PrivateKeyPem());
        void Mappings(string path)=>Atomic(setup,"file_mappings = base64:"+Convert.ToBase64String(JsonSerializer.SerializeToUtf8Bytes(new[]{
            new{id="m1",name="fixture",path,mode="read"}})));
        Mappings(mapping);State(a,b);Atomic(policy,JsonSerializer.Serialize(Config()));
        try{
            if(!receiver.EndsWith("dotnet.exe",StringComparison.OrdinalIgnoreCase))
                await Test("clean_path_published_health",async()=>{
                    Atomic(policy,JsonSerializer.Serialize(Config(productionHealth:true)));
                    var p=new ProcessStartInfo(receiver){CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=work};
                    p.ArgumentList.Add("--health-check");p.ArgumentList.Add("--config");p.ArgumentList.Add(policy);
                    string win=Environment.GetFolderPath(Environment.SpecialFolder.Windows);
                    p.Environment["PATH"]=Path.Combine(win,"System32")+";"+win+";"+Path.Combine(win,"System32","Wbem");
                    foreach(var env in p.Environment.Keys.Where(k=>k.StartsWith("DOTNET_ROOT",StringComparison.OrdinalIgnoreCase)).ToArray())p.Environment.Remove(env);
                    using var child=Process.Start(p)!;
                    try {
                        await child.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(20));
                        string output=(await child.StandardOutput.ReadToEndAsync()).Trim(), stderr=await child.StandardError.ReadToEndAsync();
                        Assert(child.ExitCode==0&&stderr.Length==0,"clean_path_health_failed");
                        using var jd=JsonDocument.Parse(output);
                        Assert(jd.RootElement.GetProperty("version").GetString()=="1.0.0"&&jd.RootElement.GetProperty("mappingCount").GetInt32()==1);
                        Console.WriteLine("HEALTH exit=0 "+output);
                    } finally {if(!child.HasExited)child.Kill();Atomic(policy,JsonSerializer.Serialize(Config()));}
                });
            else Skip("clean_path_published_health_requires_published_exe");
            host=await Fixture.Start();
            using var h=host.Client(a);using var peer=host.Client(b);
            await Test("paired_subject_and_capability",async()=>{await Rev(h);});
            await Test("required_client_certificate",async()=>{using var none=host.Client(null);await Refused(none);});
            await Test("unpaired_subject",async()=>{using var outsider=host.Client(c);await Refused(outsider);});
            await Test("server_pin_mismatch",async()=>{using var wrong=host.Client(a,Pin(c));await Refused(wrong);});
            await Test("owner_scoped_status",async()=>{string id=await Create(h,"owner.bin",0);await Send(peer,HttpMethod.Get,"uploads/"+id,404);await Send(h,HttpMethod.Delete,"uploads/"+id,204);});
            await Test("explicit_mapping_grant",async()=>{
                string rev=await Rev(h);
                await Send(h,HttpMethod.Post,"uploads",403,Init("ordinary.bin",1,rev,Request(),id:"other"));
            });
            await Test("revocation_existing_connection",async()=>{
                string id=await Create(h,"撤销.bin",1);
                State(b);
                try{await Chunk(h,id,0,[7],1,403);}
                finally{State(a,b);}
                await Task.Delay(1200);Assert(!File.Exists(Path.Combine(mapping,"撤销.bin")));
            });
            await Test("unavailable_policy_existing_connection",async()=>{
                string id=await Create(h,"policy.bin",1);
                Atomic(state,"{");
                try{await Chunk(h,id,0,[7],1,503);}
                finally{State(a,b);}
                await Task.Delay(1200);Assert(!File.Exists(Path.Combine(mapping,"policy.bin")));
            });
            await Test("mapping_change_existing_connection",async()=>{
                string id=await Create(h,"relocated.bin",1);
                string other=Path.Combine(work,"fixture-second-data");Directory.CreateDirectory(other);Mappings(other);
                try{await Chunk(h,id,0,[7],1,503);}
                finally{Mappings(mapping);}
                await Task.Delay(1200);Assert(!File.Exists(Path.Combine(other,"relocated.bin")));
            });
            await Test("empty_chinese_nested_integrity",async()=>{
                await Transfer(h,"空数据.bin",[]);
                string q=Request();
                await Send(h,HttpMethod.Post,"mkdir",201,new{mappingId="m1",parentPath="",name="测试资料",requestId=q,onConflict="reuse"});
                await Send(h,HttpMethod.Post,"mkdir",200,new{mappingId="m1",parentPath="",name="测试资料",requestId=q,onConflict="reuse"});
                await Send(h,HttpMethod.Post,"mkdir",201,new{mappingId="m1",parentPath="测试资料",name="空目录",requestId=Request(),onConflict="fail"});
                Assert(Directory.Exists(Path.Combine(mapping,"测试资料","空目录")));
                await Transfer(h,"一.bin",[1,2,3],"测试资料");
                await Transfer(h,"二.bin",[4,5,6],"测试资料");
            });
            await Test("concurrent_no_overwrite",async()=>{
                var p=await Task.WhenAll(Transfer(h,"冲突.dat",[1]),Transfer(peer,"冲突.dat",[2]));
                Assert(p.Distinct().Count()==2&&p.All(n=>n is "冲突.dat" or "冲突 (1).dat"));
            });
            await Test("request_id_offset_chunk_limits",async()=>{
                string rev=await Rev(h),req=Request();
                var init=Init("contract.bin",3,rev,req);
                var id=(await Send(h,HttpMethod.Post,"uploads",201,init)).GetProperty("id").GetString()!;
                Assert((await Send(h,HttpMethod.Post,"uploads",200,init)).GetProperty("id").GetString()==id);
                await Send(h,HttpMethod.Post,"uploads",409,Init("other.bin",3,rev,req));
                var e=await Chunk(h,id,1,[0],1,409);
                Assert(e.GetProperty("code").GetString()=="offset_mismatch"&&e.GetProperty("nextOffset").GetString()=="0");
                await Chunk(h,id,0,new byte[Block+1],Block+1,413);
                await Chunk(h,id,0,[1,2,3],3);
                await Chunk(h,id,0,[1],1,409);
                var hash=Convert.ToHexStringLower(SHA256.HashData(new byte[]{1,2,3}));
                await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",422,Commit(3,new string('0',64)));
                var done=Commit(3,hash);
                await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",201,done);
                await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",200,done);
                await Send(h,HttpMethod.Delete,"uploads/"+id,409);
            });
            await Test("ordinary_invalid_filename",async()=>{
                await Send(h,HttpMethod.Post,"uploads",400,Init("",0,await Rev(h),Request()));
            });
            await Test("cancel_and_idle_reclaim",async()=>{
                string id=await Create(h,"cancel.bin",4);
                await Chunk(h,id,0,[1,2],2);
                await Send(h,HttpMethod.Delete,"uploads/"+id,204);
                await Send(h,HttpMethod.Delete,"uploads/"+id,204);
                Assert(!File.Exists(Path.Combine(mapping,"cancel.bin")));
                string idle=await Create(h,"idle.bin",4);
                await Task.Delay(9300);
                await Chunk(h,idle,0,[1],1,410);
                Assert(!Directory.EnumerateFiles(mapping,".moonlight-upload.*.part").Any());
            });
            await Test("ordinary_inflight_transfer_abort",async()=>{
                string id=await Create(h,"interrupted.bin",131072);
                using var payload=new CancelledUserUpload();
                using var request=new HttpRequestMessage(HttpMethod.Put,"uploads/"+id+"/chunks?offset=0"){Content=payload};
                using var token=new CancellationTokenSource(TimeSpan.FromSeconds(5));
                using var side=host.Client(a);
                var sending=side.SendAsync(request,token.Token);
                await payload.Sent.Task.WaitAsync(TimeSpan.FromSeconds(4));
                await Task.Delay(150);
                token.Cancel();
                try{using var unexpected=await sending;throw new InvalidOperationException("request_did_not_interrupt");}
                catch(Exception e) when(e is OperationCanceledException or HttpRequestException){}
                using var reader=host.Client(a);
                bool ended=false;
                for(int n=0;n<25;++n)
                {
                    var result=await Send(reader,HttpMethod.Get,"uploads/"+id,200);
                    if(result.GetProperty("state").GetString()=="cancelled"){ended=true;break;}
                    await Task.Delay(100);
                }
                Assert(ended&&!File.Exists(Path.Combine(mapping,"interrupted.bin"))&&!Directory.EnumerateFiles(mapping,".moonlight-upload.*.part").Any(),"interruption_not_cleaned");
            });
            await Test("explicit_no_overwrite_policy",async()=>{
                string f=Path.Combine(mapping,"keep.bin");File.WriteAllBytes(f,[13]);
                string rev=await Rev(h),rid=Request();
                var init=Init("keep.bin",1,rev,rid,mode:"fail");
                string id=(await Send(h,HttpMethod.Post,"uploads",201,init)).GetProperty("id").GetString()!;
                await Chunk(h,id,0,[11],1);
                var finish=Commit(1,Convert.ToHexStringLower(SHA256.HashData(new byte[]{11})));
                await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",409,finish);
                Assert(File.ReadAllBytes(f).SequenceEqual(new byte[]{13}));
                Assert((await Send(h,HttpMethod.Post,"uploads",200,init)).GetProperty("id").GetString()==id);
            });
            await Test("large_stream_hash_and_rss",async()=>{
                string warm=await Create(h,"warm.bin",16L*Block);
                byte[] buf=GC.AllocateArray<byte>(Block);
                for(int i=0;i<buf.Length;i++)buf[i]=(byte)((i*31+(i>>12))&255);
                using var wHash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                for(int i=0;i<16;i++){await Chunk(h,warm,(long)i*Block,buf,buf.Length);wHash.AppendData(buf);}
                await Send(h,HttpMethod.Post,"uploads/"+warm+"/commit",201,Commit(16L*Block,Convert.ToHexStringLower(wHash.GetHashAndReset())));
                host.Child.Refresh();long baseline=host.Child.WorkingSet64,peak=baseline;
                var sw=Stopwatch.StartNew();
                string id=await Create(h,"large.bin",Large);
                using var sha=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                for(long off=0;off<Large;)
                {
                    int n=(int)Math.Min(buf.Length,Large-off);
                    var ack=await Chunk(h,id,off,buf,n);
                    off+=n;sha.AppendData(buf.AsSpan(0,n));
                    Assert(ack.GetProperty("nextOffset").GetString()==size(off));
                    host.Child.Refresh();peak=Math.Max(peak,host.Child.WorkingSet64);
                }
                string hash=Convert.ToHexStringLower(sha.GetHashAndReset());
                var done=await Send(h,HttpMethod.Post,"uploads/"+id+"/commit",201,Commit(Large,hash));
                host.Child.Refresh();peak=Math.Max(peak,host.Child.WorkingSet64);
                string f=Path.Combine(mapping,done.GetProperty("finalPath").GetString()!);
                long elapsed=sw.ElapsedMilliseconds;
                bool match=new FileInfo(f).Length==Large&&FileSha(f)==hash&&done.GetProperty("sha256").GetString()==hash;
                Console.WriteLine($"MEASURE bytes={Large} maxChunkBytes={Block} maxInFlight=1 elapsedMs={elapsed} baselineRss={baseline} peakRss={peak} rssDelta={peak-baseline} shaMatch={match}");
                Assert(match&&peak-baseline<128L*Block,"large_integrity_or_rss");
                File.Delete(f);
            });
            await Test("restart_cleans_owned_parts_only",async()=>{
                string sentinel=Path.Combine(mapping,".moonlight-upload."+Guid.NewGuid().ToString("N")+".part");
                byte[] expected=[21,22,23];File.WriteAllBytes(sentinel,expected);
                string keep=Path.Combine(mapping,"空数据.bin");
                string id=await Create(h,"restart.bin",9);
                await Chunk(h,id,0,[1,2,3],3);
                host.Dispose();host=await Fixture.Start();
                using var n=host.Client(a);
                var status=await Send(n,HttpMethod.Get,"uploads/"+id,200);
                Assert(status.GetProperty("state").GetString()=="expired");
                Assert(File.ReadAllBytes(sentinel).SequenceEqual(expected)&&File.Exists(keep));
                Assert(Directory.EnumerateFiles(mapping,".moonlight-upload.*.part").Count()==1);
            });
            string outside=Path.Combine(work,"outside-sentinel");
            Directory.CreateDirectory(outside);
            string sentinelPath=Path.Combine(outside,"sentinel.txt");
            byte[] sentinelBytes=Encoding.UTF8.GetBytes("RC5A-SENTINEL-UNMODIFIED-0123456789\n");
            File.WriteAllBytes(sentinelPath,sentinelBytes);
            string sentinelSha=Convert.ToHexStringLower(SHA256.HashData(sentinelBytes));
            await Test("adversarial_path_traversal_and_invalid_names",async()=>{
                using var sec=host.Client(a);
                string rev=await Rev(sec);
                var cases=new (string Label,string Parent,string Name)[]{
                    ("traversal_name_dotdot_file","","../escape.txt"),
                    ("traversal_parent_dotdot_file","../escape.txt","ok.txt"),
                    ("traversal_parent_dotdot","..","ok.txt"),
                    ("traversal_parent_nested_dotdot","a/../b","ok.txt"),
                    ("abs_win_ini_name","","C:/Windows/win.ini"),
                    ("abs_win_ini_parent","C:/Windows/win.ini","ok.txt"),
                    ("abs_drive_name","","Z:/sandbox/escape.txt"),
                    ("abs_drive_parent","Z:/sandbox/escape.txt","ok.txt"),
                    ("unc_name","","//server/share/a.txt"),
                    ("unc_parent","//server/share/a.txt","ok.txt"),
                    ("backslash_name","",@"a\b.txt"),
                    ("backslash_parent",@"a\b.txt","ok.txt"),
                    ("ads_file_name","","evil.txt:stream"),
                    ("ads_file_parent","evil.txt:stream","ok.txt"),
                    ("ads_dir_name","","dir:ads"),
                    ("ads_dir_parent","dir:ads","ok.txt"),
                    ("dev_CON_name","","CON"),
                    ("dev_CON_parent","CON","ok.txt"),
                    ("dev_PRN_name","","PRN.txt"),
                    ("dev_PRN_parent","PRN.txt","ok.txt"),
                    ("dev_NUL_name","","NUL.log"),
                    ("dev_NUL_parent","NUL.log","ok.txt"),
                    ("dev_COM1_name","","COM1"),
                    ("dev_COM1_parent","COM1","ok.txt"),
                    ("dev_LPT9_name","","LPT9.dat"),
                    ("dev_LPT9_parent","LPT9.dat","ok.txt"),
                    ("trailing_space_name","","bad. "),
                    ("trailing_space_parent","bad. ","ok.txt"),
                    ("trailing_dot_name","","bad."),
                    ("trailing_dot_parent","bad.","ok.txt"),
                    ("reserved_part_name","",".moonlight-upload.fake.part"),
                    ("reserved_part_parent",".moonlight-upload.fake.part","ok.txt"),
                };
                var uploadStatuses=new SortedSet<int>();
                var mkdirStatuses=new SortedSet<int>();
                foreach(var c in cases)
                {
                    var u=await SendRaw(sec,HttpMethod.Post,"uploads",Init(c.Name,1,rev,Request(),c.Parent));
                    Assert(u.Status is 400 or 403,$"upload_{c.Label}_status_{u.Status}");
                    AssertNoHostLeak(u.Body,outside);
                    uploadStatuses.Add(u.Status);
                    var m=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath=c.Parent,name=c.Name,requestId=Request(),onConflict="fail"});
                    Assert(m.Status is 400 or 403,$"mkdir_{c.Label}_status_{m.Status}");
                    AssertNoHostLeak(m.Body,outside);
                    mkdirStatuses.Add(m.Status);
                }
                AssertSentinelIntact(outside,sentinelPath,sentinelBytes,sentinelSha);
                Console.WriteLine($"SEC_PATH cases={cases.Length} requests={cases.Length*2} uploadStatuses={string.Join(",",uploadStatuses)} mkdirStatuses={string.Join(",",mkdirStatuses)} hostLeak=false sentinelIntact=true");
            });
            await Test("adversarial_ntfs_junction_escape",async()=>{
                using var sec=host.Client(a);
                string rev=await Rev(sec);
                string juncRoot=Path.Combine(mapping,"junc_out");
                string nestedDir=Path.Combine(mapping,"nested_j");
                Directory.CreateDirectory(nestedDir);
                string juncNested=Path.Combine(nestedDir,"junc_inner");
                CreateJunction(juncRoot,outside);
                CreateJunction(juncNested,outside);
                try
                {
                    var rMkParent=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath="junc_out",name="escaped_dir",requestId=Request(),onConflict="fail"});
                    Assert(rMkParent.Status is 400 or 403,$"mkdir_parent_junc_{rMkParent.Status}");
                    AssertNoHostLeak(rMkParent.Body,outside);

                    var rMkNameFail=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath="",name="junc_out",requestId=Request(),onConflict="fail"});
                    Assert(rMkNameFail.Status is 400 or 403,$"mkdir_name_junc_fail_{rMkNameFail.Status}");
                    AssertNoHostLeak(rMkNameFail.Body,outside);

                    var rMkNameReuse=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath="",name="junc_out",requestId=Request(),onConflict="reuse"});
                    Assert(rMkNameReuse.Status is 400 or 403,$"mkdir_name_junc_reuse_{rMkNameReuse.Status}");
                    AssertNoHostLeak(rMkNameReuse.Body,outside);

                    var rMkNameRename=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath="",name="junc_out",requestId=Request(),onConflict="rename"});
                    Assert(rMkNameRename.Status is 400 or 403,$"mkdir_name_junc_rename_{rMkNameRename.Status}");
                    AssertNoHostLeak(rMkNameRename.Body,outside);

                    var rUpParent=await SendRaw(sec,HttpMethod.Post,"uploads",Init("escaped.bin",4,rev,Request(),"junc_out"));
                    Assert(rUpParent.Status is 400 or 403,$"upload_parent_junc_{rUpParent.Status}");
                    AssertNoHostLeak(rUpParent.Body,outside);

                    var rUpNameFail=await SendRaw(sec,HttpMethod.Post,"uploads",Init("junc_out",4,rev,Request(),"","fail"));
                    Assert(rUpNameFail.Status is 400 or 403,$"upload_name_junc_fail_{rUpNameFail.Status}");
                    AssertNoHostLeak(rUpNameFail.Body,outside);

                    var rUpNameRename=await SendRaw(sec,HttpMethod.Post,"uploads",Init("junc_out",4,rev,Request(),"","rename"));
                    Assert(rUpNameRename.Status is 400 or 403,$"upload_name_junc_rename_{rUpNameRename.Status}");
                    AssertNoHostLeak(rUpNameRename.Body,outside);

                    var rMkNested=await SendRaw(sec,HttpMethod.Post,"mkdir",new{mappingId="m1",parentPath="nested_j/junc_inner",name="escaped_nested",requestId=Request(),onConflict="fail"});
                    Assert(rMkNested.Status is 400 or 403,$"mkdir_nested_junc_{rMkNested.Status}");
                    AssertNoHostLeak(rMkNested.Body,outside);

                    var rUpNested=await SendRaw(sec,HttpMethod.Post,"uploads",Init("escaped_nested.bin",4,rev,Request(),"nested_j/junc_inner"));
                    Assert(rUpNested.Status is 400 or 403,$"upload_nested_junc_{rUpNested.Status}");
                    AssertNoHostLeak(rUpNested.Body,outside);

                    AssertSentinelIntact(outside,sentinelPath,sentinelBytes,sentinelSha);
                    Console.WriteLine($"SEC_JUNCTION mkdirParent={rMkParent.Status} mkdirNameFail={rMkNameFail.Status} mkdirNameReuse={rMkNameReuse.Status} mkdirNameRename={rMkNameRename.Status} uploadParent={rUpParent.Status} uploadNameFail={rUpNameFail.Status} uploadNameRename={rUpNameRename.Status} nestedMkdir={rMkNested.Status} nestedUpload={rUpNested.Status} hostLeak=false sentinelIntact=true");
                }
                finally
                {
                    SafeRemoveJunction(juncNested);
                    SafeRemoveJunction(juncRoot);
                }
            });
            await Test("adversarial_parent_swap_toctou",async()=>{
                using var sec=host.Client(a);
                string liveDir=Path.Combine(mapping,"toctou_live");
                string liveMoved=Path.Combine(work,"toctou_live_moved");
                string liveTargetJunc=Path.Combine(liveDir,"swap_file.bin");
                string swapDir=Path.Combine(mapping,"toctou_swap");
                string swapMoved=Path.Combine(work,"toctou_swap_moved");
                Directory.CreateDirectory(liveDir);
                Directory.CreateDirectory(swapDir);
                try
                {
                    // Phase A: active upload pins parent handle without FILE_SHARE_DELETE, blocking live Directory.Move
                    string liveId=await Create(sec,"live.bin",16,"toctou_live");
                    await Chunk(sec,liveId,0,[1,2,3,4,5,6,7,8],8);
                    bool moveBlocked=false;
                    try{Directory.Move(liveDir,liveMoved);}
                    catch(IOException){moveBlocked=true;}
                    Assert(moveBlocked,"active_parent_move_not_blocked");
                    await Send(sec,HttpMethod.Delete,"uploads/"+liveId,204);

                    // Phase B: target filename replaced with junction to outside during active upload -> commit must reject
                    string targetId=await Create(sec,"swap_file.bin",16,"toctou_live");
                    byte[] part1=[10,11,12,13,14,15,16,17], part2=[18,19,20,21,22,23,24,25];
                    await Chunk(sec,targetId,0,part1,part1.Length);
                    CreateJunction(liveTargetJunc,outside);
                    await Chunk(sec,targetId,8,part2,part2.Length);
                    byte[] full=[..part1,..part2];
                    var commitSwapTarget=await SendRaw(sec,HttpMethod.Post,"uploads/"+targetId+"/commit",
                        Commit(full.Length,Convert.ToHexStringLower(SHA256.HashData(full))));
                    Assert(commitSwapTarget.Status is <200 or >=300 && commitSwapTarget.Status==403,$"commit_target_junc_{commitSwapTarget.Status}");
                    AssertNoHostLeak(commitSwapTarget.Body,outside);
                    Assert(!Directory.EnumerateFiles(liveDir,".moonlight-upload.*.part").Any(),"target_junc_part_not_cleaned");
                    AssertSentinelIntact(outside,sentinelPath,sentinelBytes,sentinelSha);

                    // Phase C: parent directory moved and replaced with junction to outside after partial chunk upload
                    string swapId=await Create(sec,"after_swap.bin",16,"toctou_swap");
                    await Chunk(sec,swapId,0,part1,part1.Length);
                    host.Dispose();
                    Directory.Move(swapDir,swapMoved);
                    CreateJunction(swapDir,outside);
                    host=await Fixture.Start();
                    using var sec2=host.Client(a);
                    using var c2=new ByteArrayContent(part2);
                    c2.Headers.ContentType=new("application/octet-stream");
                    c2.Headers.ContentLength=part2.Length;
                    var chunkAfterSwap=await SendRaw(sec2,HttpMethod.Put,"uploads/"+swapId+"/chunks?offset=8",raw:c2);
                    Assert(chunkAfterSwap.Status is <200 or >=300,$"chunk_after_parent_swap_{chunkAfterSwap.Status}");
                    AssertNoHostLeak(chunkAfterSwap.Body,outside);
                    var commitAfterSwap=await SendRaw(sec2,HttpMethod.Post,"uploads/"+swapId+"/commit",
                        Commit(full.Length,Convert.ToHexStringLower(SHA256.HashData(full))));
                    Assert(commitAfterSwap.Status is <200 or >=300,$"commit_after_parent_swap_{commitAfterSwap.Status}");
                    AssertNoHostLeak(commitAfterSwap.Body,outside);
                    var newUpAfterSwap=await SendRaw(sec2,HttpMethod.Post,"uploads",Init("new_after_swap.bin",4,await Rev(sec2),Request(),"toctou_swap"));
                    Assert(newUpAfterSwap.Status is 400 or 403,$"new_upload_after_parent_swap_{newUpAfterSwap.Status}");
                    AssertNoHostLeak(newUpAfterSwap.Body,outside);
                    AssertSentinelIntact(outside,sentinelPath,sentinelBytes,sentinelSha);
                    Console.WriteLine($"SEC_TOCTOU liveMoveBlocked={moveBlocked} commitTargetJunc={commitSwapTarget.Status} chunkAfterSwap={chunkAfterSwap.Status} commitAfterSwap={commitAfterSwap.Status} newUploadAfterSwap={newUpAfterSwap.Status} hostLeak=false sentinelIntact=true");
                }
                finally
                {
                    SafeRemoveJunction(liveTargetJunc);
                    SafeRemoveJunction(swapDir);
                }
            });
            await Test("reserve_507",async()=>{
                host.Dispose();Atomic(policy,JsonSerializer.Serialize(Config(long.MaxValue)));
                host=await Fixture.Start();
                using var n=host.Client(a);
                await Send(n,HttpMethod.Post,"uploads",507,Init("space.bin",1,await Rev(n),Request()));
            });
            await Test("provision_cert_rsa_currentuser_lifecycle",async()=>{
                using var rsaCert=Cert("FixtureProvisionRsa",true);
                string certPemPath=Path.Combine(work,"prov-rsa-cert.pem");
                string keyPemPath=Path.Combine(work,"prov-rsa-key.pem");
                string storePolicyPath=Path.Combine(work,"fixture-sources","companion-store-check.json");
                File.WriteAllText(certPemPath,rsaCert.ExportCertificatePem(),new UTF8Encoding(false));
                using(var rk=rsaCert.GetRSAPrivateKey()!)File.WriteAllText(keyPemPath,rk.ExportPkcs8PrivateKeyPem(),new UTF8Encoding(false));
                string certShaBefore=FileSha(certPemPath), keyShaBefore=FileSha(keyPemPath);
                string expectedTp=rsaCert.Thumbprint.ToUpperInvariant();
                async Task<(int Exit,string Out,string Err)> RunCli(params string[] cliArgs)
                {
                    var psi=new ProcessStartInfo(receiver){CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=work};
                    if(receiver.EndsWith("dotnet.exe",StringComparison.OrdinalIgnoreCase))psi.ArgumentList.Add(Loopback.Args[2]);
                    foreach(var item in cliArgs)psi.ArgumentList.Add(item);
                    using var proc=Process.Start(psi)!;
                    await proc.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(20));
                    return (proc.ExitCode,(await proc.StandardOutput.ReadToEndAsync()).Trim(),(await proc.StandardError.ReadToEndAsync()).Trim());
                }
                try
                {
                    var r1=await RunCli("--provision-cert","--cert",certPemPath,"--key",keyPemPath,"--store","CurrentUser","--grant-account",@"NT SERVICE\MoonlightUUCompanion");
                    Assert(r1.Exit==0&&r1.Err.Length==0,$"prov_rsa_1_exit_{r1.Exit}_{r1.Err}");
                    Assert(!r1.Out.Contains("BEGIN",StringComparison.OrdinalIgnoreCase),"prov_rsa_leaked_pem");
                    using(var d1=JsonDocument.Parse(r1.Out))
                    {
                        Assert(d1.RootElement.GetProperty("thumbprint").GetString()==expectedTp,"prov_rsa_tp_mismatch");
                        Assert(!d1.RootElement.GetProperty("reused").GetBoolean(),"prov_rsa_expected_new");
                        Assert(d1.RootElement.GetProperty("keyPathFound").GetBoolean(),"prov_rsa_key_path_missing");
                        Assert(d1.RootElement.GetProperty("keyAclGranted").GetBoolean(),"prov_rsa_acl_not_granted");
                    }
                    var r2=await RunCli("--provision-cert","--cert",certPemPath,"--key",keyPemPath,"--store","CurrentUser","--grant-account",@"NT SERVICE\MoonlightUUCompanion");
                    Assert(r2.Exit==0&&r2.Err.Length==0,$"prov_rsa_2_exit_{r2.Exit}_{r2.Err}");
                    using(var d2=JsonDocument.Parse(r2.Out))
                    {
                        Assert(d2.RootElement.GetProperty("thumbprint").GetString()==expectedTp,"prov_rsa_2_tp_mismatch");
                        Assert(d2.RootElement.GetProperty("reused").GetBoolean(),"prov_rsa_expected_reused");
                        Assert(d2.RootElement.GetProperty("keyPathFound").GetBoolean(),"prov_rsa_2_key_path_missing");
                        Assert(d2.RootElement.GetProperty("keyAclGranted").GetBoolean(),"prov_rsa_2_acl_not_granted");
                    }
                    Atomic(storePolicyPath,JsonSerializer.Serialize(new{listenAddress="127.0.0.1",port=48021,sunshineConfig=setup,sunshineState=state,
                        journalDirectory=journal,serverStoreLocation="CurrentUser",serverStoreThumbprint=expectedTp,
                        writableMappingIds=new[]{"m1"},clientWritableMappingIds=new Dictionary<string,string[]>{[Pin(a)]=["m1"]}}));
                    var hc=await RunCli("--health-check","--config",storePolicyPath);
                    Assert(hc.Exit==0&&hc.Err.Length==0,$"prov_rsa_store_health_{hc.Exit}_{hc.Err}");
                    var rm1=await RunCli("--remove-cert","--thumbprint",expectedTp,"--store","CurrentUser");
                    Assert(rm1.Exit==0&&rm1.Err.Length==0,$"remove_rsa_1_exit_{rm1.Exit}_{rm1.Err}");
                    using(var dr1=JsonDocument.Parse(rm1.Out)) Assert(dr1.RootElement.GetProperty("removed").GetBoolean(),"remove_rsa_expected_true");
                    var rm2=await RunCli("--remove-cert","--thumbprint",expectedTp,"--store","CurrentUser");
                    Assert(rm2.Exit==0&&rm2.Err.Length==0,$"remove_rsa_2_exit_{rm2.Exit}_{rm2.Err}");
                    using(var dr2=JsonDocument.Parse(rm2.Out)) Assert(!dr2.RootElement.GetProperty("removed").GetBoolean(),"remove_rsa_expected_false");
                    Assert(FileSha(certPemPath)==certShaBefore&&FileSha(keyPemPath)==keyShaBefore,"prov_rsa_source_pem_modified");
                    using var verifyStore=new X509Store(StoreName.My,StoreLocation.CurrentUser);
                    verifyStore.Open(OpenFlags.ReadOnly);
                    Assert(verifyStore.Certificates.Find(X509FindType.FindByThumbprint,expectedTp,false).Count==0,"prov_rsa_store_not_cleaned");
                }
                finally
                {
                    try{await RunCli("--remove-cert","--thumbprint",expectedTp,"--store","CurrentUser");}catch{}
                    try{if(File.Exists(certPemPath))File.Delete(certPemPath);}catch{}
                    try{if(File.Exists(keyPemPath))File.Delete(keyPemPath);}catch{}
                    try{if(File.Exists(storePolicyPath))File.Delete(storePolicyPath);}catch{}
                }
            });
            await Test("provision_cert_ecdsa_currentuser_lifecycle",async()=>{
                using var ecdsa=ECDsa.Create(ECCurve.NamedCurves.nistP256);
                var req=new CertificateRequest("CN=FixtureProvisionEcdsa",ecdsa,HashAlgorithmName.SHA256);
                req.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection{new("1.3.6.1.5.5.7.3.1")},true));
                using var ecCert=req.CreateSelfSigned(DateTimeOffset.UtcNow.AddMinutes(-5),DateTimeOffset.UtcNow.AddDays(1));
                string certPemPath=Path.Combine(work,"prov-ec-cert.pem");
                string keyPemPath=Path.Combine(work,"prov-ec-key.pem");
                File.WriteAllText(certPemPath,ecCert.ExportCertificatePem(),new UTF8Encoding(false));
                File.WriteAllText(keyPemPath,ecdsa.ExportPkcs8PrivateKeyPem(),new UTF8Encoding(false));
                string expectedTp=ecCert.Thumbprint.ToUpperInvariant();
                async Task<(int Exit,string Out,string Err)> RunCli(params string[] cliArgs)
                {
                    var psi=new ProcessStartInfo(receiver){CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=work};
                    if(receiver.EndsWith("dotnet.exe",StringComparison.OrdinalIgnoreCase))psi.ArgumentList.Add(Loopback.Args[2]);
                    foreach(var item in cliArgs)psi.ArgumentList.Add(item);
                    using var proc=Process.Start(psi)!;
                    await proc.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(20));
                    return (proc.ExitCode,(await proc.StandardOutput.ReadToEndAsync()).Trim(),(await proc.StandardError.ReadToEndAsync()).Trim());
                }
                try
                {
                    var r1=await RunCli("--provision-cert","--cert",certPemPath,"--key",keyPemPath,"--store","CurrentUser");
                    Assert(r1.Exit==0&&r1.Err.Length==0,$"prov_ec_1_exit_{r1.Exit}_{r1.Err}");
                    using(var d1=JsonDocument.Parse(r1.Out))
                    {
                        Assert(d1.RootElement.GetProperty("thumbprint").GetString()==expectedTp,"prov_ec_tp_mismatch");
                        Assert(!d1.RootElement.GetProperty("reused").GetBoolean(),"prov_ec_expected_new");
                        Assert(d1.RootElement.GetProperty("keyPathFound").GetBoolean(),"prov_ec_key_path_missing");
                        Assert(!d1.RootElement.GetProperty("keyAclGranted").GetBoolean(),"prov_ec_acl_unexpected");
                    }
                    var r2=await RunCli("--provision-cert","--cert",certPemPath,"--key",keyPemPath,"--store","CurrentUser","--grant-account",@"NT SERVICE\MoonlightUUCompanion");
                    Assert(r2.Exit==0&&r2.Err.Length==0,$"prov_ec_2_exit_{r2.Exit}_{r2.Err}");
                    using(var d2=JsonDocument.Parse(r2.Out))
                    {
                        Assert(d2.RootElement.GetProperty("reused").GetBoolean(),"prov_ec_expected_reused");
                        Assert(d2.RootElement.GetProperty("keyPathFound").GetBoolean(),"prov_ec_2_key_path_missing");
                        Assert(d2.RootElement.GetProperty("keyAclGranted").GetBoolean(),"prov_ec_2_acl_not_granted");
                    }
                    var rm=await RunCli("--remove-cert","--thumbprint",expectedTp,"--store","CurrentUser");
                    Assert(rm.Exit==0&&rm.Err.Length==0,$"remove_ec_exit_{rm.Exit}_{rm.Err}");
                    using(var dr=JsonDocument.Parse(rm.Out)) Assert(dr.RootElement.GetProperty("removed").GetBoolean(),"remove_ec_expected_true");
                }
                finally
                {
                    try{await RunCli("--remove-cert","--thumbprint",expectedTp,"--store","CurrentUser");}catch{}
                    try{if(File.Exists(certPemPath))File.Delete(certPemPath);}catch{}
                    try{if(File.Exists(keyPemPath))File.Delete(keyPemPath);}catch{}
                }
            });
            await Test("provision_cert_invalid_args_guard",async()=>{
                async Task<(int Exit,string Out,string Err)> RunCli(params string[] cliArgs)
                {
                    var psi=new ProcessStartInfo(receiver){CreateNoWindow=true,UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,WorkingDirectory=work};
                    if(receiver.EndsWith("dotnet.exe",StringComparison.OrdinalIgnoreCase))psi.ArgumentList.Add(Loopback.Args[2]);
                    foreach(var item in cliArgs)psi.ArgumentList.Add(item);
                    using var proc=Process.Start(psi)!;
                    await proc.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(15));
                    return (proc.ExitCode,(await proc.StandardOutput.ReadToEndAsync()).Trim(),(await proc.StandardError.ReadToEndAsync()).Trim());
                }
                var badCases=new string[][]{
                    ["--provision-cert"],
                    ["--provision-cert","--cert",Path.Combine(work,"local-cert.pem")],
                    ["--provision-cert","--cert",Path.Combine(work,"local-cert.pem"),"--key",Path.Combine(work,"local-key.pem"),"--store","InvalidStore"],
                    ["--provision-cert","--remove-cert","--thumbprint",new string('A',40)],
                    ["--provision-cert","--cert",Path.Combine(work,"local-cert.pem"),"--key",Path.Combine(work,"local-key.pem"),"--service"],
                    ["--remove-cert","--thumbprint","not-a-thumbprint","--store","CurrentUser"],
                    ["--remove-cert","--thumbprint",new string('A',40),"--store","BadStore"],
                };
                foreach(var c in badCases)
                {
                    var res=await RunCli(c);
                    Assert(res.Exit==2&&res.Out.Length==0,$"bad_args_exit_{res.Exit}");
                }
            });
            Skip("native_os_service_firewall_not_run");
            Skip("production_credentials_and_read_chain_not_run");
        }catch(Exception e){failed++;Console.WriteLine("FAIL fixture_start_or_lifecycle "+e.GetType().Name);}
        finally
        {
            host?.Dispose();
            File.Delete(Path.Combine(work,"local-key.pem"));File.Delete(Path.Combine(work,"local-cert.pem"));
            File.Delete(state);File.Delete(policy);
        }
        Console.WriteLine($"TOTAL Passed={passed} Failed={failed} Skipped={skipped}");
        return failed==0?0:1;
    }
}
