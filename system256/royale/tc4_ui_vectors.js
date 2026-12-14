// Authored HUD paths in the game's original atlas coordinates.
// Render once at build time. The runtime keeps the game's original UVs.
async function renderHud(id,w,h) {
const sheet=document.createElement('canvas'),s=5;
sheet.width=w*s;sheet.height=h*s;
const c=sheet.getContext('2d',{willReadFrequently:true});
c.scale(s,s); c.lineJoin="round";c.lineCap="round";
function path(p,fill,outline,sw=1) {
 const q=new Path2D(p);
 if(outline){c.strokeStyle=outline;c.lineWidth=sw;c.stroke(q)}
 if(fill){c.fillStyle=fill;c.fill(q,'evenodd')}
}
function grad(y,a,b,height,mid) {
 const g=c.createLinearGradient(0,y,0,y+height);
 g.addColorStop(0,a);if(mid)g.addColorStop(.46,mid);g.addColorStop(1,b);return g;
}
function box(x,y,w,h,color){c.fillStyle=color;c.fillRect(x,y,w,h)}
function clip(x,y,w,h,body){
 c.save();c.beginPath();c.rect(x,y,w,h);c.clip();body();c.restore();
}
// The counters and captions share a wide italic face with clipped corners.
const glyphs={
 0:'M3 0H17Q20 0 20 3V13Q20 16 17 16H3Q0 16 0 13V3Q0 0 3 0Z M5 2H13L5 12Z M15 4L7 14H15Z',
 1:'M5 3L12 0H15V16H9.4V4L5 5Z',
 2:'M0 4V3Q0 0 3 0H17Q20 0 20 3V6Q20 8.7 16 9L5 10.1V13.4H20V16H0V10Q0 7.8 3 7.4L14.8 6V2.6H5V4Z',
 3:'M0 0H17Q20 0 20 3V5.3Q20 7.1 17 7.8Q20 8.3 20 10.6V13Q20 16 17 16H0V13.5H14.6V9H4V6.5H14.6V2.5H0Z',
 4:'M0 8.8L10 0H18V9.2H20V12H18V16H12.6V12H0Z M4.8 9.2H12.6V2.6Z',
 5:'M0 0H20V2.6H5.4V6.2H17Q20 6.2 20 9.4V13Q20 16 17 16H0V13.4H14.5V8.9H0Z',
 6:'M20 0V2.6H5.3V6.5H17Q20 6.5 20 9V13Q20 16 17 16H3Q0 16 0 13V3Q0 0 3 0Z M5.3 9V13.4H14.7V9Z',
 7:'M0 0H20V2.7L10.8 16H4.4L14.5 2.6H0Z',
 8:'M3 0H17Q20 0 20 3V5Q20 7.2 17.1 7.8Q20 8.3 20 10.7V13Q20 16 17 16H3Q0 16 0 13V10.7Q0 8.3 2.9 7.8Q0 7.2 0 5V3Q0 0 3 0Z M5.4 2.5V6.5H14.6V2.5Z M5.4 9.1V13.5H14.6V9.1Z',
 9:'M0 16V13.4H14.7V9.5H3Q0 9.5 0 7V3Q0 0 3 0H17Q20 0 20 3V13Q20 16 17 16Z M5.3 2.6V7H14.7V2.6Z',
 K:'M0 0H5V6L13 0H20L10 8L20 16H13L5 10V16H0Z',
 J:'M15 0H20V12Q20 16 16 16H4Q0 16 0 12V9H5V12H15Z',
 '!':'M6 0H14L12 11H8ZM7 13H13V16H7Z',
 '?':'M1 6V3Q1 0 5 0H16Q20 0 20 4V6L12 10V11H7V8L15 5V4H6V6ZM7 13H12V16H7Z',
 '+':'M0 6H8V0H12V6H20V10H12V16H8V10H0Z',
 A:'M0 16V3Q0 0 3 0H17Q20 0 20 3V16H14.5V10H5.5V16Z M5.5 3V7H14.5V3Z',
 B:'M0 0H17Q20 0 20 3V5Q20 7 17.5 7.8Q20 8.3 20 11V13Q20 16 17 16H0Z M5.4 3V6.5H14.5V3Z M5.4 9.5V13H14.5V9.5Z',
 C:'M20 0V3.3H5.6V12.7H20V16H3Q0 16 0 13V3Q0 0 3 0Z',
 D:'M0 0H16Q20 0 20 4V12Q20 16 16 16H0Z M5.5 3V13H14.4V3Z',
 E:'M0 0H20V3H5.6V6.5H18.8V9.5H5.6V13H20V16H0Z',
 F:'M0 0H20V3H5.6V6.7H18.6V9.7H5.6V16H0Z',
 G:'M20 0V3H5.5V13H14.7V9.7H10V6.7H20V13Q20 16 17 16H3Q0 16 0 13V3Q0 0 3 0Z',
 H:'M0 0H5.5V6.5H14.5V0H20V16H14.5V9.5H5.5V16H0Z',
 I:'M0 0H20V16H0Z',
 L:'M0 0H5.5V13H20V16H0Z',
 M:'M0 16V0H5.6L10 8L14.4 0H20V16H15.2V7L11.8 13.4H8.2L4.8 7V16Z',
 N:'M0 16V0H5.7L14.9 10V0H20V16H14.4L5.1 6V16Z',
 O:'M3 0H17Q20 0 20 3V13Q20 16 17 16H3Q0 16 0 13V3Q0 0 3 0Z M5.5 3V13H14.5V3Z',
 P:'M0 16V0H17Q20 0 20 3V7Q20 10 17 10H5.4V16Z M5.4 3V7H14.5V3Z',
 R:'M0 16V0H17Q20 0 20 3V7Q20 9.6 16 9.6L20 16H13.8L10 10H5.5V16Z M5.5 3V7H14.5V3Z',
 S:'M20 0V3H5.5V6.2H17Q20 6.2 20 9V13Q20 16 17 16H0V13H14.5V9.4H3Q0 9.4 0 6.6V3Q0 0 3 0Z',
 T:'M0 0H20V3.5H12.8V16H7.2V3.5H0Z',
 U:'M0 0H5.5V13H14.5V0H20V13Q20 16 17 16H3Q0 16 0 13Z',
 V:'M0 0H5.7L10 12L14.3 0H20L14 16H6Z',
 W:'M0 0H5V10L8 4H12L15 10V0H20V13Q20 16 17 16H14L10 9L6 16H3Q0 16 0 13Z',
 Y:'M0 0H6L10 6L14 0H20L12.7 9.6V16H7.3V9.6Z',
 '-':'M0 6.5H20V9.5H0Z'
};
function type(t,x,y,width,height,ink,outline,weight=1) {
 const advance=ch=>ch===' '?8:ch==='I'?6:ch==='M'||ch==='W'?24:ch==='-'?11:20;
 const side=height*.19;
 const total=[...t].reduce((n,ch)=>n+advance(ch)+3,0)-3,unit=(width-side)/total;
 c.save();c.translate(x+side,y);c.transform(1,0,-.19,1,0,0);

 for(const ch of t){
  const n=advance(ch);
  if(ch!==' '){
   // Use a single stroke in sheet units, including for the narrow I.
   const g=new Path2D();g.addPath(new Path2D(glyphs[ch]),new DOMMatrix([unit*n/20,0,0,height/16,0,0]));
   if(outline){c.lineWidth=weight;c.strokeStyle=outline;c.stroke(g)}
   c.fillStyle=ink;c.fill(g,'evenodd');
  }
  c.translate((n+3)*unit,0)
 }
 c.restore()
}
function counter(columns,cw,ch,visibleW,visibleH,edge) {
 for(let n=0;n<10;n++){
  const x=(n%columns)*cw,y=Math.floor(n/columns)*ch;
  clip(x,y,cw,ch,()=>type(String(n),x+(cw-visibleW)/2,y+(ch-visibleH)/2,visibleW,visibleH,'white','#030508',edge));
 }
}
function label(t,x,y,width,height,edge='#355269',ink='#fff',line=2){
 c.save();c.shadowBlur=2.2*s;c.shadowColor=edge;
 type(t,x,y,width,height,ink,edge,line);c.restore();
}
function gold(t,width){
 box(0,0,width,t==='PROLOGUE'?56:48,'black');
 label(t,7,8,width-16,t==='PROLOGUE'?40:32,'#d75b00',grad(8,'#ffe289','#ffe289',32,'#fff'),2.3);
}
function outlined(t,x,y,width,height,gold=false){
 c.save();c.font='bold 80px Arial';const m=c.measureText(t);
 c.translate(x,y+height);c.scale(width/m.width,height/m.actualBoundingBoxAscent);
 c.lineWidth=gold?7:13;c.strokeStyle=gold?'#765309':'#05080b';c.strokeText(t,0,0);
 c.fillStyle=gold?grad(-80,'#fff','#afa996',80,'#fff'):'#fff';c.fillText(t,0,0);c.restore();
}
switch(id) {
case '036a61e3':
 for(const [t,x,y,ww] of [['WEAPON',2,3,78],['SELECT',2,19,73],['BEST',2,35,62],['WEAPON',2,50,106]])
   label(t,x,y,ww,10,y<30?'#36708a':'#309cee');
 type('HIT!',89,4,36,7,'cyan','black',1.2);break;
case '23f0d961':
 label('SHOOT TO SELECT',7,6,361,19,'#9b2b00','#fff',3.3);
 label('SHOOT TO SELECT',7,38,361,19,'#007588','#fff',3.3);break;
case '2d09b008':label('SELECT GAME MODE',7,6,438,20,'#101114','#fff',3);break;
case 'bedb7136':label('LINK PLAY',9,13,261,24);label('SOLO PLAY',297,9,157,14);break;
case '541d13e6':
 for(const [t,x,y,ww,hh] of [['STARTING',7,8,245,23],['LINKED PLAY',7,48,327,23],['LINK FAILED',7,88,303,23],
 ['2ND PLAYER',353,7,135,11],['CAN JOIN',369,27,103,10],['IN ANYTIME',356,46,127,10],
 ['COOPERATIVE',351,71,112,8],['PLAY IS NOT',356,85,103,8],['AVAILABLE',362,100,90,8]])
 label(t,x,y,ww,hh);break;
case '94e5283f':
 for(const [t,x,y,ww,hh] of [['NO ENTRY',8,8,242,24],['AVAILABLE',8,48,272,24],['LINK PLAY',317,7,116,10],
 ['IS CURRENTLY',296,26,158,10],['UNAVAILABLE',301,45,148,10],['-WAIT-',313,80,188,30]])label(t,x,y,ww,hh);break;
case '98522c79':
 for(let i=0;i<10;i++){
   type(String(i),48*(i%5)+2,40*Math.floor(i/5)+3,43,35,'white');
   type(String(i),24*i+1,85,21,17,'white');
 }break;
case 'a38d9e1e':
 path('M4 3H28L47 28L66 3H91L60 41L91 80H66L47 55L28 80H4L34 41Z',grad(3,'#ffb5af','#6f0000',77,'#ee0d06'),'white',3);break;
case '26b2949d':
 path('M0 22H22L32 4H46 M22 22L27 29H42 M55 4H69L78 11L67 29H52 M107 10H91L82 28L87 35H103 M114 35H122L127 26',null,'#ccd5e2',3.3);
 for(const i of [49,55,66,72])box(105,i,23,2,'#ced4df');
 {const g=c.createRadialGradient(51,85,2,51,85,45);g.addColorStop(0,'#00cbba');g.addColorStop(1,'#064be7');
 c.beginPath();c.rect(0,49,103,71);c.clip();c.shadowBlur=3*s;c.shadowColor='white';path('M15 54H78L96 84L78 114H15L31 84Z',g,'white',2)}break;
case '736f6cd7':label('RELOAD',3,2,264,32,'#bf7707','#fff',1.7);break;
case '7b481ec2':gold('PROLOGUE',504);break;
case '1f649beb':
 gold('CONTINUE?',424);type('AREA',4,51,48,9,'white','#17140a',2);
 type('STAGE-PROLOGUE',57,50,231,12,'white');type('STAGE',445,52,60,9,'white','#17140a',2);break;
case '91c02cfc':outlined('Shoot to',3,5,103,20);outlined('skip',3,36,46,19);break;
case '29fb8a9f':case '620e4b1b':
 (id==='29fb8a9f'?[['SHOOT',113],['SELECT',121]]:[['INSERT',116],['MORE',94],['COIN(S)',122],['TO',45]])
 .forEach(([t,ww],i)=>outlined(t,3,i*32+4,ww,23,true));break;
case 'f0dfaf81':case 'f552dbd0':
 label(id==='f0dfaf81'?'PROLOGUE START':'FINAL BATTLE',7,4,id==='f0dfaf81'?432:348,24,'#1c355a',grad(4,'#fff','#a6bcdc',24,'white'),2);break;
case '8b66bae1':label('FINAL BATTLE',9,9,462,31,'#fee0de',grad(9,'white','#ffc8c8',31,'white'),4);
 type('FINAL BATTLE',9,9,462,31,grad(9,'white','#ffc8c8',31,'white'),'#b60000',1.7);break;
case 'a7cbd7fe':
 for(const [t,y] of [['NOW LOADING',0],['PLEASE WAIT',64]]){
  label(t,76,y+17,350,24,'#fff',grad(y+17,'#193567','#061343',24,'#699fe1'),2);
  const g=c.createLinearGradient(36,0,466,0);g.addColorStop(0,'#fff0');g.addColorStop(.5,'#fff');g.addColorStop(1,'#fff0');box(36,y+47,430,2,g);
 }break;
case '65d08d71':
 for(let k=0;k<2;k++){
  const ink=k?'#41ff24':'#12fdfb',y=32*k;
  for(let i=0;i<10;i++)type(String(i),16*(i%8)+3,y+5+16*Math.floor(i/8),10,7,ink,'black',1.7);
  type('+',35,y+21,10,7,ink,'black',1.5);
  type(k?'+5000':'-5000',65,y+21,61,7,k?ink:'#ff2722','black',1.5);
 }break;
case 'b2dc1c4d':
 label('GAME OVER',5,4,364,31,'#15141c',grad(4,'#fff','#999ba5',31,'#fff'),2.8);
 label('CAUTION!',5,44,130,13,'#111','#fafafa',2);break;
case '69d046dc':label('GUN CALIBRATION MODE',8,8,355,15);break;
case 'f4b703bb':outlined('Apply settings to this game only',3,6,394,18);break;
case 'ff8cbe00':outlined('GUN CALIBRATION MODE',3,4,402,23);break;
case '7e50debf':case 'bf602672':case '1012bdfa':case 'ab4bcf25': {
 const yes=id==='7e50debf'||id==='bf602672', dim=id==='bf602672'||id==='1012bdfa';
 c.save();if(!yes){c.translate(240,0);c.scale(-1,1)}
 const g=c.createLinearGradient(0,120,228,4);
 g.addColorStop(0,'#96120f');g.addColorStop(.4,'#e36239');g.addColorStop(1,'#faf9a2');
 path('M0 5H192Q225 5 239 34Q219 64 239 94Q225 123 192 123H0V118H192Q216 118 231 97L228 93Q215 111 192 111H0V17H192Q215 17 228 35L231 31Q216 10 192 10H0Z',g);
 c.restore();
 type(yes?'YES':'NO',yes?54:74,47,yes?137:98,34,grad(47,'#fff','#aaa',34,'#fff'),'#715544',1.8);
 if(dim){c.globalCompositeOperation='source-atop';box(0,0,w,h,'#0308109c')}break;
}
case '91f94e68':case 'c789aced': {
 const a=id==='91f94e68';
 for(const [r,col] of [[21,'#265585'],[20,'#fff'],[18,'#104780'],[16,'#fc5c00'],[13,'#fff'],[12,'#ff7600'],[10,'#fff'],[9,'#ff8b00'],[7,'#fff'],[6,'#ffe51a'],[4,'#fff'],[3,'#ec1401'],[2,'black']]){
  c.beginPath();c.arc(a?30:23,a?76:22,r,0,Math.PI*2);c.fillStyle=col;c.fill();
 }
 const pointer=grad(0,'white','#c4ced7',50);
 if(a){
  path('M1 2L42 28H16L1 50Z M46 46L71 2L95 46L71 32Z',pointer,'white',1);
  path('M4 98L17 76H43L56 98L43 120H17Z',null,'#beddff42',1);
 }else{
  path('M1 73L21 85H9L1 96Z',pointer,'#fff',1);
  path('M42 72L55 87L45 85L50 95L26 90L44 101L28 114L47 109L43 125L53 114',null,'#fff4a8',2);
  for(const [x,y,r,d,col] of [[96,32,29,6,'#ffffff74'],[96,32,24,2,'white'],[96,32,20,2,'white'],[96,96,23,2,'white']]){
   c.beginPath();c.arc(x,y,r,0,2*Math.PI);c.strokeStyle=col;c.lineWidth=d;c.stroke();
  }
  path('M96 64V127M64 96H127',null,'white',1.5);
 }break;
}

case '592ebdfa':
 counter(5,24,16,17.4,12.6,2.1);
 path('M5 40C5 32 14 32 20 40S35 48 35 40S26 32 20 40S5 48 5 40',null,'black',5);
 path('M5 40C5 32 14 32 20 40S35 48 35 40S26 32 20 40S5 48 5 40',null,'white',2.8);
 break;
case '782c82ec': counter(5,24,24,17.5,12.9,3.8);break;
case '9a36e4d5':
 counter(3,40,32,33.8,25.6,4.6);
 c.font='italic 900 18px Arial';c.lineWidth=2;c.strokeStyle='black';c.fillStyle='white';
 for(const [text,x,y] of [['%',43,114],['m',92,114]]){c.strokeText(text,x,y);c.fillText(text,x,y)}
 path('M71 124L85 99',null,'black',8);path('M71 124L85 99',null,'white',5);break;
case '7006de3b':
 for(const [t,x,y,width] of [['HAND GUN',2,0,96],['MACHINE GUN',2,16,117],['SHOT GUN',2,32,95],['GRENADE',2,48,88],['SNIPER RIFLE',2,64,126],['MOUNTED MACHINE GUN',2,80,224],['AUTOMATIC CANNON',2,96,191],['HEAVY MACHINE GUN',2,112,198],['SCORE',129,0,63],['LIFE',129,16,41],['TIME',129,32,44]]){
  type(t,x,y+3.4,width,9.7,'#f5f6f7','#424347',1.55)
 }
 break;
case 'fca2aec0':
 for(const [t,x,width,top,bottom,mid,line] of [['ACTION',3,251,'#ffb294','#dc371a','#ff603b','#891e0f'],['-WAIT-',260,206,'#a9d8ff','#295bd5','#548ffa','#254582']]){
  c.save();c.translate(x,3.5);type(t,0,0,width,34,grad(0,top,bottom,34,mid),line,2.2);c.restore();
 } break;
case '6db958db': {
 const gold=c.createLinearGradient(0,0,103,0);
 ['#fffeca','#ffe793','#ffb433','#ff6f00','#fc3800'].forEach((v,i)=>gold.addColorStop(i/4,v));
 path('M0 3H46L62 12H101V3H103V22H0Z',gold);
 box(0,19,103,3,'#54210077');
 for(const [x,a] of [[12,1],[36,1],[64,1.18]]){
  c.save();c.translate(x,39.6);c.scale(a,a);
  path('M0 -12.7L10.9 -6.4V6.4L0 12.7L-10.9 6.4V-6.4Z',grad(-13,'#fff','#43484d',26,'#aaaeb3'),'#222831',.9);
  path('M0 -12L10.3 -6V-3L0 -9L-10.3 -3V-6Z','#ffffff59');
  path('M-8 -4L-4.1 -8L0 -3.9L4.1 -8L8 -4L4 0L8 4L4 8L0 4L-4 8L-8 4L-4 0Z',
      grad(-8,x===12?'#773635':'#f54e36',x===12?'#290505':'#7a0808',16,x===12?'#61100e':'#c01b12'),'#351219',1.25);
  c.restore();
 }
 break;
}
case '81ceb9b3': {
 const half='#00000080';
 path('M2 15L6 9H59Q68 -1 80 0H104V3H80Q68 3 61 12H8L6 15Q11 28 6 41L8 44H61Q80 62 99 44H104V47H100Q80 65 59 47H6L2 41Q8 28 2 15Z',half);
 path('M6 15H104V41H6Q11 28 6 15Z M64 12Q71 5 80 6H104V12Z M64 44H96Q80 56 64 44Z',half);
 for(const [x,y,width] of [[112,0,16],[0,64,56]]){
  box(x,y,width,3,half);box(x,y+6,width,6,half);box(x,y+15,width,26,half);box(x,y+44,width,6,half);box(x,y+53,width,3,half);
 }
 c.clearRect(0,111,56,9);
 path('M13 111Q32 129 51 111H47Q32 123 17 111Z',half);
 break;
}
case '7cd9e545': {
 const half='#00000080';
 path('M128 10H102A27 27 0 0 0 61 10H48A27 27 0 1 0 48 46H61A27 27 0 0 0 102 46H128',null,half,2.9);
 path('M128 15H99A22 22 0 0 0 64 15H45A22 22 0 1 0 45 41H64A22 22 0 0 0 99 41H128Z',half);
 break;
}
case '52220ef4': {
 function glow(p,color) {
   c.save();c.shadowBlur=4*s;c.shadowColor=color;path(p,null,color,8);c.restore();
   path(p,null,'white',5.4)
 }
 glow('M56 12H68A26 26 0 0 1 109 12H121A26 26 0 0 1 162 12H174A26 26 0 1 1 174 52H162A26 26 0 0 1 121 52H109A26 26 0 0 1 68 52H56A26 26 0 1 1 56 12Z','#f73318');
 glow('M6 96A26 26 0 1 0 58 96A26 26 0 1 0 6 96Z','#6ee9e9');
 const g=c.createLinearGradient(64,0,256,0);
 ['#6b2100','#ef2b04','#ff744e','#30b8a0','#49ffc8'].forEach((v,i)=>g.addColorStop(i/4,v));
 c.globalAlpha=.78;path('M64 96H253L256 99H64ZM64 125H256L253 128H64Z',g);c.globalAlpha=1;
 path('M256 3H240L232 15Q239 42 232 70L240 84H256V77H244L240 70Q248 42 240 15L244 10H256Z','#00000080');break;
}
case 'ec662129': {
 const fade=c.createLinearGradient(0,0,83,0);fade.addColorStop(0,'#00000000');fade.addColorStop(1,'#00000080');
 box(0,0,104,3,fade);box(0,6,104,44,fade);box(0,53,104,3,fade);
 box(112,6,16,44,'#00000080');box(112,0,16,3,'#00000080');box(112,53,16,3,'#00000080');break;
}
case '0e7d718e':
 c.fillStyle='white';c.font='bold 16px Arial';c.textAlign='center';
 for(let i=0;i<10;i++) c.fillText(i,8+16*(i%4),14.5+16*Math.floor(i/4));break;
case '7dd7fdf4':
 c.font='bold 15px Arial';c.fillStyle='white';
 for(const [label,x,y,width] of [['CREDIT(S)',2,0,93],['/',116,0,6],['FREE PLAY',2,16,102],['INSERT',2,32,65],['COIN(S)',108,32,71],['INSERT',2,48,65],['MORE COIN(S)',109,48,133],['STEP ON PEDAL TO START',1,64,254]]) {
  c.save();c.translate(x,y+14.5);c.scale(width/c.measureText(label).width,1);c.fillText(label,0,0);c.restore()
 }break;
case '3eebea1e':
case 'aa295602': {
 const active=id==='3eebea1e', cw=active?56:48,ch=active?56:32;
 // Decode the four SVG masters only when building the atlas.
 c.resetTransform();
 c.imageSmoothingEnabled=true;
 c.imageSmoothingQuality='high';
 for(let k=0;k<4;k++){
  const icon=new Image();
  icon.src='data:image/svg+xml;charset=utf-8,'+encodeURIComponent(hudIconSvg(k,active));
  await icon.decode();
  c.drawImage(icon,(k%2)*cw*s,Math.floor(k/2)*ch*s,cw*s,ch*s);
 }
 break;
}
case 'b898ad37': {
 // Colour-coded HUD pips in their original four cells.
 function metal(x,w,palette){
  const g=c.createLinearGradient(x,0,x+w,0);
  palette.forEach((v,i)=>g.addColorStop([0,.09,.26,.48,.65,.76,.9,1][i],v));return g;
 }
 for(const [x,width,y,join,index] of [[2,12,27,40,0],[16,7,25,40,1],[24,15,32,56,2],[40,24,16,31,3]]){
  const m=x+width/2,r=x+width;
  const gold=metal(x,width,['#40260b','#937138','#b4832f','#74500c','#d5aa40','#fff7cc','#bd9a45','#513207']);
  const copper=metal(x,width,['#54200e','#d68756','#fbc18d','#9f4b24','#de8e65','#ffe5cf','#a9532f','#481800']);
  const silver=metal(x,width,['#13111c','#433944','#7d7580','#302934','#897f89','#eeeef2','#918a8c','#18151d']);
  const colour=metal(x,width,index===2?['#082216','#086520','#188431','#00410e','#2f882c','#83b883','#12531b','#09240f']:['#470509','#8a1310','#c4251d','#710607','#c73323','#ff9785','#9a1710','#410509']);
  if(index===2)box(x,y,width,join-y,colour);
  else path('M'+x+' '+join+'V'+(y+width*.5)+'Q'+x+' '+y+' '+m+' '+y+'Q'+r+' '+y+' '+r+' '+(y+width*.5)+'V'+join+'Z',index===3?silver:copper);
  box(x,join,width,61-join,gold);
  if(index===3)box(x,45,width,16,colour);
  box(x,join,width,.85,'#fff5a977');
  box(x,join+.85,width,1,'#3f210c66');
  box(x+.8,61,width-1.6,1.4,'#512800');box(x,62.4,width,1.6,gold);
 }
 break;
}
default:throw Error(id);
}
const data=c.getImageData(0,0,w*s,h*s).data;
const cap=['81ceb9b3','7cd9e545','ec662129'].includes(id)?64:128;
for(let i=3;i<data.length;i+=4)data[i]=Math.min(cap, Math.round(data[i]*128/255));
let text='';
for(let i=0;i<data.length;i+=24576)text+=btoa(String.fromCharCode(...data.subarray(i,i+24576)));
return text;
}

// SVG masters. Coordinates in the original 48 by 32 icon cells.
function hudIconSvg(n,blue){
const outer=[
'M5.2 7.3H6.65L8.35 4.12H10.25L10.65 5.4H34.6L35.35 4.05H38.9L40.32 6.62H42.78V7.8L41.43 8.18L41.6 9.54L42.75 10.02L43.02 12.21L40.7 13.15Q38.6 13.62 39.17 16.7L42.74 25.78Q43.22 27.1 40.1 27.37L35.1 27.58L31.73 26.6L31.71 25.52Q34.08 24.7 32.64 21.67L31.16 19.02H21.5Q19.9 19 20.7 17.68Q23.32 15.18 19.55 12.46H7.12L6.76 10.36H5.16ZM23.13 13.21Q22.92 14.84 23.28 17.32H28.42Q30.88 16.46 28.36 14.16L27.4 13.21Z',
'M3 11.15H7.18L7.22 5.13H35.54L36.06 4.2H40.75V7.26L39.86 7.8L42.28 10.2L44.17 11.1V14.6L41.25 15.86Q39.48 16.67 40.53 18.21L44.47 24.53Q44.46 25.47 40.53 26.56L39.9 27.47H37.6V26.5L38.95 25.67L36.18 21.84H29.45L29.13 23.02H27.61L27.17 21.08L25.97 21.13L24.04 27.94H19.6L18.9 27.12H14.6L16.95 18.02H7.07L6.46 17.2V13.33H3ZM30.26 18.43L30.05 20.8H35.04L33.34 18.43Z',
'M3.15 8.52L5.01 7.18H8.15L9.31 8.32H26.44L27.32 9.09L28.24 8.32H33.86L35.35 9.04L38.7 9.5L41.82 11.51V12.55Q40.08 13.77 41.07 16.25L44.41 22.26Q44.67 23.27 41.72 24.66H39.05L38.88 21.86Q38.32 19.46 35.99 19.68Q31.94 21.25 30.45 16.55H22.08L21.72 17.3H8.74V16.35H4.15V13.26H8.28V12.07H3.15ZM31.55 16.4Q32.32 20.19 35.33 18.64L34.13 16.53Z',
'M3.3 9.36L5.2 8.02L5.15 4.26L6.92 5.71V8.17H13.6L14.15 7.26H18.12L18.77 8.25H21.64L23.64 6.29H30.64L32.55 7.9L34.22 6.01L35.49 7.12L34.94 8.28Q35.7 11.5 38.52 14.13L42.95 24.97Q43.11 26.51 38.91 27.96H35.74V26.84L37 25.72L33.37 20.7L32.41 21.16V24.97L30.78 26.13H25.71L23.76 24.21L21.03 22.99V21.02H16.34V22.32L14.84 22.31L10.14 18.26L10.06 15.59H3.3Z'
][n];
let face=blue?'#01347e':'#262a30', shade=blue?'#001943':'#11151a',gleam=blue?'#98deff':'#b4babe';
function path(d,fill=shade){return '<path d="'+d+'" fill="'+fill+'"/>'}
function line(d,color,width){return '<path d="'+d+'" stroke="'+color+'" stroke-width="'+width+'" fill="none"/>'}
function grooves(x,y,dx,k,width,height){
 let s='';
 for(let i=0;i<k;i++)s+=path('M'+(x+dx*i)+' '+y+'h'+(width+.65)+'v'+height+'h-'+(width+.65)+'Z',shade)+path('M'+(x+dx*i)+' '+y+'h'+width+'v'+height+'h-'+width+'Z','url(#line)');
 return s
}
const marks=[
 path('M5.12 7.12H6.62L8.18 4.05H10.1L8.83 6.52L6.43 8.15V10.63H5.18ZM10.4 5.15H35L35.28 3.9H38.92L39.91 5.61H35.58L34.8 6.45H27L25.4 9H24.1L25.09 6.4H11.4V8.32H10.4ZM11 9H25L24 10.06H12ZM20.96 18.77Q21.1 16.72 22.37 15.71V17.83H28.32L29.82 16.29L30.09 17.6L28.66 18.77ZM25.82 13.4H27.16Q26.8 15.26 27.53 16.2Q25.33 15.62 25.82 13.4ZM31.4 19L32.9 19.29L34.66 24.1L33.78 25.41L35.3 26.56H40.8L39.64 27.94H34L31.18 26.77L32.9 23.92Z')+path('M10.55 8H25.6L24.59 9.1H11.25Z',gleam)+path('M23.04 12.91H27.37L27.83 13.61H23.04Z',gleam),
 path('M2.84 13.4V10.8H7V5H35.41V4.15H40.88V5.56H36L35.5 6.18H8.45V11.87H4V13.3ZM11.25 8H34.78V9.11H11.25ZM35 10.58H42.84L44 11.81H36.95ZM16.96 18.4H18.34L16.15 26.32H19.15L20.01 27.26H24.49V28.32H19L18 27.42H14.3ZM32.19 18.13H33.28V19.72H32.19Z M18.01 26.33H23.88L24.15 28.3H19.53ZM29.48 21H35.7L36.46 21.9H29.48Z')+
 path('M11 6.06H15V7.96H11ZM15.97 6.06H19.8V7.96H15.97ZM24.1 6.1H33L34.52 8H22.74Z M11.3 9.06H34.75V10.08H11.3Z',gleam)+grooves(12.1,10.05,3,6,.94,2.1)+grooves(8,16.98,2,5,.9,1.3),
 path('M3 12V8.32L5 7H8.25L9.26 8H26.83V9.33H9L7.93 8.42H5.58L4.5 9.35V12ZM27.7 8.15H34L39.64 10.27L33 9.49H28.25ZM22.55 16V12.66H26.95V13.84H24.08V16ZM3.72 13.05H8.65V14.18H5.7V16.65H4ZM32.68 16H33.83L34.64 17.43L34.2 18.37ZM36 19.07L37.47 18.66Q40.2 20.09 40.59 23.75L39.47 24.65L38.38 21.1Z')+
 line('M8.56 16.56V11.8H21.84V16.53M22.12 12.58H27.42V16M4 12.51H8.31','url(#line)',1.04)+grooves(11.64,11.76,2.06,4,1.02,4.84),
 path('M3 15.8V9.2L5 7.9V4.03L6.3 5.43V8.59L4.6 10V15.8ZM8.1 8.18H13.62V9.34H9.05ZM18.88 8.2H21.3L23.66 6.04H31.01L31.86 7.32H24.69L22.41 9.36H18.88ZM10 15.89H24.58L27.26 14.39V16.12L24.4 17.14H11.63V18.99H10ZM28 14V9.44L29.16 8.33H34.64V10H30L29.5 10.61V14ZM27.93 14.73H29.04V20.47L30.4 22.05V24.66L28.67 25.15L29.29 22.64L27.93 21.21ZM21.45 20.85H24.06V22.05H21.45ZM33.72 20.63L35.64 21.38L38.48 25.35L36.47 27.53H35.31L36.47 25.49Z')+
 line('M10.1 15.58H24.37L27.5 13.49V9.38L29 8.42H34.31M27.5 13.49V20.16M20.9 20.8L23.91 20.74M25.43 22.1V24.28H27V22.1M29.38 20.61V24L27.84 25.17M14 7.1H18.3V15.91H14Z','url(#line)',1.06)+path('M14.4 7.76H18V15.54H14.4Z',shade)+path('M15 8H17.5V9H15ZM15 10H17.5V11H15ZM15 12H17.5V13H15ZM15 14H17.5V15H15Z',gleam)
 ][n];
const grad=(id,colors,radial=false)=> {
 let tag=radial?'radialGradient':'linearGradient',attr=radial?'cx=".26" cy=".1" r=".91"':'x1="0" x2="0" y1="0" y2="1"';
 return '<'+tag+' id="'+id+'" '+attr+'>'+colors.map((col,i)=>'<stop offset="'+i/(colors.length-1)+'" stop-color="'+col+'"/>').join('')+'</'+tag+'>';
};
const defs=grad('back',blue?['#6dcbff','#40aff8','#1994e4','#006ab9','#004994']:['#838990','#7e858e','#696f78','#566069','#40474d','#32363a','#2a2e33','#21262b'],blue)
+grad('body',blue?['#389cde','#176aca','#07449d','#003988','#002463']:['#40454c','#41474e','#363b40','#292d32','#1c2023','#121517'],blue)
+grad('line',blue?['#a8e3ff','#7acffe','#32b9fb','#079acf','#0097c3']:['#b4b9be','#a6acb0','#92999d','#81888f','#5b636c'])
+'<clipPath id="disk"><circle cx="24" cy="16" r="'+(blue?23:23.9)+'"/></clipPath>';
const plate=blue?'<circle cx="24" cy="16" r="25.88" fill="#fff"/><circle cx="24" cy="16" r="24.04" fill="#050709"/><circle cx="24" cy="16" r="23" fill="url(#back)"/>':'<rect x="0" y="2.28" width="48" height="27.44" fill="url(#back)" clip-path="url(#disk)" stroke="#333842" stroke-width=".66"/>';
return '<svg xmlns="http://www.w3.org/2000/svg" width="'+(blue?1120:960)+'" height="'+(blue?1120:640)+'" viewBox="'+(blue?'-4 -12 56 56':'0 0 48 32')+'"><defs>'+defs+'</defs>'+plate+'<g stroke-linejoin="round" clip-path="url(#disk)">'+
'<path d="'+outer+'" fill-rule="evenodd" fill="url(#body)" stroke="url(#line)" paint-order="stroke fill" stroke-width="2.05"/>'+marks+'</g></svg>'
}
