using System;
using System.IO;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
class Emblem {
 static byte[] Draw(int n){
  using(var b=new Bitmap(n,n)) using(var g=Graphics.FromImage(b)) using(var m=new MemoryStream()){
   g.SmoothingMode=SmoothingMode.AntiAlias;g.ScaleTransform(n/256f,n/256f);
   var tile=new Point[]{new Point(38,6),new Point(250,6),new Point(250,218),new Point(218,250),new Point(6,250),new Point(6,38)};
   using(var fill=new LinearGradientBrush(new Point(0,0),new Point(60,244),Color.FromArgb(21,74,128),Color.FromArgb(2,12,32)))g.FillPolygon(fill,tile);
   using(var pen=new Pen(Color.FromArgb(45,212,255),5)){
    g.DrawPolygon(pen,tile);
    if(n>=32){g.DrawArc(pen,32,32,192,192,115,148);g.DrawArc(pen,32,32,192,192,302,132);
     g.DrawLine(pen,15,128,48,128);g.DrawLine(pen,208,128,241,128);g.DrawLine(pen,128,15,128,46);g.DrawLine(pen,128,210,128,241);}
   }
   using(var red=new SolidBrush(Color.FromArgb(255,53,71)))g.FillPolygon(red,new Point[]{new Point(17,186),new Point(239,150),new Point(239,174),new Point(17,210)});
   var four=new GraphicsPath();
   four.AddPolygon(new Point[]{new Point(45,139),new Point(146,46),new Point(196,46),new Point(175,137),new Point(201,137),new Point(194,168),new Point(168,168),new Point(159,208),new Point(118,208),new Point(127,168),new Point(38,168)});
   four.AddPolygon(new Point[]{new Point(92,137),new Point(135,137),new Point(147,83)});
   using(var p=new Pen(Color.FromArgb(4,22,47),9))g.DrawPath(p,four);
   g.FillPath(Brushes.White,four);four.Dispose();
   b.Save(m,ImageFormat.Png);return m.ToArray();
  }
 }
 static void Main(){
  int[] sizes={16,20,24,32,40,48,64,96,128,256};
  using(var w=new BinaryWriter(File.Create("TC4.ico"))){
   w.Write((short)0);w.Write((short)1);w.Write((short)sizes.Length);
   int pos=6+16*sizes.Length;
   foreach(int n in sizes){var bytes=Draw(n);w.Write((byte)n);w.Write((byte)n);w.Write((short)0);w.Write((short)1);w.Write((short)32);w.Write(bytes.Length);w.Write(pos);pos+=bytes.Length;}
   foreach(int n in sizes)w.Write(Draw(n));
  }
 }
}