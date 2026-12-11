#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <objbase.h>
#include <initguid.h>
#include <wincodec.h>
#include <d2d1.h>
#include "fire.h"
#include "audio.h"

static const WCHAR title[]=L"Камин";
static int full=1,paused,mini,muted,vol=50,power=2;
static int hidden=1,menuOpen;
static ULONGLONG cursorTime;
static RECT lastWindow;
static ID2D1Factory *factory;
static ID2D1HwndRenderTarget *target;
static ID2D1Bitmap *pixels;
static int targetW,targetH;
static int fallback;
static HANDLE soundThread,finishAudio;
static volatile LONG loudness,fireLevel,burstFlag,hasAudio;

/* One read-only resource, no temporary files. */
static BOOL background(HINSTANCE instance){
 HRSRC r=FindResourceW(instance,MAKEINTRESOURCEW(21),RT_RCDATA);
 if(!r)return FALSE;
 DWORD bytes=SizeofResource(instance,r);
 BYTE *data=LockResource(LoadResource(instance,r));
 if(!data||!bytes)return FALSE;
 IWICImagingFactory *fac=NULL;
 IWICStream *stream=NULL;
 IWICBitmapDecoder *decoder=NULL;
 IWICBitmapFrameDecode *pic=NULL;
 IWICBitmapSource *bitmap=NULL;
 HRESULT hr=CoCreateInstance(&CLSID_WICImagingFactory,NULL,CLSCTX_INPROC_SERVER,
                             &IID_IWICImagingFactory,(void**)&fac);
 if(SUCCEEDED(hr))hr=IWICImagingFactory_CreateStream(fac,&stream);
 if(SUCCEEDED(hr))hr=IWICStream_InitializeFromMemory(stream,data,bytes);
 if(SUCCEEDED(hr))hr=IWICImagingFactory_CreateDecoderFromStream(fac,(IStream *)stream,
                                   NULL,WICDecodeMetadataCacheOnLoad,&decoder);
 if(SUCCEEDED(hr))hr=IWICBitmapDecoder_GetFrame(decoder,0,&pic);
 if(SUCCEEDED(hr))hr=WICConvertBitmapSource(&GUID_WICPixelFormat32bppBGR,
                                            (IWICBitmapSource *)pic,&bitmap);
 UINT w=0,h=0;
 if(SUCCEEDED(hr))hr=IWICBitmapSource_GetSize(bitmap,&w,&h);
 if(SUCCEEDED(hr)&&(w!=W||h!=H))hr=E_FAIL;
 if(SUCCEEDED(hr))hr=IWICBitmapSource_CopyPixels(bitmap,NULL,W*4,sizeof(base),(BYTE*)base);
 if(bitmap)IWICBitmapSource_Release(bitmap);
 if(pic)IWICBitmapFrameDecode_Release(pic);
 if(decoder)IWICBitmapDecoder_Release(decoder);
 if(stream)IWICStream_Release(stream);
 if(fac)IWICImagingFactory_Release(fac);
 return SUCCEEDED(hr);
}

static void setSound(void){
 InterlockedExchange(&loudness,(paused||mini||muted)?0:vol);
}

static DWORD WINAPI play(LPVOID unused){
 (void)unused;
 enum { Q=5, SAMPLES=882 };
 static int16_t block[Q][SAMPLES*2];
 HANDLE wake=CreateEventW(NULL,FALSE,FALSE,NULL);
 if(!wake)return 1;
 WAVEFORMATEX format={WAVE_FORMAT_PCM,2,RATE,4*RATE,4,16,0};
 HWAVEOUT output=NULL;
 WAVEHDR hdr[Q]={0};
 int prepared=0;
 if(waveOutOpen(&output,WAVE_MAPPER,&format,(DWORD_PTR)wake,0,CALLBACK_EVENT)
       !=MMSYSERR_NOERROR)goto done;
 for(int i=0;i<Q;i++){
  hdr[i].lpData=(LPSTR)block[i];
  hdr[i].dwBufferLength=sizeof(block[i]);
  if(waveOutPrepareHeader(output,&hdr[i],sizeof(WAVEHDR))!=MMSYSERR_NOERROR)goto done;
  prepared++;
 }
 InterlockedExchange(&hasAudio,1);
 HANDLE events[2]={finishAudio,wake};
 int at=0;
 for(;;){
  for(int n=0;n<Q&&!(hdr[at].dwFlags&WHDR_INQUEUE);n++){
   LONG amp=InterlockedCompareExchange(&loudness,0,0);
   float level=InterlockedCompareExchange(&fireLevel,0,0)*.001f;
   int pop=InterlockedExchange(&burstFlag,0);
   if(!amp&&audioGain<.00002f)memset(block[at],0,sizeof(block[at]));
   else synth(block[at],SAMPLES,amp*.01f,level,pop);
   if(waveOutWrite(output,&hdr[at],sizeof(WAVEHDR))!=MMSYSERR_NOERROR)goto done;
   at=(at+1)%Q;
  }
  DWORD z=WaitForMultipleObjects(2,events,FALSE,150);
  if(z==WAIT_OBJECT_0||z==WAIT_FAILED)break;
 }
done:
 InterlockedExchange(&hasAudio,0);
 if(output){
  waveOutReset(output);
  for(int i=0;i<prepared;i++)waveOutUnprepareHeader(output,&hdr[i],sizeof(WAVEHDR));
  waveOutClose(output);
 }
 CloseHandle(wake);
 return 0;
}
static void freeDisplay(void){
 if(pixels){ID2D1Bitmap_Release(pixels);pixels=NULL;}
 if(target){ID2D1HwndRenderTarget_Release(target);target=NULL;}
}
static HRESULT display(HWND win,int w,int h,const D2D1_RECT_F *area){
 if(!factory||fallback)return E_FAIL;
 HRESULT hr=S_OK;
 D2D1_SIZE_U size={(UINT32)w,(UINT32)h};
 if(!target){
  D2D1_RENDER_TARGET_PROPERTIES props={0};
  props.pixelFormat.format=DXGI_FORMAT_B8G8R8A8_UNORM;
  props.pixelFormat.alphaMode=D2D1_ALPHA_MODE_IGNORE;
  props.dpiX=96; props.dpiY=96;
  D2D1_HWND_RENDER_TARGET_PROPERTIES hp={win,size,D2D1_PRESENT_OPTIONS_NONE};
  hr=ID2D1Factory_CreateHwndRenderTarget(factory,&props,&hp,&target);
  if(FAILED(hr))return hr;
  D2D1_SIZE_U tex={W,H};
  D2D1_BITMAP_PROPERTIES bp={{DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE},96,96};
  hr=ID2D1HwndRenderTarget_CreateBitmap(target,tex,NULL,0,&bp,&pixels);
  if(FAILED(hr))return hr;
 }else if(w!=targetW||h!=targetH){
  hr=ID2D1HwndRenderTarget_Resize(target,&size);
  if(FAILED(hr))return hr;
 }
 targetW=w;targetH=h;
 hr=ID2D1Bitmap_CopyFromMemory(pixels,NULL,screen,W*4);
 if(FAILED(hr))return hr;
 D2D1_RECT_F dst={0,0,(float)w,(float)h};
 ID2D1HwndRenderTarget_BeginDraw(target);
 ID2D1HwndRenderTarget_DrawBitmap(target,pixels,&dst,1.0f,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,area);
 return ID2D1HwndRenderTarget_EndDraw(target,NULL,NULL);
}
static void present(HWND win,HDC dc){
 RECT rect;
 GetClientRect(win,&rect);
 int w=rect.right,h=rect.bottom;
 if(w<=0||h<=0)return;
 /* Fill the screen while preserving the aspect ratio. Keep the coals
    in view on ultrawide displays by biasing the crop downwards. */
 float sw=fminf(W,H*(float)w/h),sh=fminf(H,W*(float)h/w);
 float x=(W-sw)*.5f,y=(H-sh)*.73f;
 D2D1_RECT_F crop={x,y,x+sw,y+sh};
 HRESULT hr=display(win,w,h,&crop);
 if(SUCCEEDED(hr))return;
 freeDisplay();
 if(hr!=(HRESULT)D2DERR_RECREATE_TARGET)fallback=1;
 BITMAPINFO bi={0};
 bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
 bi.bmiHeader.biWidth=W;bi.bmiHeader.biHeight=-H;
 bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;
 bi.bmiHeader.biCompression=BI_RGB;
 SetStretchBltMode(dc,HALFTONE);
 SetBrushOrgEx(dc,0,0,NULL);
 int sx=(int)(x+.5f),sy=(int)(y+.5f);
 int dx=(int)(sw+.5f),dy=(int)(sh+.5f);
 if(sx+dx>W)dx=W-sx;
 if(sy+dy>H)dy=H-sy;
 StretchDIBits(dc,0,0,w,h,sx,H-sy-dy,dx,dy,screen,&bi,DIB_RGB_COLORS,SRCCOPY);
}

static RECT monitorBox(HWND win){
 MONITORINFO info={0};info.cbSize=sizeof(info);
 HMONITOR monitor=MonitorFromWindow(win,MONITOR_DEFAULTTOPRIMARY);
 GetMonitorInfoW(monitor,&info);
 return info.rcMonitor;
}
static void applyBox(HWND win,RECT r){
 SetWindowPos(win,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,
              SWP_FRAMECHANGED|SWP_NOOWNERZORDER);
}
static void pointer(int hide){
 hidden=hide;
 cursorTime=GetTickCount64();
 SetCursor(hide?NULL:LoadCursorW(NULL,IDC_ARROW));
}
static void playback(HWND win){
 setSound();
 int active=!mini&&!paused&&GetForegroundWindow()==win;
 SetThreadExecutionState(ES_CONTINUOUS|(active?ES_DISPLAY_REQUIRED:0));
}
static void flip(HWND win){
 if(!full){
  if(IsZoomed(win))ShowWindow(win,SW_RESTORE);
  GetWindowRect(win,&lastWindow);
  full=1;
  SetWindowLongPtrW(win,GWL_STYLE,WS_POPUP|WS_VISIBLE);
  applyBox(win,monitorBox(win));
 }else{
  full=0;
  SetWindowLongPtrW(win,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE);
  if(!MonitorFromRect(&lastWindow,MONITOR_DEFAULTTONULL)){
   RECT r=monitorBox(win);
   int w=(r.right-r.left)/6,h=(r.bottom-r.top)/6;
   lastWindow=(RECT){r.left+w,r.top+h,r.right-w,r.bottom-h};
  }
  applyBox(win,lastWindow);
 }
 pointer(0);
 InvalidateRect(win,NULL,FALSE);
}

static void command(HWND win,UINT id){
 switch(id){
 case VK_ESCAPE:DestroyWindow(win);return;
 case VK_F11:flip(win);return;
 case VK_SPACE:paused=!paused;break;
 case 'M':
  if(!vol){vol=50;muted=0;}
  else muted=!muted;
  break;
 case VK_UP:vol=vol>=95?100:vol+5;muted=0;break;
 case VK_DOWN:vol=vol<=5?0:vol-5;muted=0;break;
 case VK_LEFT:if(power>0)--power;break;
 case VK_RIGHT:if(power<4)++power;break;
 default:return;
 }
 static const float levels[]={.57f,.79f,1.012f,1.15f,1.31f};
 heat=levels[power];
 playback(win);
}
static void options(HWND win,POINT pt){
 HMENU m=CreatePopupMenu();
 if(!m)return;
 menuOpen=1;pointer(0);
 WCHAR s[96];
 UINT noSound=hasAudio?0:MF_GRAYED;
 AppendMenuW(m,MF_STRING,VK_SPACE,paused?L"Продолжить\tПробел":L"Пауза\tПробел");
 AppendMenuW(m,MF_STRING,VK_F11,full?L"В окне\tF11":L"На весь экран\tF11");
 AppendMenuW(m,MF_SEPARATOR,0,NULL);
 if(hasAudio)swprintf(s,96,L"Звук  ·  %d %%\tM",muted?0:vol);
 else wcscpy(s,L"Звук недоступен");
 AppendMenuW(m,MF_STRING|noSound|((!muted&&vol&&hasAudio)?MF_CHECKED:0),'M',s);
 AppendMenuW(m,MF_STRING|noSound|(vol>=100&&!muted?MF_GRAYED:0),VK_UP,L"Громче\t↑");
 AppendMenuW(m,MF_STRING|noSound|(!vol||muted?MF_GRAYED:0),VK_DOWN,L"Тише\t↓");
 AppendMenuW(m,MF_SEPARATOR,0,NULL);
 AppendMenuW(m,MF_STRING|(power>=4?MF_GRAYED:0),VK_RIGHT,L"Прибавить огонь\t→");
 AppendMenuW(m,MF_STRING|(!power?MF_GRAYED:0),VK_LEFT,L"Убавить огонь\t←");
 AppendMenuW(m,MF_SEPARATOR,0,NULL);
 AppendMenuW(m,MF_STRING,VK_ESCAPE,L"Выход\tEsc");
 int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,pt.x,pt.y,0,win,NULL);
 DestroyMenu(m);
 menuOpen=0;cursorTime=GetTickCount64();
 if(id>0)command(win,(UINT)id);
}

static LRESULT CALLBACK windowProc(HWND win,UINT msg,WPARAM wp,LPARAM lp){
 switch(msg){
 case WM_ERASEBKGND:return 1;
 case WM_PAINT:{
  PAINTSTRUCT ps;
  HDC dc=BeginPaint(win,&ps);
  if(!mini)present(win,dc);
  EndPaint(win,&ps);return 0;
 }
 case WM_SIZE:
  mini=(wp==SIZE_MINIMIZED);
  playback(win);
  InvalidateRect(win,NULL,FALSE);return 0;
 case WM_ACTIVATE:
  if(LOWORD(wp)==WA_INACTIVE)SetThreadExecutionState(ES_CONTINUOUS);
  else playback(win);
  break;
 case WM_DISPLAYCHANGE:
  if(full&&!mini)applyBox(win,monitorBox(win));
  freeDisplay(); fallback=0;
  InvalidateRect(win,NULL,FALSE);return 0;
 case WM_DPICHANGED:applyBox(win,full?monitorBox(win):*(RECT*)lp);return 0;
 case WM_GETMINMAXINFO:
  if(!full)((MINMAXINFO*)lp)->ptMinTrackSize=(POINT){340,240};
  return 0;
 case WM_KEYDOWN:
  if((lp&(1L<<30))&&(wp==VK_SPACE||wp=='M'||wp==VK_F11))return 0;
  command(win,(UINT)wp);return 0;
 case WM_SYSKEYDOWN:if(wp==VK_RETURN){if(!(lp&(1L<<30)))flip(win);return 0;}break;
 case WM_LBUTTONDBLCLK:flip(win);return 0;
 case WM_CONTEXTMENU:{
  POINT pt={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
  if(pt.x==-1&&pt.y==-1)GetCursorPos(&pt);
  options(win,pt);return 0;
 }
 case WM_MOUSEWHEEL:
  command(win,GET_WHEEL_DELTA_WPARAM(wp)>0?VK_UP:VK_DOWN);return 0;
 case WM_SETCURSOR:
  if(LOWORD(lp)==HTCLIENT){SetCursor(hidden?NULL:LoadCursorW(NULL,IDC_ARROW));return TRUE;}
  break;
 case WM_MOUSEMOVE:{
  static POINT prev={-100,-100};
  POINT p={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
  if(prev.x!=p.x||prev.y!=p.y){pointer(0);prev=p;}
  return 0;
 }
 case WM_DESTROY:
  SetThreadExecutionState(ES_CONTINUOUS);
  PostQuitMessage(0);return 0;
 }
 return DefWindowProcW(win,msg,wp,lp);
}
static double now(void){
 static LARGE_INTEGER freq;
 LARGE_INTEGER n;
 if(!freq.QuadPart)QueryPerformanceFrequency(&freq);
 QueryPerformanceCounter(&n);
 return (double)n.QuadPart/freq.QuadPart;
}
static void run(HWND win){
 double deadline=now();
 for(;;){
  MSG msg;
  while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)){
   if(msg.message==WM_QUIT)return;
   TranslateMessage(&msg);DispatchMessageW(&msg);
  }
  if(!hidden&&!menuOpen&&!mini&&GetTickCount64()-cursorTime>1700){
   POINT p;GetCursorPos(&p);
   RECT client;GetClientRect(win,&client);
   if(WindowFromPoint(p)==win&&ScreenToClient(win,&p)&&PtInRect(&client,p))pointer(1);
  }
  double current=now();
  if(mini||paused){
   deadline=current;
   MsgWaitForMultipleObjectsEx(0,NULL,220,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
   continue;
  }
  if(current>=deadline){
   deadline+=1./FPS;
   if(deadline<current-.025)deadline=current+1./FPS;
   step();render();
   InterlockedExchange(&fireLevel,(LONG)(1000*side));
   if(flare)InterlockedExchange(&burstFlag,1);
   InvalidateRect(win,NULL,FALSE);
   UpdateWindow(win);
  }
  double ms=(deadline-now())*1000;
  if(ms>0)MsgWaitForMultipleObjectsEx(0,NULL,(DWORD)ceil(ms),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
 }
}

int WINAPI wWinMain(HINSTANCE app,HINSTANCE previous,PWSTR args,int show){
 (void)previous;(void)args;(void)show;
 if(FAILED(CoInitializeEx(NULL,COINIT_APARTMENTTHREADED)))return 1;
 if(!background(app)){
  MessageBoxW(NULL,L"Не удалось загрузить изображение камина.",title,MB_OK|MB_ICONERROR);
  CoUninitialize();return 1;
 }
 D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,&IID_ID2D1Factory,NULL,(void**)&factory);
 init_fire();palette();
 for(int i=0;i<46;i++)step();
 render();
 soundSeed^=(uint32_t)GetTickCount64();
 if(!soundSeed)soundSeed=130029;
 WNDCLASSEXW wc={0};
 wc.cbSize=sizeof(wc);wc.style=CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW;
 wc.hInstance=app;wc.lpszClassName=L"Kamin.Window";wc.lpfnWndProc=windowProc;
 wc.hIcon=LoadIconW(app,MAKEINTRESOURCEW(1));wc.hCursor=LoadCursorW(NULL,IDC_ARROW);
 wc.hIconSm=LoadImageW(app,MAKEINTRESOURCEW(1),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),
                      GetSystemMetrics(SM_CYSMICON),LR_SHARED);
 if(!RegisterClassExW(&wc))return 1;
 RECT r=monitorBox(NULL);
 int w=r.right-r.left,h=r.bottom-r.top;
 lastWindow=(RECT){r.left+w/7,r.top+h/7,r.right-w/7,r.bottom-h/7};
 HWND win=CreateWindowExW(WS_EX_APPWINDOW,wc.lpszClassName,title,WS_POPUP,
                            r.left,r.top,w,h,NULL,NULL,app,NULL);
 if(!win)return 1;
 ShowWindow(win,SW_SHOW);
 UpdateWindow(win);
 pointer(1); playback(win);
 finishAudio=CreateEventW(NULL,TRUE,FALSE,NULL);
 if(finishAudio)soundThread=CreateThread(NULL,0,play,NULL,0,NULL);
 timeBeginPeriod(1);
 run(win);
 timeEndPeriod(1);
 if(soundThread){
  SetEvent(finishAudio);
  WaitForSingleObject(soundThread,2000);
  CloseHandle(soundThread);
 }
 if(finishAudio)CloseHandle(finishAudio);
 freeDisplay();
 if(factory)ID2D1Factory_Release(factory);
 CoUninitialize();
 return 0;
}
