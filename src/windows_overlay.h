#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace mpe {
// Keep our pixels separate from the host's client DC. REAPER can restore
// strips under its moving playhead without sending another WM_PAINT.
class WindowsOverlay {
 friend struct OverlayTest;
 HWND child=nullptr;
 HDC dc=nullptr;
 HBITMAP bitmap=nullptr;
 HGDIOBJ original=nullptr;
 void* pixels=nullptr;
 SIZE size{};

 void releaseBuffer() {
  if(original)SelectObject(dc,original);
  if(bitmap)DeleteObject(bitmap);
  if(dc)DeleteDC(dc);
  original=nullptr;bitmap=nullptr;dc=nullptr;pixels=nullptr;size={};
 }
 bool resize(int width,int height) {
  if(size.cx==width && size.cy==height)return true;
  releaseBuffer();
  BITMAPINFO info{};
  info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth=width;
  info.bmiHeader.biHeight=-height;
  info.bmiHeader.biPlanes=1;
  info.bmiHeader.biBitCount=32;
  info.bmiHeader.biCompression=BI_RGB;
  dc=CreateCompatibleDC(nullptr);
  if(!dc)return false;
  bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
  if(!bitmap || !pixels)return false;
  original=SelectObject(dc,bitmap);
  if(!original)return false;
  size={width,height};
  return true;
 }
public:
 WindowsOverlay()=default;
 WindowsOverlay(const WindowsOverlay&)=delete;
 WindowsOverlay& operator=(const WindowsOverlay&)=delete;
 ~WindowsOverlay(){reset();}
 void reset() {
  if(child && IsWindow(child))DestroyWindow(child);
  child=nullptr;
  releaseBuffer();
 }
 template<class Draw>
 bool present(HWND piano,int width,int height,Draw draw) {
  if(width<=0 || height<=0){reset();return true;}
  if(!child) {
   // A disabled, click-through child follows the piano roll when docked.
   // Input and keyboard focus stay with REAPER's existing window.
   child=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_NOPARENTNOTIFY,
     L"STATIC",L"",WS_CHILD|WS_DISABLED,0,0,width,height,piano,nullptr,GetModuleHandleW(nullptr),nullptr);
   if(!child)return false;
  }
  if(!resize(width,height))return false;
  {
   Gdiplus::Bitmap surface(width,height,width*4,PixelFormat32bppPARGB,static_cast<BYTE*>(pixels));
   if(surface.GetLastStatus()!=Gdiplus::Ok)return false;
   Gdiplus::Graphics graphics(&surface);
   if(graphics.Clear(Gdiplus::Color(0,0,0,0))!=Gdiplus::Ok)return false;
   draw(graphics);
  }
  POINT origin{};
  BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
  if(!UpdateLayeredWindow(child,nullptr,nullptr,&size,dc,&origin,0,&blend,ULW_ALPHA))return false;
  return SetWindowPos(child,HWND_TOP,0,0,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW)!=FALSE;
 }
};
}
