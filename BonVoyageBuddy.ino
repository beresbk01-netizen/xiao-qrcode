/*
 * QR Display Pro — AP Mode + Full Web Dashboard
 * Seeed XIAO ESP32-C3 + SH1106 128x64 OLED + Button
 *
 * Wiring: SDA→D8  SCL→D9  Button→D1+GND  VCC→3V3  GND→GND
 *
 * 1. Device creates WiFi "QR-Display" (pass: 12345678)
 * 2. Connect phone/PC to that network
 * 3. Open 192.168.4.1 in browser → full dashboard
 * 4. Button short = next animation | long = cycle display mode
 *
 * Dashboard tabs: QR · Animations · Text Mode · Settings
 * 10 animations: Static Build Corners Scanner Pulse Glitch Stars Wave Radar Matrix
 *
 * Libraries: Adafruit SH110X | Adafruit GFX
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include "qrcode.h"

#define WHITE SH110X_WHITE
#define BLACK SH110X_BLACK

// ── AP config ─────────────────────────────────────────────────────────────────
#define AP_SSID "QR-Display"
#define AP_PASS "12345678"
#define AP_IP   "192.168.4.1"

// ── Hardware ──────────────────────────────────────────────────────────────────
#define I2C_SDA   D8
#define I2C_SCL   D9
#define BTN_PIN   D1
#define SCREEN_W  128
#define SCREEN_H  64
#define OLED_ADDR 0x3C

Adafruit_SH1106G oled(SCREEN_W, SCREEN_H, &Wire, -1);
WebServer        server(80);
Preferences      prefs;

// ── Settings (saved to flash) ─────────────────────────────────────────────────
struct Settings {
  char    url[300];
  char    textMsg[200];
  uint8_t animIndex;
  uint8_t dispMode;   // 0=QR 1=Text 2=Info
  uint8_t contrast;
  uint8_t animSpeed;  // 1-5
  uint8_t qrEcc;      // 0=L 1=M 2=Q
  bool    textScroll;
  bool    invertDisp;
} S;

void loadPrefs() {
  prefs.begin("qr", false);
  strlcpy(S.url,     prefs.getString("url",  "https://www.instagram.com/beres.avi/").c_str(), sizeof(S.url));
  strlcpy(S.textMsg, prefs.getString("msg",  "Hello!").c_str(), sizeof(S.textMsg));
  S.animIndex  = prefs.getUChar("anim",     1);
  S.dispMode   = prefs.getUChar("mode",     0);
  S.contrast   = prefs.getUChar("contrast", 200);
  S.animSpeed  = prefs.getUChar("speed",    3);
  S.qrEcc      = prefs.getUChar("ecc",      0);
  S.textScroll = prefs.getBool ("scroll",   true);
  S.invertDisp = prefs.getBool ("invert",   false);
  prefs.end();
}

void savePrefs() {
  prefs.begin("qr", false);
  prefs.putString("url",      S.url);
  prefs.putString("msg",      S.textMsg);
  prefs.putUChar ("anim",     S.animIndex);
  prefs.putUChar ("mode",     S.dispMode);
  prefs.putUChar ("contrast", S.contrast);
  prefs.putUChar ("speed",    S.animSpeed);
  prefs.putUChar ("ecc",      S.qrEcc);
  prefs.putBool  ("scroll",   S.textScroll);
  prefs.putBool  ("invert",   S.invertDisp);
  prefs.end();
}

// ── QR ────────────────────────────────────────────────────────────────────────
#define QR_MAX 60
uint8_t qrBitmap[QR_MAX][(QR_MAX / 8) + 1];
int     qrSize  = 0;
int     qrScale = 2;
int     qrOX, qrOY;
bool    qrPending = false;

static void qrCb(esp_qrcode_handle_t h) {
  qrSize = esp_qrcode_get_size(h);
  if (qrSize > QR_MAX) qrSize = QR_MAX;
  memset(qrBitmap, 0, sizeof(qrBitmap));
  for (int y = 0; y < qrSize; y++)
    for (int x = 0; x < qrSize; x++)
      if (esp_qrcode_get_module(h, x, y))
        qrBitmap[y][x / 8] |= (1 << (x % 8));
}

inline bool qrMod(int x, int y) {
  if (x < 0 || x >= qrSize || y < 0 || y >= qrSize) return false;
  return (qrBitmap[y][x / 8] >> (x % 8)) & 1;
}

void generateQR() {
  const uint8_t eccMap[] = {
    ESP_QRCODE_ECC_LOW, ESP_QRCODE_ECC_MED,
    ESP_QRCODE_ECC_QUART, ESP_QRCODE_ECC_HIGH
  };
  esp_qrcode_config_t cfg;
  cfg.display_func       = qrCb;
  cfg.max_qrcode_version = 10;
  cfg.qrcode_ecc_level   = eccMap[S.qrEcc < 4 ? S.qrEcc : 0];
  esp_qrcode_generate(&cfg, S.url);
  qrScale = (qrSize * 2 <= SCREEN_H) ? 2 : 1;
  qrOX    = (SCREEN_W - qrSize * qrScale) / 2;
  qrOY    = (SCREEN_H - qrSize * qrScale) / 2;
}

void drawQRCode() {
  for (int qy = 0; qy < qrSize; qy++)
    for (int qx = 0; qx < qrSize; qx++)
      if (qrMod(qx, qy))
        oled.fillRect(qrOX + qx * qrScale, qrOY + qy * qrScale,
                      qrScale, qrScale, WHITE);
}

// ── Buffer helpers ────────────────────────────────────────────────────────────
void xorRect(int x0, int y0, int w, int h) {
  uint8_t* b = oled.getBuffer();
  for (int y = y0; y < y0+h && y < SCREEN_H; y++) {
    if (y < 0) continue;
    uint8_t mask = 1 << (y%8); int pg = y/8;
    for (int x = x0; x < x0+w && x < SCREEN_W; x++)
      if (x >= 0) b[pg*128+x] ^= mask;
  }
}

void xorPixel(int x, int y) {
  if (x<0||x>=SCREEN_W||y<0||y>=SCREEN_H) return;
  oled.getBuffer()[(y/8)*128+x] ^= (1<<(y%8));
}

void xorLine(int x0, int y0, int x1, int y1) {
  int dx=abs(x1-x0), dy=abs(y1-y0), sx=x0<x1?1:-1, sy=y0<y1?1:-1, err=dx-dy;
  while (true) {
    xorPixel(x0,y0);
    if (x0==x1&&y0==y1) break;
    int e2=2*err;
    if (e2>-dy){err-=dy;x0+=sx;}
    if (e2< dx){err+=dx;y0+=sy;}
  }
}

// ── Animations ────────────────────────────────────────────────────────────────
#define N_ANIMS 10
const char* animNames[N_ANIMS] = {
  "Static","Build","Corners","Scanner",
  "Pulse","Glitch","Stars","Wave","Radar","Matrix"
};
const char* animDesc[N_ANIMS] = {
  "Clean, no motion","Pixels appear & dissolve","Finder squares pulse",
  "Sweep line crosses","Rings expand outward","Digital corruption",
  "Starfield flies through","Dual inversion waves","Rotating sweep","Falling chars"
};

int frameMs() { return max(20, 80 - (S.animSpeed-1)*15); }

// ── 0 Static ──────────────────────────────────────────────────────────────────
void doStatic() {
  oled.clearDisplay(); drawQRCode(); oled.display();
}

// ── 1 Build ───────────────────────────────────────────────────────────────────
uint16_t buildOrder[QR_MAX*QR_MAX];
int      buildN=0, buildProg=0;
bool     buildUp=true;
uint32_t buildHold=0;

void shuffleBuild() {
  buildN = qrSize*qrSize;
  for (int i=0;i<buildN;i++) buildOrder[i]=i;
  for (int i=buildN-1;i>0;i--) {
    int j=random(i+1); uint16_t t=buildOrder[i]; buildOrder[i]=buildOrder[j]; buildOrder[j]=t;
  }
}
void resetBuild() { buildProg=0;buildUp=true;buildHold=0;shuffleBuild(); }

void doBuild() {
  if (!buildHold||millis()>buildHold) {
    buildHold=0;
    int spd=15+S.animSpeed*5;
    if (buildUp) { buildProg+=spd; if(buildProg>=buildN){buildProg=buildN;buildHold=millis()+1200;buildUp=false;} }
    else         { buildProg-=spd; if(buildProg<=0){buildProg=0;buildHold=millis()+300;buildUp=true;shuffleBuild();} }
  }
  oled.clearDisplay();
  for (int i=0;i<buildProg;i++) {
    int qx=buildOrder[i]%qrSize, qy=buildOrder[i]/qrSize;
    if (qrMod(qx,qy)) oled.fillRect(qrOX+qx*qrScale,qrOY+qy*qrScale,qrScale,qrScale,WHITE);
  }
  oled.display();
}

// ── 2 Corners ─────────────────────────────────────────────────────────────────
void doCorners() {
  oled.clearDisplay(); drawQRCode();
  int fs=7*qrScale, qpx=qrSize*qrScale;
  int fL[3]={qrOX, qrOX+qpx-fs, qrOX};
  int fT[3]={qrOY, qrOY,         qrOY+qpx-fs};
  int fCX[3]={fL[0]+fs/2, fL[1]+fs/2, fL[2]+fs/2};
  int fCY[3]={fT[0]+fs/2, fT[1]+fs/2, fT[2]+fs/2};
  uint32_t period=480+S.animSpeed*20;  // faster with higher speed (inverted)
  period = 700 - S.animSpeed*80;
  int which=(millis()/period)%3;
  float ph=(float)(millis()%period)/period;
  xorRect(fL[which],fT[which],fs,fs);
  for (int r=0;r<2;r++) {
    float p=fmodf(ph+r*0.45f,1.f);
    int rad=(int)(p*30); if(rad>0&&rad<42) oled.drawCircle(fCX[which],fCY[which],rad,WHITE);
  }
  if (ph>0.6f) {
    int qcx=qrOX+qpx/2, qcy=qrOY+qpx/2;
    float lp=(ph-0.6f)/0.4f;
    oled.drawLine(fCX[which],fCY[which],
                  fCX[which]+(int)((qcx-fCX[which])*lp),
                  fCY[which]+(int)((qcy-fCY[which])*lp),WHITE);
  }
  oled.display();
}

// ── 3 Scanner ─────────────────────────────────────────────────────────────────
void doScanner() {
  static int sy=0;
  int qH=qrSize*qrScale;
  oled.clearDisplay(); drawQRCode();
  int step=1+S.animSpeed/2;
  for (int b=0;b<4;b++) { int py=qrOY+sy+b; if(py<qrOY+qH) xorRect(qrOX,py,qrSize*qrScale,1); }
  sy=(sy+step)%qH;
  oled.display();
}

// ── 4 Pulse ───────────────────────────────────────────────────────────────────
void doPulse() {
  static uint32_t f=0; f++;
  oled.clearDisplay(); drawQRCode();
  int qW=qrSize*qrScale, qH=qrSize*qrScale;
  for (int r=0;r<4;r++) {
    int d=(f*S.animSpeed+r*14)%55;
    if (d<32) {
      int rx=qrOX-d, ry=qrOY-d, rw=qW+d*2, rh=qH+d*2;
      if (rx>=0&&ry>=0&&rx+rw<SCREEN_W&&ry+rh<=SCREEN_H) oled.drawRect(rx,ry,rw,rh,WHITE);
    }
  }
  oled.display();
}

// ── 5 Glitch ──────────────────────────────────────────────────────────────────
void doGlitch() {
  static bool on=false; static uint32_t endAt=0, nextAt=0;
  oled.clearDisplay(); drawQRCode();
  if (!on&&millis()>nextAt) { on=true; endAt=millis()+random(50,200); nextAt=endAt+random(500,2500); }
  if (on) {
    if (millis()<endAt) {
      int qW=qrSize*qrScale;
      for (int i=0;i<5+S.animSpeed;i++) {
        int gw=random(6,qW), gx=qrOX+random(qW-gw+1), gy=qrOY+random(qrSize*qrScale-2);
        xorRect(gx,gy,gw,2);
      }
    } else on=false;
  }
  oled.display();
}

// ── 6 Stars ───────────────────────────────────────────────────────────────────
#define N_STARS 55
struct Star { float x,y,z,pz; };
Star stars[N_STARS];
void initStars() {
  for (auto& s:stars) { s.x=random(-600,600); s.y=random(-400,400); s.z=s.pz=random(5,80); }
}
void doStars() {
  oled.clearDisplay(); drawQRCode();
  float spd=1.5f+S.animSpeed*0.5f;
  for (auto& s:stars) {
    s.pz=s.z; s.z-=spd;
    if (s.z<=0) { s.x=random(-600,600); s.y=random(-400,400); s.z=s.pz=80; }
    int sx=(int)(s.x/s.z*20)+64, sy=(int)(s.y/s.z*20)+32;
    int px=(int)(s.x/s.pz*20)+64, py=(int)(s.y/s.pz*20)+32;
    if (sx<0||sx>=SCREEN_W||sy<0||sy>=SCREEN_H) continue;
    if (s.z<15) oled.drawLine(px,py,sx,sy,WHITE); else oled.drawPixel(sx,sy,WHITE);
  }
  oled.display();
}

// ── 7 Wave ────────────────────────────────────────────────────────────────────
void doWave() {
  oled.clearDisplay(); drawQRCode();
  int qW=qrSize*qrScale, qH=qrSize*qrScale, bw=4;
  int spd=8+S.animSpeed*4;
  int w1=qrOX+(int)((millis()/spd)%(qW+bw*2))-bw;
  int w2=qrOX+qW-(int)((millis()/(spd+5))%(qW+bw*2));
  if (w1>=qrOX&&w1+bw<=qrOX+qW) xorRect(w1,qrOY,bw,qH);
  if (w2>=qrOX&&w2+bw<=qrOX+qW) xorRect(w2,qrOY,bw,qH);
  oled.display();
}

// ── 8 Radar ───────────────────────────────────────────────────────────────────
void doRadar() {
  static float angle=0;
  oled.clearDisplay(); drawQRCode();
  int cx=qrOX+qrSize*qrScale/2, cy=qrOY+qrSize*qrScale/2;
  int len=qrSize*qrScale/2+10;
  float step=0.08f+S.animSpeed*0.03f;
  // Main line + 3 trailing lines (shorter)
  for (int t=0;t<4;t++) {
    float a=angle-t*0.22f;
    int l=len-t*8; if(l<=0) continue;
    xorLine(cx,cy, cx+(int)(l*sinf(a)), cy-(int)(l*cosf(a)));
  }
  angle+=step; if(angle>TWO_PI) angle-=TWO_PI;
  oled.display();
}

// ── 9 Matrix ──────────────────────────────────────────────────────────────────
#define M_COLS  22
#define M_TRAIL  4
struct MCol { int16_t y; uint32_t next; char ch[M_TRAIL+1]; };
MCol mcols[M_COLS];

void initMatrix() {
  for (int i=0;i<M_COLS;i++) {
    mcols[i].y    = random(-SCREEN_H, 0);
    mcols[i].next = millis()+random(200,2000);
    for (int t=0;t<M_TRAIL;t++) mcols[i].ch[t]=33+random(93);
  }
}

void doMatrix() {
  oled.clearDisplay(); drawQRCode();
  oled.setTextSize(1); oled.setTextColor(WHITE);
  uint32_t spd=120-S.animSpeed*18;
  for (int i=0;i<M_COLS;i++) {
    if (millis()>mcols[i].next) {
      // Shift trail, new head
      for (int t=M_TRAIL-1;t>0;t--) mcols[i].ch[t]=mcols[i].ch[t-1];
      mcols[i].ch[0]=33+random(93);
      mcols[i].y+=8;
      mcols[i].next=millis()+spd+random(40);
      if (mcols[i].y>SCREEN_H+M_TRAIL*8) {
        mcols[i].y=random(-SCREEN_H,-8);
        mcols[i].next=millis()+random(300,2000);
      }
    }
    for (int t=0;t<M_TRAIL;t++) {
      int py=mcols[i].y-t*8;
      if (py>=0&&py<SCREEN_H) { oled.setCursor(i*6,py); oled.print(mcols[i].ch[t]); }
    }
  }
  oled.display();
}

// ── Text mode ─────────────────────────────────────────────────────────────────
int16_t  scrollX    = SCREEN_W;
uint32_t scrollNext = 0;

void resetScroll() { scrollX = SCREEN_W; }

void doText() {
  oled.clearDisplay();
  oled.setTextColor(WHITE);
  if (S.textScroll) {
    oled.setTextSize(2);
    if (millis()>scrollNext) {
      scrollX -= 2; scrollNext = millis()+30;
      int textW = strlen(S.textMsg)*12;
      if (scrollX < -textW) scrollX = SCREEN_W;
    }
    oled.setCursor(scrollX, 24); oled.print(S.textMsg);
  } else {
    // Centered static text
    oled.setTextSize(1);
    int16_t x1,y1; uint16_t tw,th;
    oled.getTextBounds(S.textMsg,0,0,&x1,&y1,&tw,&th);
    oled.setCursor((SCREEN_W-tw)/2,(SCREEN_H-th)/2);
    oled.print(S.textMsg);
  }
  oled.display();
}

// ── Info mode ─────────────────────────────────────────────────────────────────
void doInfo() {
  oled.clearDisplay();
  oled.setTextColor(WHITE); oled.setTextSize(1);
  oled.setCursor(0,0);  oled.print("WiFi: " AP_SSID);
  oled.setCursor(0,12); oled.print("Pass: " AP_PASS);
  oled.setCursor(0,24); oled.print("IP:   " AP_IP);
  oled.setCursor(0,38); oled.print("Open browser at");
  oled.setCursor(0,48); oled.print(AP_IP);
  oled.setCursor(0,58); oled.print("[long press: back]");
  oled.display();
}

// ── Button ────────────────────────────────────────────────────────────────────
bool     btnLast=HIGH;
uint32_t btnDown=0;
bool     longFired=false;

void handleButton() {
  bool cur=digitalRead(BTN_PIN);
  if (cur==LOW&&btnLast==HIGH) { btnDown=millis(); longFired=false; }
  if (cur==LOW&&!longFired&&millis()-btnDown>700) {
    longFired=true;
    S.dispMode=(S.dispMode+1)%3;
    if (S.dispMode==0) resetBuild();
    savePrefs();
  }
  if (cur==HIGH&&btnLast==LOW&&!longFired) {
    if (S.dispMode==0) {
      S.animIndex=(S.animIndex+1)%N_ANIMS;
      if (S.animIndex==1) resetBuild();
      if (S.animIndex==9) initMatrix();
      savePrefs();
    }
  }
  btnLast=cur;
}

// ── Web: HTML in flash ────────────────────────────────────────────────────────
static const char HTML[] PROGMEM = R"HTML(<!DOCTYPE html><html lang=en><head>
<meta charset=UTF-8><meta name=viewport content='width=device-width,initial-scale=1'>
<title>QR Display</title><style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:-apple-system,sans-serif;background:#0a0a0a;color:#fff;min-height:100vh}
.hdr{background:#161616;border-bottom:1px solid #222;padding:14px 18px;text-align:center}
.hdr h1{font-size:1.2em;font-weight:700}.hdr p{color:#555;font-size:.75em;margin-top:2px}
.tabs{display:flex;background:#111;border-bottom:1px solid #222}
.tab{flex:1;text-align:center;padding:11px 4px;cursor:pointer;font-size:.72em;color:#555;border-bottom:2px solid transparent;transition:.2s}
.tab.on{color:#e1306c;border-bottom-color:#e1306c}
.pane{display:none;padding:18px}.pane.on{display:block}
label{display:block;font-size:.78em;color:#aaa;margin-bottom:5px;font-weight:500}
textarea,input[type=text],select{width:100%;padding:11px 13px;background:#1e1e1e;border:1.5px solid #333;border-radius:10px;color:#fff;font-size:.92em;outline:none;margin-bottom:12px}
textarea{min-height:80px;resize:vertical}
textarea:focus,input[type=text]:focus,select:focus{border-color:#e1306c}
.btn{display:block;width:100%;padding:12px;background:#e1306c;color:#fff;border:none;border-radius:10px;font-size:.95em;font-weight:600;cursor:pointer;margin-bottom:9px}
.btn:active{background:#c1205c}.btn.sec{background:#222}.btn.sec:active{background:#2e2e2e}
.grid{display:grid;grid-template-columns:repeat(2,1fr);gap:9px;margin-top:4px}
.card{background:#1a1a1a;border:1.5px solid #2a2a2a;border-radius:10px;padding:13px 9px;cursor:pointer;text-align:center;transition:.15s}
.card.on{border-color:#e1306c;background:#1e0a10}
.card h3{font-size:.85em;margin-bottom:2px}.card p{font-size:.65em;color:#666}
.toast{position:fixed;bottom:18px;left:50%;transform:translateX(-50%) translateY(80px);background:#e1306c;color:#fff;padding:9px 18px;border-radius:20px;font-size:.85em;font-weight:600;transition:transform .3s;pointer-events:none}
.toast.show{transform:translateX(-50%) translateY(0)}
.row{display:flex;align-items:center;justify-content:space-between;padding:11px 0;border-bottom:1px solid #1e1e1e}
.row label{margin:0;font-size:.88em;color:#ccc}
.sw{position:relative;width:42px;height:23px;flex-shrink:0}
.sw input{opacity:0;width:0;height:0}
.sl{position:absolute;top:0;left:0;right:0;bottom:0;background:#333;border-radius:11px;transition:.3s;cursor:pointer}
.sl:before{content:'';position:absolute;width:17px;height:17px;left:3px;bottom:3px;background:#fff;border-radius:50%;transition:.3s}
input:checked+.sl{background:#e1306c}input:checked+.sl:before{transform:translateX(19px)}
.rrow{margin-bottom:14px}.rrow label{margin-bottom:7px}
input[type=range]{-webkit-appearance:none;width:100%;height:4px;background:#333;border-radius:2px;border:none;padding:0}
input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:18px;height:18px;border-radius:50%;background:#e1306c;cursor:pointer}
.infobox{background:#1a1a1a;border:1px solid #2a2a2a;border-radius:10px;padding:14px;margin-top:14px}
.irow{display:flex;justify-content:space-between;padding:6px 0;border-bottom:1px solid #1e1e1e;font-size:.82em}
.irow:last-child{border:none}.ik{color:#777}.iv{font-weight:600}
</style></head><body>
<div class=hdr><h1>QR Display</h1><p>192.168.4.1 &nbsp;|&nbsp; QR-Display</p></div>
<div class=tabs>
<div class="tab on" onclick="T(0)">&#9654; QR</div>
<div class=tab onclick="T(1)">&#10022; Animations</div>
<div class=tab onclick="T(2)">&#9998; Text</div>
<div class=tab onclick="T(3)">&#9881; Settings</div>
</div>
<div class="pane on" id=p0>
<label>URL</label>
<textarea id=url placeholder="https://...">%URL%</textarea>
<label>Error Correction</label>
<select id=ecc>
<option value=0 %E0%>Low (L) — best distance</option>
<option value=1 %E1%>Medium (M) — balanced</option>
<option value=2 %E2%>High (Q) — most robust</option>
</select>
<button class=btn onclick=setQR()>Show on Screen</button>
</div>
<div class=pane id=p1>
<p style="color:#555;font-size:.75em;margin-bottom:12px">Tap any animation to apply instantly</p>
<div class=grid id=ag></div>
</div>
<div class=pane id=p2>
<label>Message</label>
<input type=text id=tmsg placeholder="Hello!" value="%MSG%">
<div class=row><label>Scroll text</label><label class=sw><input type=checkbox id=tscroll %SC%><span class=sl></span></label></div>
<button class=btn onclick=setText() style="margin-top:14px">Show Text on Screen</button>
<button class="btn sec" onclick=showQR()>Back to QR Mode</button>
</div>
<div class=pane id=p3>
<div class=rrow><label>Brightness &nbsp;<span id=bv>%CT%</span></label>
<input type=range id=br min=0 max=255 value=%CT% oninput="bv.textContent=this.value"></div>
<div class=rrow><label>Animation Speed &nbsp;<span id=sv>%SP%</span></label>
<input type=range id=sp min=1 max=5 value=%SP% oninput="sv.textContent=this.value"></div>
<div class=row><label>Invert Display</label><label class=sw><input type=checkbox id=inv %IV%><span class=sl></span></label></div>
<button class=btn onclick=saveSet() style="margin-top:16px">Save Settings</button>
<div class=infobox>
<div class=irow><span class=ik>Network</span><span class=iv>QR-Display</span></div>
<div class=irow><span class=ik>Password</span><span class=iv>12345678</span></div>
<div class=irow><span class=ik>IP Address</span><span class=iv>192.168.4.1</span></div>
<div class=irow><span class=ik>Button short</span><span class=iv>Next animation</span></div>
<div class=irow><span class=ik>Button long</span><span class=iv>QR / Text / Info</span></div>
</div>
</div>
<div class=toast id=toast></div>
<script>
var AN=[%ANIMJSON%];
var cur=%ANIM%;
function T(n){document.querySelectorAll('.tab').forEach((t,i)=>t.classList.toggle('on',i==n));document.querySelectorAll('.pane').forEach((p,i)=>p.classList.toggle('on',i==n));}
function buildGrid(){var g=document.getElementById('ag');g.innerHTML=AN.map((a,i)=>'<div class="card'+(i==cur?' on':'')+'" onclick="setA('+i+')" ><h3>'+a.n+'</h3><p>'+a.d+'</p></div>').join('');}
function toast(m){var t=document.getElementById('toast');t.textContent=m;t.classList.add('show');setTimeout(()=>t.classList.remove('show'),1800);}
function post(u,d){return fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:Object.keys(d).map(k=>k+'='+encodeURIComponent(d[k])).join('&')});}
function setQR(){post('/qr',{url:document.getElementById('url').value,ecc:document.getElementById('ecc').value}).then(()=>toast('\u2713 QR updated'));}
function setA(i){cur=i;buildGrid();post('/anim',{i:i}).then(()=>toast('\u2713 '+AN[i].n));}
function setText(){post('/text',{msg:document.getElementById('tmsg').value,scroll:document.getElementById('tscroll').checked?1:0}).then(()=>toast('\u2713 Text shown'));}
function showQR(){post('/mode',{m:0}).then(()=>toast('\u2713 QR mode'));}
function saveSet(){post('/settings',{contrast:document.getElementById('br').value,speed:document.getElementById('sp').value,invert:document.getElementById('inv').checked?1:0}).then(()=>toast('\u2713 Saved'));}
buildGrid();
</script></body></html>)HTML";

String buildPage() {
  String h = FPSTR(HTML);
  h.replace("%URL%", String(S.url));
  h.replace("%MSG%", String(S.textMsg));
  h.replace("%E0%",  S.qrEcc==0?"selected":"");
  h.replace("%E1%",  S.qrEcc==1?"selected":"");
  h.replace("%E2%",  S.qrEcc==2?"selected":"");
  h.replace("%SC%",  S.textScroll?"checked":"");
  h.replace("%IV%",  S.invertDisp?"checked":"");
  h.replace("%CT%",  String(S.contrast));
  h.replace("%SP%",  String(S.animSpeed));
  h.replace("%ANIM%",String(S.animIndex));
  // Build animation JSON array
  String aj="";
  for (int i=0;i<N_ANIMS;i++) {
    if (i) aj+=",";
    aj+="{\"n\":\""; aj+=animNames[i]; aj+="\",\"d\":\""; aj+=animDesc[i]; aj+="\"}";
  }
  h.replace("%ANIMJSON%", aj);
  return h;
}

void webRoot()     { server.send(200,"text/html",buildPage()); }
void webQR()       {
  if (server.hasArg("url")&&server.arg("url").length()>0) {
    server.arg("url").toCharArray(S.url, sizeof(S.url));
    if (server.hasArg("ecc")) S.qrEcc=constrain(server.arg("ecc").toInt(),0,3);
    qrPending=true; savePrefs();
  }
  server.send(200,"text/html",buildPage());
}
void webAnim()     {
  if (server.hasArg("i")) {
    S.animIndex=constrain(server.arg("i").toInt(),0,N_ANIMS-1);
    S.dispMode=0;
    if (S.animIndex==1) resetBuild();
    if (S.animIndex==9) initMatrix();
    savePrefs();
  }
  server.send(200,"text/plain","ok");
}
void webText()     {
  if (server.hasArg("msg")) server.arg("msg").toCharArray(S.textMsg, sizeof(S.textMsg));
  if (server.hasArg("scroll")) S.textScroll=server.arg("scroll")=="1";
  S.dispMode=1; resetScroll(); savePrefs();
  server.send(200,"text/plain","ok");
}
void webMode()     {
  if (server.hasArg("m")) S.dispMode=constrain(server.arg("m").toInt(),0,2);
  savePrefs(); server.send(200,"text/plain","ok");
}
void webSettings() {
  if (server.hasArg("contrast")) { S.contrast=constrain(server.arg("contrast").toInt(),0,255); oled.setContrast(S.contrast); }
  if (server.hasArg("speed"))    S.animSpeed=constrain(server.arg("speed").toInt(),1,5);
  if (server.hasArg("invert"))   { S.invertDisp=server.arg("invert")=="1"; oled.invertDisplay(S.invertDisp); }
  savePrefs(); server.send(200,"text/plain","ok");
}

// ── Boot ──────────────────────────────────────────────────────────────────────
void boot() {
  oled.clearDisplay();
  for (int s=2;s<=28;s+=3) {
    oled.clearDisplay(); oled.drawRoundRect(64-s,32-s/2,s*2,s,s/5+2,WHITE); oled.display(); delay(22);
  }
  for (int r=1;r<=12;r+=2) { oled.drawCircle(64,32,r,WHITE); oled.display(); delay(18); }
  oled.fillRect(82,16,4,4,WHITE); oled.display(); delay(200);
  const char* h="@beres.avi";
  for (int i=1;i<=(int)strlen(h);i++) {
    oled.fillRect(10,52,108,10,BLACK);
    oled.setTextColor(WHITE); oled.setTextSize(1); oled.setCursor(10,54);
    for (int j=0;j<i;j++) oled.print(h[j]);
    oled.display(); delay(70);
  }
  delay(500);
  // Show AP info
  oled.clearDisplay(); oled.setTextColor(WHITE); oled.setTextSize(1);
  oled.setCursor(0,0);  oled.print("Hotspot: " AP_SSID);
  oled.setCursor(0,12); oled.print("Pass:    " AP_PASS);
  oled.setCursor(0,26); oled.print("Then open browser:");
  oled.setCursor(0,38); oled.setTextSize(2); oled.print(AP_IP);
  oled.display(); delay(3000);
}

// ── Setup ─────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  pinMode(BTN_PIN, INPUT_PULLUP);
  randomSeed(analogRead(A0));

  Wire.begin(I2C_SDA, I2C_SCL);
  if (!oled.begin(OLED_ADDR, true)) { Serial.println("OLED not found!"); while(true) delay(1000); }

  loadPrefs();
  boot();

  // Start AP
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.println("AP: " + WiFi.softAPIP().toString());

  // Web routes
  server.on("/",        HTTP_GET,  webRoot);
  server.on("/qr",      HTTP_POST, webQR);
  server.on("/anim",    HTTP_POST, webAnim);
  server.on("/text",    HTTP_POST, webText);
  server.on("/mode",    HTTP_POST, webMode);
  server.on("/settings",HTTP_POST, webSettings);
  server.begin();

  // Apply saved settings
  oled.setContrast(S.contrast);
  oled.invertDisplay(S.invertDisp);

  generateQR();
  if (S.animIndex==1) resetBuild();
  if (S.animIndex==9) initMatrix();
  initStars();
}

// ── Loop ─────────────────────────────────────────────────────────────────────
void loop() {
  uint32_t t = millis();
  server.handleClient();
  handleButton();

  if (qrPending) {
    qrPending=false;
    oled.clearDisplay(); oled.setTextColor(WHITE); oled.setTextSize(1);
    oled.setCursor(18,28); oled.print("Generating QR..."); oled.display();
    generateQR(); resetBuild();
  }

  switch (S.dispMode) {
    case 0: // QR + animation
      switch (S.animIndex) {
        case 0: doStatic();  break;
        case 1: doBuild();   break;
        case 2: doCorners(); break;
        case 3: doScanner(); break;
        case 4: doPulse();   break;
        case 5: doGlitch();  break;
        case 6: doStars();   break;
        case 7: doWave();    break;
        case 8: doRadar();   break;
        case 9: doMatrix();  break;
      }
      break;
    case 1: doText(); break;
    case 2: doInfo(); break;
  }

  int32_t dt=millis()-t;
  if (dt<frameMs()) delay(frameMs()-dt);
}
