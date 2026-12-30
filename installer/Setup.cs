using System;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Windows.Forms;
using System.Drawing;
using System.Diagnostics;
using System.Threading.Tasks;
using System.Linq;
using System.Runtime.InteropServices;

[assembly: AssemblyTitle("Time Crisis 4 Setup")]
[assembly: AssemblyProduct("Time Crisis 4 Recomp")]
[assembly: AssemblyVersion(Updates.Build + ".0")]

sealed class Setup:Form {
 [DllImport("user32.dll")] static extern bool SetProcessDPIAware();

    TextBox firmware,destination;
    Button logButton;
    string log="";

    static readonly Color ink=ColorTranslator.FromHtml("#061322"), field=ColorTranslator.FromHtml("#1B3955"),
        panel=ColorTranslator.FromHtml("#102941"), accent=ColorTranslator.FromHtml("#52DAFF"),
        bright=ColorTranslator.FromHtml("#9CEBFF"), muted=ColorTranslator.FromHtml("#B6D1E8");
    TextBox source;
    Button install;
    Label status;
    CheckBox shortcut,portable;
    Panel track,bar;
    string game="";
    bool busy;
    readonly float zoom;
    int S(int x){return (int)Math.Round(x*zoom);}
    Rectangle Box(int x,int y,int w,int h){return new Rectangle(S(x),S(y),S(w),S(h));}
    Font Face(float size,bool bold=false){
        return new Font("Segoe UI",size*zoom,bold?FontStyle.Bold:FontStyle.Regular,GraphicsUnit.Pixel);
    }
    Label Caption(string text,int x,int y,int w,int h,int size,Color color,bool bold=false){
        var label=new Label{Text=text,UseMnemonic=false,Bounds=Box(x,y,w,h),ForeColor=color,
            Font=Face(size,bold),BackColor=Color.Transparent,TextAlign=ContentAlignment.MiddleLeft};
        Controls.Add(label);
        return label;
    }
    Button ActionButton(string text,int x,int y,int w,int h,Color bg,EventHandler click){
        var button=new Button{Text=text,FlatStyle=FlatStyle.Flat,Bounds=Box(x,y,w,h),
            ForeColor=bg==accent?ink:Color.White,Font=Face(15,true),BackColor=bg,Cursor=Cursors.Hand};
        button.FlatAppearance.BorderSize=0;
        button.FlatAppearance.MouseOverBackColor=ControlPaint.Light(bg,.18f);
        button.FlatAppearance.MouseDownBackColor=ControlPaint.Light(bg,.3f);
        button.Click+=click;
        Controls.Add(button);
        return button;
    }
    TextBox PathBox(int y,string label,bool file=false,bool create=false){
        var box=new Panel{Bounds=Box(34,y,490,40),BackColor=field};
        var path=new TextBox{BorderStyle=BorderStyle.None,Font=Face(15),ForeColor=Color.White,
            BackColor=field,Bounds=Box(12,9,466,25),AccessibleName=label};
        box.Controls.Add(path);
        Controls.Add(box);
        ActionButton("Browse…",534,y,112,40,field,delegate{
            if(file){
                using(var dialog=new OpenFileDialog{Title=label,Filter="System 256 BIOS|*.8g;*.zip|All files|*.*"}){
                    if(dialog.ShowDialog(this)==DialogResult.OK)path.Text=dialog.FileName;
                }
            }else{
                using(var dialog=new FolderBrowserDialog{Description=label,ShowNewFolderButton=create,
                    SelectedPath=Directory.Exists(path.Text)?path.Text:""}){
                    if(dialog.ShowDialog(this)==DialogResult.OK)path.Text=dialog.SelectedPath;
                }
            }
            CheckSelection();
        });
        foreach(Control target in new Control[]{box,path}){
            target.AllowDrop=true;
            target.DragEnter+=delegate(object sender,DragEventArgs e){
                if(!busy && game=="" && e.Data.GetDataPresent(DataFormats.FileDrop))e.Effect=DragDropEffects.Copy;
            };
            target.DragDrop+=delegate(object sender,DragEventArgs e){
                if(busy || game!="")return;
                var paths=e.Data.GetData(DataFormats.FileDrop) as string[];
                if(paths==null || paths.Length!=1){
                    Report("Drop one file or folder at a time.",true);
                    return;
                }
                string item=paths[0];
                if(!file && !create && File.Exists(item))item=Path.GetDirectoryName(item);
                if(file ? !File.Exists(item) : !Directory.Exists(item)){
                    Report(label,true);
                    return;
                }
                path.Text=item;
                CheckSelection();
            };
        }
        path.Leave+=delegate{CheckSelection();};
        path.TextChanged+=delegate{if(!busy && game==""){bar.Width=0;Report("Choose your files, then select Install to verify them.");}};
        return path;
    }
    void Report(string message,bool error=false){
        status.Text=message;
        status.ForeColor=error?Color.FromArgb(255,154,160):muted;
    }
    protected override void OnPaint(PaintEventArgs e){
        base.OnPaint(e);
        var g=e.Graphics;
        g.ScaleTransform(zoom,zoom);
        g.SmoothingMode=System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        using(var fill=new SolidBrush(panel))g.FillRectangle(fill,18,92,644,342);
        using(var line=new Pen(field))g.DrawRectangle(line,18,92,644,342);
        int x=30;
        foreach(Color color in new[]{ColorTranslator.FromHtml("#0076ED"),accent,bright}){
            using(var fill=new SolidBrush(color))g.FillPolygon(fill,new[]{
                new Point(x,30),new Point(x+10,30),new Point(x+22,47),
                new Point(x+10,64),new Point(x,64),new Point(x+12,47)});
            x+=15;
        }
    }
    Setup(){
        using(var g=CreateGraphics())zoom=Math.Min(g.DpiX/96f,Math.Min(
            (Screen.PrimaryScreen.WorkingArea.Height-56)/578f,(Screen.PrimaryScreen.WorkingArea.Width-24)/680f));
        AutoScaleMode=AutoScaleMode.None;
        DoubleBuffered=true;
        StartPosition=FormStartPosition.CenterScreen;
        FormBorderStyle=FormBorderStyle.FixedSingle;
        MaximizeBox=false;
        BackColor=ink;
        ForeColor=Color.White;
        ClientSize=new Size(S(680),S(578));
        Text="Time Crisis 4  ·  Windows Setup"+"   /   v"+Updates.Build;
        using(var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("emblem"))Icon=new Icon(stream,32,32);
        Caption("TIME CRISIS 4",96,14,380,39,27,Color.White,true);
        Caption("W I N D O W S    /    S E T U P",98,51,360,22,12,bright,true);
        Caption("Browse or drag into a field",447,31,216,32,14,muted);
        Caption("01    Game files",32,101,500,24,17,Color.White,true);
        Caption("Select the folder with tsf1-ha.chd (CHD v5) and an A49 card (.ps2 or supported .ic002).",32,127,618,21,14,muted);
        source=PathBox(154,"Choose your game folder");

        Caption("02    System 256 BIOS",32,205,600,24,17,Color.White,true);
        Caption("Leave blank to find r27v1602f.8g or sys256.zip in the game folder or its bios subfolder.",32,231,621,21,14,muted);
        firmware=PathBox(258,"Choose your System 256 BIOS file",true);
        Caption("03    Install location",32,310,600,24,17,Color.White,true);
        Caption("Choose a new or empty folder on a drive with at least 5 GB free.",32,336,615,21,14,muted);
        destination=PathBox(364,"Choose an empty installation folder",false,true);

        shortcut=new CheckBox{Bounds=Box(33,441,290,28),Text="  Create a desktop shortcut",Checked=true,
            Font=Face(14),ForeColor=Color.White};
        Controls.Add(shortcut);
        portable=new CheckBox{Bounds=Box(330,441,325,28),Text="  Portable installation (no shortcuts)",
            Font=Face(14),ForeColor=bright};
        Controls.Add(portable);
        portable.CheckedChanged+=delegate{
            shortcut.Enabled=!portable.Checked;
            string standard=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Games","Time Crisis 4");
            string local=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Time Crisis 4");
            if(destination.Text==(portable.Checked?standard:local))destination.Text=portable.Checked?local:standard;
            Report(portable.Checked?"Move the whole game folder to keep your settings and saves.":"The game will be added to the Start menu.");
        };
        status=Caption("Setup builds the game locally. Your original files stay in place.",32,469,616,40,14,muted);
        track=new Panel{Bounds=Box(34,512,612,3),BackColor=field};
        bar=new Panel{BackColor=accent,Bounds=Box(0,0,0,3)};
        track.Controls.Add(bar);
        Controls.Add(track);
        install=ActionButton("Install",462,526,184,40,accent,Start);
        destination.Text=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Games","Time Crisis 4");
        Report(Environment.GetEnvironmentVariable("SVEAKUNGEN_MANUAL_UPDATES")=="1"
            ? "Local build. Updates are checked manually. Your original files stay in place."
            : "Local build. Setup and launcher check GitHub for updates. No game files are sent.");
        logButton=ActionButton("Open log",34,526,108,40,field,delegate{Process.Start("notepad.exe","\""+log+"\"");});
        logButton.Visible=false;
        updates=ActionButton("",150,526,290,40,field,UpdateClick);
        updates.Font=Face(13,true);
        RefreshUpdate();
        if(Environment.GetEnvironmentVariable("SVEAKUNGEN_MANUAL_UPDATES")!="1")
            Shown+=delegate{CheckUpdate(false);};
        AcceptButton=install;
        FormClosing+=delegate(object s,FormClosingEventArgs e){if(busy && e.CloseReason==CloseReason.UserClosing)e.Cancel=true;};
    }

    void CheckSelection(){
        if(busy || game!="" || source.Text.Trim()=="")return;
        try{
            CheckFiles(source.Text.Trim(),firmware.Text.Trim());
            Report("Disk, card and BIOS located. Install will verify their contents.");
        }catch(Exception ex){Report(ex.Message,true);}
    }
  Button updates;
 Updates.Offer latest;
 bool checking;
 void RefreshUpdate(){
  updates.Enabled=!busy && !checking;
  updates.Text=checking?"Checking…":latest==null?"v"+Updates.Build+"   /   Check for updates":"Download v"+latest.Version;
  updates.ForeColor=latest==null?bright:ink;
  updates.BackColor=latest==null?field:accent;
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
   status.ForeColor=bright;
   MessageBox.Show(this,"Download verified. Close this window and run the new setup.\n\n"+dest,"Time Crisis 4");
  }catch(Exception){
   bar.Width=0;
   status.Text="Download or verification failed. Check your connection and save location.";
  }finally{
   busy=false;
   foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=true;
   shortcut.Enabled=!portable.Checked;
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
 static void CheckFiles(string input,string firmware){
  if(firmware!=""&&!File.Exists(firmware))throw new IOException("Choose a BIOS file or clear the field for automatic detection.");
  if(!Directory.Exists(input))throw new IOException("Choose your game folder.");
  if(!Directory.EnumerateFiles(input,"*.chd").Any())throw new IOException("Missing TSF1-HA disk (.chd). Choose the folder containing the disk and A49 card.");
  if(!Directory.EnumerateFiles(input).Any(p=>{
    string name=Path.GetFileName(p).ToLowerInvariant();
    return name.EndsWith(".ps2",StringComparison.Ordinal)||name=="tsf1002-na-a.ic002"||name=="tsf1001-na-a.ic002";
  }))
    throw new IOException("Missing A49 card. Place the .ps2 or supported .ic002 file beside the disk.");
  if(firmware==""&&!new[]{input,Path.Combine(input,"bios")}.Any(f=>Directory.Exists(f)&&Directory.EnumerateFiles(f).Any(p=>new[]{"r27v1602f.8g","sys256.zip","system256.zip"}.Contains(Path.GetFileName(p).ToLowerInvariant()))))
    throw new IOException("BIOS missing. Browse to r27v1602f.8g or sys256.zip in step 02.");
 }
 static void Install(string input,string dest,string firmware,string logFile,Action<int,string> report){
  CheckFiles(input,firmware);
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
   source.ReadOnly=firmware.ReadOnly=destination.ReadOnly=true;
   install.Text="Installing…";status.ForeColor=muted;logButton.Visible=false;
   string input=source.Text.Trim(),dest=destination.Text.Trim();
   if(input==""||dest=="")throw new IOException("Choose the dump and installation folders.");
   input=Path.GetFullPath(input);dest=Path.GetFullPath(dest).TrimEnd('\\');
   if(dest.Length<3 || dest.EndsWith(":"))throw new IOException("Choose a folder below the drive root.");
   log=Path.Combine(Path.GetTempPath(),"TC4-Setup-"+Guid.NewGuid().ToString("N").Substring(0,10)+".log");
   File.WriteAllText(log,"Time Crisis 4 Setup "+DateTime.Now+Environment.NewLine);
   string bios=firmware.Text.Trim();
   await Task.Run(()=>Install(input,dest,bios,log,Progress));
   game=Path.Combine(dest,"Play Time Crisis 4.exe");
   status.Text=portable.Checked ? "Portable installation complete. Open the game from this folder." : CreateShortcuts(game,
    Environment.GetFolderPath(Environment.SpecialFolder.Programs,Environment.SpecialFolderOption.DoNotVerify),
    shortcut.Checked ? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory) : null);
   status.ForeColor=bright;
   bar.Width=track.Width;
  }catch(Exception ex){
   status.Text=ex.Message;status.ForeColor=Color.FromArgb(255,154,160);bar.Width=0;
   if(File.Exists(log)){File.AppendAllText(log,ex.ToString());logButton.Visible=true;}
  }finally{
   busy=false;
   if(game==""){
    foreach(Control c in Controls)if(c is Button||c is CheckBox)c.Enabled=true;
    shortcut.Enabled=!portable.Checked;
    source.ReadOnly=firmware.ReadOnly=destination.ReadOnly=false;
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
