using System;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Windows.Forms;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Diagnostics;
using System.Threading.Tasks;
using System.Linq;
using System.Runtime.InteropServices;

[assembly: AssemblyTitle("Time Crisis 4 Setup")]
[assembly: AssemblyProduct("Time Crisis 4 • Windows")]
[assembly: AssemblyVersion(Updates.Build + ".0")]

sealed class Setup:Form {
 [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
 static Color navy=Color.FromArgb(7,18,35), cyan=Color.FromArgb(72,217,255), muted=Color.FromArgb(160,188,212),
       field=Color.FromArgb(17,38,61), accent=Color.FromArgb(255,66,85), blue=Color.FromArgb(0,104,168);
 Image badge;
 TextBox source,destination;
 Button install,selectBios,logButton;
 Label status;
 CheckBox shortcut;
 Panel track,bar;
 string bios="",log="",game="";
 bool busy;
 float zoom;
 int S(int x){return (int)Math.Round(x*zoom);}
 Rectangle Box(int x,int y,int w,int h){return new Rectangle(S(x),S(y),S(w),S(h));}
 Font Face(float size,bool bold=false){return new Font("Segoe UI",size*zoom,bold?FontStyle.Bold:FontStyle.Regular,GraphicsUnit.Pixel);}
 Label Caption(string text,int x,int y,int w,int h,int size,Color color,bool bold=false){
  var l=new Label{Text=text,UseMnemonic=false,Bounds=Box(x,y,w,h),ForeColor=color,Font=Face(size,bold),BackColor=Color.Transparent,TextAlign=ContentAlignment.MiddleLeft};
  Controls.Add(l);return l;
 }
 Button ActionButton(string text,int x,int y,int w,int h,Color bg,EventHandler click){
  var b=new Button{Text=text,FlatStyle=FlatStyle.Flat,Bounds=Box(x,y,w,h),ForeColor=Color.White,Font=Face(14,true),BackColor=bg,Cursor=Cursors.Hand};
  b.FlatAppearance.BorderSize=0;b.FlatAppearance.MouseOverBackColor=Color.FromArgb(17,117,174);
  b.Click+=click;Controls.Add(b);return b;
 }
 TextBox PathBox(int y,string label){
  var p=new Panel{Bounds=Box(34,y,422,42),BackColor=field};
  var t=new TextBox{BorderStyle=BorderStyle.None,Font=Face(15),ForeColor=Color.White,BackColor=field,Bounds=Box(12,10,398,24),AccessibleName=label};
  p.Controls.Add(t);Controls.Add(p);
  ActionButton("Browse…",466,y,108,42,Color.FromArgb(28,66,101),delegate{
   using(var d=new FolderBrowserDialog{Description=label,ShowNewFolderButton=t!=source,SelectedPath=Directory.Exists(t.Text)?t.Text:""}){
    if(d.ShowDialog(this)==DialogResult.OK)t.Text=d.SelectedPath;
   }
  });
  return t;
 }
 protected override void OnPaint(PaintEventArgs e){
  base.OnPaint(e);
  var g=e.Graphics;g.ScaleTransform(zoom,zoom);g.SmoothingMode=SmoothingMode.AntiAlias;
  using(var b=new LinearGradientBrush(new Point(0,0),new Point(610,80),Color.FromArgb(11,42,76),navy))g.FillRectangle(b,0,0,610,108);
  using(var c=new SolidBrush(cyan))g.FillRectangle(c,0,0,610,3);
  var state=g.Save();g.SetClip(new Rectangle(0,0,610,108));
  using(var p=new Pen(Color.FromArgb(20,66,103),1))for(int j=0;j<4;j++)g.DrawArc(p,449-j*10,-72-j*10,240+j*20,240+j*20,108,155);
  g.Restore(state);g.DrawImage(badge,new Rectangle(32,23,66,66));
  using(var f=new Font("Arial",30,FontStyle.Bold|FontStyle.Italic,GraphicsUnit.Pixel))g.DrawString("TIME CRISIS 4",f,Brushes.White,110,24);
  using(var f=new Font("Segoe UI",12,FontStyle.Bold,GraphicsUnit.Pixel))using(var b=new SolidBrush(cyan))g.DrawString("W I N D O W S     /     S E T U P",f,b,114,64);
  for(int j=0;j<3;j++)using(var p=new Pen(j==0?accent:cyan,5))g.DrawLine(p,539+11*j,68,547+11*j,43);
  using(var p=new Pen(Color.FromArgb(37,67,96)))g.DrawLine(p,34,398,574,398);
 }
 Setup(){
  using(var g=CreateGraphics())zoom=Math.Min(g.DpiX/96f,Math.Min((Screen.PrimaryScreen.WorkingArea.Height-60)/535f,(Screen.PrimaryScreen.WorkingArea.Width-30)/610f));
  AutoScaleMode=AutoScaleMode.None;DoubleBuffered=true;StartPosition=FormStartPosition.CenterScreen;
  FormBorderStyle=FormBorderStyle.FixedSingle;MaximizeBox=false;BackColor=navy;ForeColor=Color.White;
  ClientSize=new Size(S(608),S(530));Text="Time Crisis 4  ·  Setup (64-bit)   /   v"+Updates.Build;
  using(var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("emblem")){
   Icon=new Icon(stream,32,32);
   // The final ICO frame is the 256 px PNG. Decode it directly for high DPI.
   stream.Position=0;
   using(var reader=new BinaryReader(stream)){
    stream.Position=4;
    int count=reader.ReadUInt16();
    stream.Position=6+16*(count-1)+8;
    int size=reader.ReadInt32();stream.Position=reader.ReadUInt32();
    using(var png=new MemoryStream(reader.ReadBytes(size)))using(var image=Image.FromStream(png))badge=new Bitmap(image);
   }
  }
  Caption("Arcade dump",32,127,320,26,17,Color.White,true);
  Caption("Choose the folder with your TSF1-HA .chd and A49 card (.ps2 or .ic002).",32,154,550,22,14,muted);
  source=PathBox(185,"Choose your arcade dump folder");
  selectBios=ActionButton("Choose BIOS…",34,234,140,31,navy,delegate{
   using(var d=new OpenFileDialog{Title="Choose System 256 BIOS",Filter="System 256 BIOS|*.8g;*.zip|All files|*.*"}){
    if(d.ShowDialog(this)==DialogResult.OK){bios=d.FileName;selectBios.Text="Change BIOS…";status.Text="BIOS selected   /   "+Path.GetFileName(bios);}
   }
  });
  selectBios.ForeColor=cyan;selectBios.FlatAppearance.MouseOverBackColor=field;
  Caption("Or place r27v1602f.8g or sys256.zip in the dump folder.",182,234,395,31,13,muted);
  Caption("Install location",32,275,420,26,17,Color.White,true);
  destination=PathBox(309,"Choose an empty installation folder");
  destination.Text=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Games","Time Crisis 4");
  shortcut=new CheckBox{Bounds=Box(34,357,450,31),Text="  Create a desktop shortcut",Checked=true,Font=Face(14),ForeColor=Color.White};
  Controls.Add(shortcut);
  status=Caption("Setup builds the game locally. Allow 5 GB of free space.",32,401,550,44,14,muted);
  track=new Panel{Bounds=Box(34,448,540,3),BackColor=field};
  bar=new Panel{BackColor=cyan,Bounds=Box(0,0,0,3)};track.Controls.Add(bar);Controls.Add(track);
  logButton=ActionButton("Open log",34,464,108,44,field,delegate{Process.Start("notepad.exe","\""+log+"\"");});
  logButton.Visible=false;
  install=ActionButton("Install",390,464,184,44,blue,Start);
  updates=ActionButton("",150,464,230,44,field,UpdateClick);
  updates.Font=Face(13,true);
  RefreshUpdate();
  Shown+=delegate{CheckUpdate(false);};
  AcceptButton=install;
  FormClosing+=delegate(object s,FormClosingEventArgs e){if(busy && e.CloseReason==CloseReason.UserClosing)e.Cancel=true;};
 }
  Button updates;
 Updates.Offer latest;
 bool checking;
 void RefreshUpdate(){
  updates.Enabled=!busy && !checking;
  updates.Text=checking?"Checking…":latest==null?"v"+Updates.Build+"   /   Check for updates":"Download v"+latest.Version;
  updates.ForeColor=latest==null?cyan:Color.White;
  updates.BackColor=latest==null?field:blue;
 }
 async void CheckUpdate(bool manual){
  if(busy||checking)return;
  checking=true;
  RefreshUpdate();
  string message="This setup is up to date.";
  try{latest=await Task.Run(()=>Updates.Check(Updates.SetupName));}
  catch(FileNotFoundException ex){message=ex.Message;}
  catch(Exception){message="Could not check for updates. You can still install this version.";}
  checking=false;
  if(IsDisposed||Disposing)return;
  RefreshUpdate();
  if(manual && !busy && latest==null)MessageBox.Show(this,message,"Time Crisis 4");
 }
 async void UpdateClick(object sender,EventArgs e){
  if(busy||checking)return;
  if(latest==null){CheckUpdate(true);return;}
  var offer=latest;
  string dest;
  using(var save=new SaveFileDialog {
   Title="Save the new setup, then run it to install version "+offer.Version,
   FileName="Time-Crisis-4-Windows-Setup-v"+offer.Version+".exe",
   Filter="Windows setup (*.exe)|*.exe",OverwritePrompt=false
  }){
   if(save.ShowDialog(this)!=DialogResult.OK)return;
   dest=save.FileName;
  }
  if(File.Exists(dest)||!dest.EndsWith(".exe",StringComparison.OrdinalIgnoreCase)){
   MessageBox.Show(this,"Choose a new .exe file name.","Time Crisis 4");return;
  }
  busy=true;
  foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=false;
  status.ForeColor=muted;
  updates.Text="Downloading…";
  try{
   await Task.Run(delegate{
    string temp=dest+"."+Guid.NewGuid().ToString("N")+".part";
    bool owned=false;
    try{
     using(var f=new FileStream(temp,FileMode.CreateNew,FileAccess.ReadWrite,FileShare.None)){
      owned=true;
      Updates.Download(offer,f,n=>Progress(n,"Downloading setup for v"+offer.Version+"   /   "+n+"%"));
     }
     File.Move(temp,dest);
     owned=false;
    }finally{if(owned)File.Delete(temp);}
   });
   status.Text="Download verified. Run the new setup to install v"+offer.Version+".";
   status.ForeColor=cyan;
   MessageBox.Show(this,"Download verified. Close this window and run the new setup.\n\n"+dest,"Time Crisis 4");
  }catch(Exception){
   bar.Width=0;
   status.Text="Download or verification failed. Check your connection and save location.";
  }finally{
   busy=false;
   foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=true;
   RefreshUpdate();
  }
 }
 static string Quoted(string path){
  if(path.Contains("\""))throw new ArgumentException("Check the selected path.");
  return "\""+path+ (path.EndsWith("\\")?"\\":"")+"\"";
 }
 static void Unpack(string stage,Action<int,string> report){
  string prefix=Path.GetFullPath(stage)+Path.DirectorySeparatorChar;
  using(var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"))
  using(var zip=new ZipArchive(stream,ZipArchiveMode.Read)){
   int i=0;
   foreach(var item in zip.Entries){
    string full=Path.GetFullPath(Path.Combine(stage,item.FullName));
    if(!full.StartsWith(prefix,StringComparison.OrdinalIgnoreCase)||item.FullName.Contains(":"))throw new InvalidDataException("Invalid package path.");
    Directory.CreateDirectory(Path.GetDirectoryName(full));
    using(var input=item.Open())using(var output=new FileStream(full,FileMode.CreateNew,FileAccess.Write,FileShare.None))input.CopyTo(output);
    if((++i%400)==0)report(2+10*i/zip.Entries.Count,"Preparing local tools");
   }
  }
 }
 static void Build(string dir,string input,string dest,string firmware,string logFile,Action<int,string> report){
  string app=Path.Combine(dir,"app");
  string build=Path.Combine(dir,"build");
  report(2,"Preparing local tools");
  Unpack(dir,report);
  var psi=new ProcessStartInfo(Path.Combine(app,@"python\python.exe"),"-E -s -B prepare.py "+Quoted(input)+(firmware.Length>0?" "+Quoted(firmware):""));
  psi.UseShellExecute=false;psi.WorkingDirectory=build;psi.CreateNoWindow=true;
  psi.RedirectStandardOutput=true;psi.RedirectStandardError=true;
  psi.StandardOutputEncoding=System.Text.Encoding.UTF8;psi.StandardErrorEncoding=System.Text.Encoding.UTF8;
  using(var p=Process.Start(psi))using(var w=new StreamWriter(logFile,true)){
   w.AutoFlush=true;
   var errors=p.StandardError.ReadToEndAsync();
   string line,reason=null;
   while((line=p.StandardOutput.ReadLine())!=null){
    w.WriteLine(line);int split=line.IndexOf('|');int value;
    if(line.StartsWith("ERROR|"))reason=line.Substring(6);
    else if(split>0&&int.TryParse(line.Substring(0,split),out value))report(value,line.Substring(split+1));
   }
   p.WaitForExit();w.WriteLine(errors.Result);
   if(p.ExitCode!=0)throw new IOException(reason??"Setup could not finish. Open the log for details.");
  }
  report(98,"Finishing installation");
  if(Directory.Exists(dest)) Directory.Delete(dest,false);
  Directory.Move(app,dest);
 }
 static void Install(string input,string dest,string firmware,string logFile,Action<int,string> report){
  if(!Directory.Exists(input)||!Directory.EnumerateFiles(input).Any(p=>{
    string name=Path.GetFileName(p).ToLowerInvariant();
    return name.EndsWith(".ps2",StringComparison.Ordinal)||name=="tsf1002-na-a.ic002"||name=="tsf1001-na-a.ic002";
  })||!Directory.EnumerateFiles(input,"*.chd").Any())
    throw new IOException("Choose a folder containing a .chd disk and an A49 .ps2 or supported .ic002 card.");
  if(firmware==""&&!new[]{input,Path.Combine(input,"bios")}.Any(f=>Directory.Exists(f)&&Directory.EnumerateFiles(f).Any(p=>new[]{"r27v1602f.8g","sys256.zip","system256.zip"}.Contains(Path.GetFileName(p).ToLowerInvariant()))))
    throw new IOException("Choose BIOS to locate r27v1602f.8g or sys256.zip.");
  var parent=Directory.GetParent(dest);
  if(parent==null||File.Exists(dest)||(Directory.Exists(dest)&&(Directory.EnumerateFileSystemEntries(dest).Any()||(File.GetAttributes(dest)&FileAttributes.ReparsePoint)!=0)))
    throw new IOException("Choose a new or empty installation folder to protect your files.");
  if(dest.Length>105||!Path.IsPathRooted(dest))throw new IOException("Choose a shorter installation path on a local drive.");
  if(new DriveInfo(Path.GetPathRoot(dest)).AvailableFreeSpace<5000000000L)throw new IOException("Allow 5 GB of free space on the installation drive.");
  parent.Create();
  string dir=Path.Combine(parent.FullName,".tc4-"+Guid.NewGuid().ToString("N").Substring(0,12));
  Directory.CreateDirectory(dir);
  try{Build(dir,input,dest,firmware,logFile,report);}
  finally{
   report(99,"Removing temporary build files");
   try{Directory.Delete(dir,true);}catch(Exception exc){File.AppendAllText(logFile,"Clean-up: "+exc.Message+Environment.NewLine);}
  }
 }
 static void Shortcut(string target,string folder,bool replace){
  if(string.IsNullOrEmpty(folder))throw new IOException("Shortcut folder unavailable.");
  Directory.CreateDirectory(folder);
  var link=Path.Combine(folder,"Time Crisis 4.lnk");
  if(!replace && File.Exists(link))throw new IOException("A desktop shortcut already exists.");
  var obj=Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
  var item=obj.GetType().InvokeMember("CreateShortcut",BindingFlags.InvokeMethod,null,obj,new object[]{link});
  Action<string,string> set=(name,value)=>item.GetType().InvokeMember(name,BindingFlags.SetProperty,null,item,new object[]{value});
  set("TargetPath",target);set("WorkingDirectory",Path.GetDirectoryName(target));set("IconLocation",target+",0");
  item.GetType().InvokeMember("Save",BindingFlags.InvokeMethod,null,item,null);
 }
 static string CreateShortcuts(string target,string programs,string desktop){
  bool menuFailed=false;
  try{Shortcut(target,programs,true);}catch(Exception){menuFailed=true;}
  if(desktop!=null){
   try{Shortcut(target,desktop,false);}
   catch(Exception){
    return menuFailed ? "Installed. Open the game from the installation folder." :
     "Installed. Desktop shortcut unchanged. Use the Start menu.";
   }
  }
  return menuFailed ? "Installed. Start menu shortcut unavailable. Open the installation folder." :
   "Installation complete. Find Time Crisis 4 in the Start menu.";
 }
 void Progress(int n,string msg){
  BeginInvoke(new Action(delegate{bar.Width=track.Width*n/100;status.Text=msg;}));
 }
 async void Start(object sender,EventArgs e){
  if(busy)return;
  if(game!=""){
   try{Process.Start(new ProcessStartInfo(game){WorkingDirectory=Path.GetDirectoryName(game)});Close();}
   catch(Exception ex){status.Text=ex.Message;}
   return;
  }
  try{
   busy=true;
   foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=false;
   source.ReadOnly=destination.ReadOnly=true;
   install.Text="Installing…";status.ForeColor=muted;logButton.Visible=false;
   string input=source.Text.Trim(),dest=destination.Text.Trim();
   if(input==""||dest=="")throw new IOException("Choose the dump and installation folders.");
   input=Path.GetFullPath(input);dest=Path.GetFullPath(dest).TrimEnd('\\');
   if(dest.Length<3 || dest.EndsWith(":"))throw new IOException("Choose a folder below the drive root.");
   log=Path.Combine(Path.GetTempPath(),"TC4-Setup-"+Guid.NewGuid().ToString("N").Substring(0,10)+".log");
   File.WriteAllText(log,"Time Crisis 4 Setup "+DateTime.Now+Environment.NewLine);
   await Task.Run(()=>Install(input,dest,bios,log,Progress));
   game=Path.Combine(dest,"Play Time Crisis 4.exe");
   status.Text=CreateShortcuts(game,
    Environment.GetFolderPath(Environment.SpecialFolder.Programs,Environment.SpecialFolderOption.DoNotVerify),
    shortcut.Checked ? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory) : null);
   status.ForeColor=cyan;
   bar.Width=track.Width;
  }catch(Exception ex){
   status.Text=ex.Message;status.ForeColor=Color.FromArgb(255,154,160);bar.Width=0;
   if(File.Exists(log)){File.AppendAllText(log,ex.ToString());logButton.Visible=true;}
  }finally{
   busy=false;
   if(game==""){
    foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=true;
    source.ReadOnly=destination.ReadOnly=false;
   }
   RefreshUpdate();
   install.Enabled=true;install.Text=game==""?"Install":"Launch";
  }
 }
 [STAThread] static int Main(string[] args){
  SetProcessDPIAware();Application.EnableVisualStyles();Application.SetCompatibleTextRenderingDefault(false);
  using(var form=new Setup())Application.Run(form);
  return 0;
 }
}