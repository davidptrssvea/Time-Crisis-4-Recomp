using System;
using System.IO;
using System.Diagnostics;
using System.Windows.Forms;
class Play {
 [STAThread] static void Main(){
  var home=AppDomain.CurrentDomain.BaseDirectory;
  try {
   var start=new ProcessStartInfo(Path.Combine(home,@"python\pythonw.exe"),@"-E -s -B system256\tc4-link\launcher.py --solo");
   start.UseShellExecute=false;
   start.WorkingDirectory=home;
   using(var child=Process.Start(start)){
    child.WaitForExit();
    if(child.ExitCode!=0) throw new Exception("The launcher closed unexpectedly. Check the installation folder.");
   }
  } catch(Exception e){MessageBox.Show(e.Message,"Time Crisis 4",MessageBoxButtons.OK,MessageBoxIcon.Error);}
 }
}