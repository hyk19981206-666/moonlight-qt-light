using System.Net;
using System.Security.Authentication;
using System.Security.Cryptography.X509Certificates;
using System.Text.Json;
using System.ComponentModel;
using Microsoft.AspNetCore.Server.Kestrel.Core;
using Microsoft.AspNetCore.Server.Kestrel.Https;
using Microsoft.AspNetCore.Hosting.Server;
using Microsoft.AspNetCore.Hosting.Server.Features;
using Microsoft.AspNetCore.Http.Features;
using Microsoft.AspNetCore.RateLimiting;
using System.Threading.RateLimiting;

namespace Companion;

internal static class Program
{
    private const string Api="/api/v1/companion";
    private const string Build="1.0.0";
    private static string? Arg(string[] args,string key)
    {
        int i=Array.IndexOf(args,key);
        return i<0||i==args.Length-1?null:args[i+1];
    }
    public static async Task<int> Main(string[] args)
    {
        bool provision=args.Contains("--provision-cert");
        bool remove=args.Contains("--remove-cert");
        if(provision||remove)
        {
            if(!OperatingSystem.IsWindows()){Console.Error.WriteLine("platform_unsupported");return 2;}
            if(provision&&remove){Console.Error.WriteLine("arguments_invalid");return 2;}
            if(args.Contains("--service")||args.Contains("--fixture")||args.Contains("--health-check")||args.Contains("--config"))
            {Console.Error.WriteLine("arguments_invalid");return 2;}
            return provision?CertProvision.RunProvision(args):CertProvision.RunRemove(args);
        }
        string? config=Arg(args,"--config");
        bool fixture=args.Contains("--fixture");
        if(config==null||!Path.IsPathFullyQualified(config)||!OperatingSystem.IsWindows())
        {Console.Error.WriteLine("configuration_required");return 2;}
        bool scm=args.Contains("--service");
        if(scm&&fixture){Console.Error.WriteLine("configuration_invalid");return 2;}
        if(scm) return Scm.Run(ct=>Run(config,fixture,false,ct));
        return await Run(config,fixture,args.Contains("--health-check"),CancellationToken.None);
    }
    private static async Task<int> Run(string config,bool fixture,bool health,CancellationToken ct)
    {
        try
        {
            using var policy=new Policy(config,fixture);
            var current=policy.Load();
            if(health)
            {
                Console.WriteLine(JsonSerializer.Serialize(new{version=Build,mappingCount=policy.Mappings.Count,
                    authentication="client_certificate_required",pairedClientCount=current.Clients.Count,port=policy.Port},Policy.Json));
                return 0;
            }
            await using var storage=new UploadStore(policy);
            var builder=WebApplication.CreateSlimBuilder(new WebApplicationOptions { Args=[] });
            builder.Logging.ClearProviders();
            builder.WebHost.ConfigureKestrel(o=>{
                o.AddServerHeader=false;
                o.Limits.MaxConcurrentConnections=32;
                o.Limits.MaxRequestBodySize=UploadStore.ChunkMax + 8192;
                o.Limits.MaxRequestBufferSize=128*1024;
                o.Limits.MaxRequestHeadersTotalSize=16*1024;
                o.Limits.RequestHeadersTimeout=TimeSpan.FromSeconds(10);
                o.Limits.KeepAliveTimeout=TimeSpan.FromSeconds(30);
                o.Listen(policy.Address,policy.Port,l=>{
                    l.Protocols=HttpProtocols.Http1;
                    l.UseHttps(h=>{
                        h.ServerCertificate=policy.Server;
                        h.ClientCertificateMode=ClientCertificateMode.RequireCertificate;
                        h.SslProtocols=SslProtocols.Tls12|SslProtocols.Tls13;
                        h.CheckCertificateRevocation=false; // Pin is the live pairing-list authorization, not a public-CA fallback.
                        h.ClientCertificateValidation=(c,_,_)=>{
                            try {return Policy.Current(c)&&storage.Snapshot().Paired(Policy.Fingerprint(c));}
                            catch {return false;}
                        };
                    });
                });
            });
            builder.Services.AddRateLimiter(o=>{
                o.GlobalLimiter=PartitionedRateLimiter.Create<HttpContext,string>(c=>
                    RateLimitPartition.GetTokenBucketLimiter((string?)c.Items["owner"]??"none",_=>new(){
                        TokenLimit=1024,TokensPerPeriod=1024,ReplenishmentPeriod=TimeSpan.FromSeconds(1),
                        AutoReplenishment=true,QueueLimit=0
                    }));
                o.RejectionStatusCode=429;
                o.OnRejected=async (context,cancel)=>await context.HttpContext.Response.WriteAsJsonAsync(
                    new{code="rate_limited",retryable=true},cancel);
            });
            await using var app=builder.Build();
            app.Use(async (c,next)=>{
                try
                {
                    c.Response.Headers.CacheControl="no-store";
                    if(!c.Request.IsHttps||c.Request.Protocol!="HTTP/1.1")throw new PolicyError(400,"transport_invalid");
                    if(!c.Request.Path.StartsWithSegments(Api))throw new PolicyError(404,"not_found");
                    if(c.Request.Headers.ContainsKey("Content-Encoding"))throw new PolicyError(400,"encoding_unsupported");
                    var certificate=c.Connection.ClientCertificate;
                    if(certificate==null||!Policy.Current(certificate))throw new PolicyError(403,"not_paired");
                    var snapshot=storage.Snapshot();
                    storage.OnSnapshot(snapshot);
                    string owner=Policy.Fingerprint(certificate);
                    if(!snapshot.Paired(owner))throw new PolicyError(403,"not_paired");
                    c.Items["owner"]=owner;c.Items["snapshot"]=snapshot;
                    if(!HttpMethods.IsPut(c.Request.Method))
                    {
                        var cap=c.Features.Get<IHttpMaxRequestBodySizeFeature>();
                        if(cap!=null&&!cap.IsReadOnly) cap.MaxRequestBodySize=32768;
                    }
                    await next(c);
                    if(!c.Response.HasStarted&&c.Response.StatusCode is 404 or 405)
                        await c.Response.WriteAsJsonAsync(new{code="not_found",retryable=false},c.RequestAborted);
                }
                catch(Exception ex)
                {
                    if(c.Response.HasStarted||c.RequestAborted.IsCancellationRequested){c.Abort();return;}
                    var error=ex switch {
                        PolicyError pe=>pe,
                        Microsoft.AspNetCore.Http.BadHttpRequestException b=>new PolicyError(b.StatusCode,b.StatusCode==413?"body_too_large":"invalid_request"),
                        JsonException or FormatException or ArgumentException or NullReferenceException =>new PolicyError(400,"invalid_request"),
                        Win32Exception w when (w.NativeErrorCode is 2 or 3)=>new PolicyError(404,"path_not_found"),
                        Win32Exception w when (w.NativeErrorCode is 5 or 32 or 4390 or 4394)=>new PolicyError(403,"unsafe_path"),
                        Win32Exception w when (w.NativeErrorCode is 112 or 39)=>new PolicyError(507,"insufficient_storage",true),
                        UnauthorizedAccessException=>new PolicyError(403,"permission_denied"),
                        IOException=>new PolicyError(503,"storage_unavailable",true),
                        _=>new PolicyError(503,"service_unavailable",true)
                    };
                    c.Response.StatusCode=error.Status;
                    await c.Response.WriteAsJsonAsync(new{code=error.Code,retryable=error.Retryable},c.RequestAborted);
                }
            });
            app.UseRateLimiter();
            app.MapGet(Api+"/capability",(HttpContext c)=>{
                var s=Snap(c);
                return Results.Json(new{
                    version=1,features=new[]{"capability","mkdir","chunked_upload","commit_sha256","cancel"},
                    writableMappingIds=s.WriteIds.TryGetValue(Owner(c),out var ids)?ids.Order(StringComparer.Ordinal).ToArray():[],
                    maxChunkBytes=UploadStore.ChunkMax,
                    limits=new{maxFileSizeBytes=UploadStore.Dec(UploadStore.FileMax),maxConcurrentUploadsPerClient=UploadStore.ClientMax,
                        maxConcurrentUploadsGlobal=UploadStore.GlobalMax,idleTimeoutSec=policy.Idle,sessionMaxLifetimeSec=policy.Lifetime},
                    mappingRevision=s.Revision
                });
            });
            app.MapPost(Api+"/mkdir",(Delegate)(Func<HttpContext,Task<IResult>>)(async c=>storage.Mkdir(Owner(c),Snap(c),await Body<MkdirRequest>(c))));
            app.MapPost(Api+"/uploads",(Delegate)(Func<HttpContext,Task<IResult>>)(async c=>storage.Create(Owner(c),Snap(c),await Body<UploadRequest>(c))));
            app.MapPut(Api+"/uploads/{id}/chunks",async (HttpContext c,string id)=>await storage.Chunk(Owner(c),id,c.Request,c.RequestAborted));
            app.MapGet(Api+"/uploads/{id}",(HttpContext c,string id)=>storage.Status(Owner(c),id));
            app.MapPost(Api+"/uploads/{id}/commit",async (HttpContext c,string id)=>await storage.Commit(Owner(c),id,await Body<CommitRequest>(c),c.RequestAborted));
            app.MapDelete(Api+"/uploads/{id}",async (HttpContext c,string id)=>await storage.Cancel(Owner(c),id,c.RequestAborted));
            await app.StartAsync(ct);
            string address=app.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
            Console.WriteLine("ready port="+new Uri(address).Port.ToString(System.Globalization.CultureInfo.InvariantCulture));
            await app.WaitForShutdownAsync(ct);
            return 0;
        }
        catch(Exception ex) {Console.Error.WriteLine(ex is PolicyError p?p.Code:"startup_unavailable");return 2;}
    }
    private static Snapshot Snap(HttpContext c)=>(Snapshot)c.Items["snapshot"]!;
    private static string Owner(HttpContext c)=>(string)c.Items["owner"]!;
    private static async Task<T> Body<T>(HttpContext c)
    {
        if(c.Request.ContentLength is long size && size>32768) throw new PolicyError(413,"body_too_large");
        if(!c.Request.HasJsonContentType())throw new PolicyError(400,"json_required");
        return await c.Request.ReadFromJsonAsync<T>(Policy.Json,c.RequestAborted)??throw new PolicyError(400,"invalid_request");
    }
}
