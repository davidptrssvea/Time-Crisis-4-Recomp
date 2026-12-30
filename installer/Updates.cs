using System;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

#if UPDATER_CLI
[assembly: System.Reflection.AssemblyProduct("Time Crisis 4 Recomp")]
[assembly: System.Reflection.AssemblyTitle("Time Crisis 4 Updates")]
[assembly: System.Reflection.AssemblyVersion(Updates.Build + ".0")]
#endif

// Compile into Setup and the small launcher companion. No GitHub token is used.
internal static class Updates {
    internal const string Build = "0.2.28";
    internal const string Repo = "davidptrssvea/Time-Crisis-4-Recomp";
    internal const string SetupName = "Time-Crisis-4-Windows-Setup.exe";
    internal const string ZipName = "Time-Crisis-4-Update.zip";
    const string Api = "https://api.github.com/repos/" + Repo + "/releases/latest";

    public sealed class Asset {
        public string name {get;set;}
        public string digest {get;set;}
        public long size {get;set;}
    }
    public sealed class Release {
        public string tag_name {get;set;}
        public bool draft {get;set;}
        public bool prerelease {get;set;}
        public Asset[] assets {get;set;}
    }
    internal sealed class Offer {
        internal string Version, Url, Hash;
        internal int Size;
    }
    internal static Offer Parse(string json, string name) {
        var release=new JavaScriptSerializer {MaxJsonLength=1048576}.Deserialize<Release>(json);
        if(release==null || release.draft || release.prerelease) throw new InvalidDataException();
        string tag=release.tag_name??"";
        if(!Regex.IsMatch(tag,@"\Av?[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}\z")) throw new InvalidDataException();
        string version=tag.TrimStart('v');
        var latest=new Version(version);
        if(latest.ToString()!=version) throw new InvalidDataException();
        if(latest<=new Version(Build)) return null;
        if(name!=SetupName && name!=ZipName) throw new ArgumentException();
        Asset file=null;
        foreach(var asset in release.assets??new Asset[0]) {
            if(asset.name!=name) continue;
            if(file!=null) throw new InvalidDataException();
            file=asset;
        }
        if(file==null || file.size<1 || file.size>(name==SetupName?512:64)*1024*1024 ||
            !Regex.IsMatch(file.digest??"", @"\Asha256:[0-9a-fA-F]{64}\z")) throw new InvalidDataException();
        return new Offer{ Version=version, Size=(int)file.size, Hash=file.digest.Substring(7),
            Url="https://github.com/"+Repo+"/releases/download/"+tag+"/"+name };
    }
    static bool Allowed(Uri uri) {
        return uri.Scheme=="https" && uri.IsDefaultPort && uri.UserInfo=="" &&
            (uri.Host=="api.github.com" || uri.Host=="github.com" ||
             uri.Host=="release-assets.githubusercontent.com" || uri.Host=="objects.githubusercontent.com");
    }
    static void Get(string url, Stream target, int limit, Action<int> progress) {
        ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
        Uri uri=new Uri(url);
        for(int hops=0;hops<5 && Allowed(uri);hops++) {
            var req=(HttpWebRequest)WebRequest.Create(uri);
            req.UserAgent="Time-Crisis-4-Windows/"+Build;
            req.AllowAutoRedirect=false;
            req.Timeout=req.ReadWriteTimeout=progress==null?6000:25000;
            using(var response=(HttpWebResponse)req.GetResponse()) {
                int status=(int)response.StatusCode;
                if(status>=300 && status<400) {
                    if(progress==null) throw new InvalidDataException();
                    uri=new Uri(uri,response.Headers["Location"]);
                    continue;
                }
                if(status!=200 || response.ContentLength>limit) throw new InvalidDataException();
                using(var input=response.GetResponseStream()) {
                    byte[] buffer=new byte[65536];
                    int count,total=0,last=-1;
                    while((count=input.Read(buffer,0,buffer.Length))>0) {
                        if(count>limit-total) throw new InvalidDataException();
                        target.Write(buffer,0,count);
                        total+=count;
                        int percent=(int)(100L*total/limit);
                        if(progress!=null && last!=percent) { last=percent; progress(percent); }
                    }
                }
                return;
            }
        }
        throw new InvalidDataException();
    }
    internal static Offer Check(string name) {
        try {
            using(var data=new MemoryStream()) {
                Get(Api,data,1048576,null);
                return Parse(Encoding.UTF8.GetString(data.ToArray()),name);
            }
        } catch(WebException ex) {
            var response=ex.Response as HttpWebResponse;
            bool absent=response!=null && response.StatusCode==HttpStatusCode.NotFound;
            if(response!=null) response.Dispose();
            if(absent) throw new FileNotFoundException("No public release is available yet.");
            throw;
        }
    }
    internal static void Verify(Stream data,Offer offer) {
        if(data.Length!=offer.Size) throw new InvalidDataException();
        data.Position=0;
        using(var sha=SHA256.Create()) {
            string hash=BitConverter.ToString(sha.ComputeHash(data)).Replace("-","");
            if(!String.Equals(hash,offer.Hash,StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException();
        }
        data.Position=0;
    }
    internal static void Download(Offer offer,Stream data,Action<int> progress) {
        Get(offer.Url,data,offer.Size,progress);
        Verify(data,offer);
    }
#if UPDATER_CLI
    static int Main(string[] args) {
        try {
            var offer=Check(ZipName);
            if(args.Length==1 && args[0]=="--check") {
                Console.WriteLine(offer==null?"current":offer.Version);
                return 0;
            }
            if(args.Length!=2 || args[0]!="--fetch" || offer==null || offer.Version!=args[1]) return 2;
            using(var data=new MemoryStream(offer.Size)) {
                Download(offer,data,delegate(int n){});
                using(var output=Console.OpenStandardOutput()) data.CopyTo(output);
            }
            return 0;
        } catch(FileNotFoundException) { return 3; }
          catch(Exception) { return 1; }
    }
#endif
}
