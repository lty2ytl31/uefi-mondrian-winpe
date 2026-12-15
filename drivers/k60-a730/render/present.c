// SPDX-License-Identifier: GPL-2.0-only
// On-demand screen test for the private K60 KMDF R2D path. The window
// always presents through GDI. Only independently verified jobs count.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <windowsx.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include "../ib_wire.h"
#include "../install/status.h"

typedef int (*encode_fn)(struct k60_ib *,uint32_t,uint32_t,const struct k60_fill *,unsigned);
typedef int (*submit_fn)(HANDLE,const struct k60_ib *,struct k60_pixels *);
static HANDLE dev=INVALID_HANDLE_VALUE;
static HMODULE icd;
static encode_fn encode;
static submit_fn submit;
static struct k60_ib ib;
static struct k60_pixels pixels;
static struct k60_status status;
static uint32_t last_fence,bgra[128*128];
static WCHAR detail[120],count_line[96];
static const WCHAR *reason=L"未找到 K60 GPU 驱动接口";
static int ready,verified,unit;
static RECT area,dismiss,toggle;
static int large,have_status,have_diag,have_extra;
static struct k60_diag diag;
struct point {DWORD id; int live; POINT p;};
static struct point points[10];
static uint32_t color(unsigned i)
{
    static const uint32_t palette[]={0xffbad84b,0xff5197ff,0xfff5a58a,0xffd376fa,0xff80dfff};
    return palette[i%5];
}
static int query(void)
{
    have_status=have_diag=have_extra=0;detail[0]=0;
    DWORD n=0;
    if (!DeviceIoControl(dev,K60_STATUS_IOCTL,NULL,0,&status,sizeof(status),&n,NULL) ||
        n!=sizeof(status) || status.abi!=K60_ABI || status.model!=K60_MODEL) {
        reason=L"驱动状态读取失败";return 0;
    }
    have_status=1;diag=(struct k60_diag){0};
    DWORD dn=0;
    BOOL extended=DeviceIoControl(dev,K60_DIAG_IOCTL,NULL,0,&diag,sizeof(diag),&dn,NULL)
                  && dn==sizeof(diag);
    if ((extended || (DeviceIoControl(dev,K60_DIAG_IOCTL,NULL,0,&diag,K60_DIAG_V1_BYTES,&dn,NULL)
        && dn==K60_DIAG_V1_BYTES)) && diag.abi==K60_ABI) {
        have_diag=1;have_extra=extended && diag.window==4;
        swprintf(detail,120,L"M%u/I%u P%u E%u 0x%08X | R%u/%u CP%u W%u:0x%X=0x%08X",
            status.memory_count,status.irq_count,status.phase,status.fault,status.start_status,
            diag.rail_step,diag.rail_fault,diag.clock_phase,diag.window,diag.reg,diag.observed);
        if (extended && diag.window==4)
            swprintf(detail,120,L"P%u E%u W4:%X=%X  CR0=%08X ID0=%08X F=%X V=%u",
                status.phase,status.fault,diag.reg,diag.observed,diag.scr0,diag.id0,
                diag.global_fault,diag.verified);
    } else {
        swprintf(detail,120,L"MMIO %u  /  IRQ %u      阶段 %u      错误 %u      0x%08X",
            status.memory_count,status.irq_count,status.phase,status.fault,status.start_status);
    }
    if (status.state==K60_RESOURCES) reason=L"固件资源不足或不匹配";
    else if (status.state==K60_TABLE) reason=L"缺少有效的 OEM7 电源表";
    else if (status.state==K60_NO_OWNER) reason=L"缺少板级电源和复位服务";
    else if (status.state==K60_REFUSED) reason=L"未获得独占资源";
    else if (status.state==K60_QUARANTINE) reason=L"GPU 已隔离";
    else reason=L"尚未完成上电与首帧自检";
    if (status.state==K60_FAILED && status.phase==2 && status.fault==5 &&
        diag.abi==K60_ABI) {
        if (diag.window==3 && diag.reg==0x20401) reason=L"GCC 配置总线时钟未使能";
        else if (diag.window==1 && diag.reg==0x101) reason=L"RSCC 时序控制器忙";
        else if (!diag.window) switch (diag.reg) {
            case 0x26417: reason=L"GPUCC 状态位 31 已置位"; break;
            case 0x1f800: reason=L"CM3 复位值不为 1"; break;
            case 0x1f980: reason=L"HFI 接口已激活"; break;
            case 0x1f8d0: reason=L"GX 未处于断电状态"; break;
        }
    }
    if (status.state==K60_FAILED && status.phase==3 && status.fault==6)
        reason=diag.window!=4 ? L"时钟检查通过，DMA 未接通" :
            diag.reg==9 && !diag.observed ? L"SMMU 预检通过，DMA 保持关闭" :
            L"SMMU 预检未通过，DMA 保持关闭";
    if (status.state==K60_FAILED && have_diag && diag.window==4 &&
        (diag.reg&0xf0000000u)==0x10000000u)
        reason=L"SMMU 故障，已停止提交";
    return status.state==K60_INITIALIZED && status.passed_fence==1 && status.accepted==5 &&
        !status.start_status && !status.missing && !status.fault && !status.rail_fault &&
        status.memory_count==7 && status.irq_count==3 && status.prepared==1;
}
static void open_gpu(void)
{
    GUID guid=K60_INTERFACE;
    WCHAR path[1024]={0};
    if (CM_Get_Device_Interface_ListW(&guid,NULL,path,1024,CM_GET_DEVICE_INTERFACE_LIST_PRESENT) ||
        !*path || path[1023] || wcslen(path)>=1023 || path[wcslen(path)+1]) return;
    dev=CreateFileW(path,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                     NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (dev==INVALID_HANDLE_VALUE || !query()) return;
    reason=L"Turnip 扩展不可用";
    if (!GetModuleFileNameW(NULL,path,1024) || path[1023] || wcslen(path)>980 || !wcsrchr(path,L'\\'))
        return;
    wcscpy(wcsrchr(path,L'\\')+1,L"vulkan_freedreno.dll");
    icd=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!icd) return;
    encode=(encode_fn)GetProcAddress(icd,"K60EncodeR2D");
    submit=(submit_fn)GetProcAddress(icd,"K60SubmitPM4");
    ready=encode && submit;
    if (ready) reason=L"点击画布验证 GPU 回读";
}
static int render(const struct k60_fill *draw,unsigned n)
{
    if (!ready || !query()) return 0;
    reason=L"命令提交或栅栏验证失败";
    if (!encode(&ib,128,128,draw,n) || !submit(dev,&ib,&pixels) ||
        pixels.abi!=K60_IB_ABI || pixels.width!=128 || pixels.height!=128 ||
        pixels.fence<=last_fence) return 0;
    reason=L"GPU 回读与触点不一致";
    for (unsigned y=0;y<128;y++) for (unsigned x=0;x<128;x++) {
        uint32_t want=draw[0].rgba;
        for (unsigned k=1;k<n;k++)
            if (x-draw[k].x<draw[k].w && y-draw[k].y<draw[k].h) want=draw[k].rgba;
        uint32_t c=pixels.rgba[y*128+x];
        if (want!=c) return 0;
        bgra[y*128+x]=((c&255)<<16)|(c&0xff00)|((c>>16)&255);
    }
    if (!query()) return 0;
    last_fence=pixels.fence;
    return 1;
}
static int changed;
static void scene(void)
{
    struct k60_fill draws[11]={{0,0,128,128,0xff302112}};
    unsigned n=1;
    LONG w=area.right-area.left,h=area.bottom-area.top;
    for (unsigned i=0;i<10;i++) {
        if (!points[i].live || !PtInRect(&area,points[i].p)) continue;
        unsigned x=(points[i].p.x-area.left)*128/w,y=(points[i].p.y-area.top)*128/h;
        unsigned l=x>4?x-4:0,t=y>4?y-4:0;
        draws[n++]=(struct k60_fill){l,t,min(128u,x+5)-l,min(128u,y+5)-t,color(i)};
    }
    if (ready && n>1) { verified=render(draws,n); if (!verified) {ready=0;large=1;} }
    else verified=0;
    swprintf(count_line,96,L"当前触点  %u     已验证栅栏  %u",n-1,last_fence);
    changed=0;
}
static void fill(HDC dc,RECT rc,COLORREF c)
{
    HBRUSH brush=CreateSolidBrush(c);FillRect(dc,&rc,brush);DeleteObject(brush);
}
static void label(HDC dc,int x,int y,int size,COLORREF c,const WCHAR *s)
{
    HFONT font=CreateFontW(-size,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,
                            ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
    HGDIOBJ old=SelectObject(dc,font);
    SetTextColor(dc,c);TextOutW(dc,x,y,s,lstrlenW(s));
    SelectObject(dc,old);DeleteObject(font);
}
// Measure actual glyphs, including CJK fallback, before drawing a single line.
static void fit(HDC dc,RECT box,int limit,COLORREF ink,const WCHAR *line)
{
    int w=box.right-box.left,h=box.bottom-box.top;
    if (w<=0 || h<=0 || !*line) return;
    for (int size=min(limit,h);size>0;) {
        HFONT f=CreateFontW(-size,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,0,0,
                            ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
        if (!f) return;
        HGDIOBJ old=SelectObject(dc,f);
        SIZE extent={0};
        BOOL ok=GetTextExtentPoint32W(dc,line,lstrlenW(line),&extent);
        int fits=ok && extent.cx<=w && extent.cy<=h;
        if (fits) {
            SetTextColor(dc,ink);
            DrawTextW(dc,line,-1,&box,DT_SINGLELINE|DT_VCENTER|DT_CENTER|DT_NOPREFIX);
        }
        SelectObject(dc,old);DeleteObject(f);
        if (!ok || fits) return;
        size=min(size-1,min(MulDiv(size,w,max(1,extent.cx)),MulDiv(size,h,max(1,extent.cy))));
    }
}
static void report(HDC dc,RECT r)
{
    WCHAR lines[10][80]={{0}};
    int n=0;
    if (have_status) {
        swprintf(lines[n++],80,L"P%u    E%u    M%u / I%u",status.phase,status.fault,
                 status.memory_count,status.irq_count);
        swprintf(lines[n++],80,L"0x%08X",status.start_status);
    }
    if (have_diag) {
        swprintf(lines[n++],80,L"R%u / %u    CP%u",diag.rail_step,diag.rail_fault,diag.clock_phase);
        swprintf(lines[n++],80,L"W%u : 0x%X",diag.window,diag.reg);
        swprintf(lines[n++],80,L"= 0x%08X",diag.observed);
    }
    if (have_extra) {
        swprintf(lines[n++],80,L"CR0   %08X",diag.scr0);
        swprintf(lines[n++],80,L"ID0    %08X",diag.id0);
        swprintf(lines[n++],80,L"F  %08X   V %u",diag.global_fault,diag.verified);
    }
    int y=4*unit,step=(r.bottom-y-2*unit)/(n+1);
    fit(dc,(RECT){unit,y,r.right-unit,y+step},unit*2,RGB(255,204,101),
        verified?L"二维回读通过":reason);
    for (int i=0;i<n;i++) {
        y+=step;
        RECT row={unit,y,r.right-unit,y+step};
        if (!(i&1)) fill(dc,row,RGB(18,37,55));
        fit(dc,row,step*4/5,i==3||i==4?RGB(90,255,214):RGB(255,255,255),lines[i]);
    }
}
static void buttons(HDC dc)
{
    fill(dc,toggle,RGB(24,87,100));fill(dc,dismiss,RGB(34,61,79));
    fit(dc,toggle,unit,RGB(255,255,255),large?L"返回画布":L"放大诊断");
    fit(dc,dismiss,unit,RGB(255,255,255),L"关闭");
}
static int flip(HWND w,POINT p)
{
    if (!PtInRect(&toggle,p)) return 0;
    large=!large;
    ZeroMemory(points,sizeof(points));changed=1;
    InvalidateRect(w,NULL,FALSE);
    return 1;
}
static void paint(HWND win)
{
    PAINTSTRUCT ps;
    HDC screen=BeginPaint(win,&ps);
    RECT r;GetClientRect(win,&r);
    HDC dc=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,r.right,r.bottom);
    HGDIOBJ old=SelectObject(dc,bmp);
    SetBkMode(dc,TRANSPARENT);
    fill(dc,r,RGB(8,20,34));
    buttons(dc);
    if (large) {
        fit(dc,(RECT){unit,unit,toggle.left-unit,3*unit},unit*3/2,RGB(255,255,255),L"K60  GPU 诊断");
        report(dc,r);
        goto present;
    }
    fill(dc,area,RGB(18,33,48));
    label(dc,2*unit,unit,unit*3/2,RGB(240,249,255),L"K60    触控与图形");

    label(dc,2*unit,3*unit,unit,RGB(79,222,193),count_line);
    if (verified) {
        BITMAPINFO bi={0};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=128;bi.bmiHeader.biHeight=-128;bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32;
        LONG out=StretchDIBits(dc,area.left,area.top,area.right-area.left,area.bottom-area.top,
                              0,0,128,128,bgra,&bi,DIB_RGB_COLORS,SRCCOPY);
        if (!out || out==-1) {verified=ready=0;reason=L"窗口显示失败";}
    }
    if (!verified) {
        for (unsigned i=0;i<10;i++) if (points[i].live && PtInRect(&area,points[i].p)) {
            int x=points[i].p.x,y=points[i].p.y;
            fill(dc,(RECT){x-unit,y-unit,x+unit,y+unit},color(i)&0xffffff);
        }
    }
    label(dc,2*unit,area.bottom+unit,unit,verified?RGB(79,222,193):RGB(255,196,108),
        verified?L"Adreno 730  ·  二维回读通过":L"GDI  ·  未验证硬件绘制");
    label(dc,2*unit,area.bottom+unit*5/2,unit,RGB(231,241,249),
        verified?L"窗口由 GDI 显示":reason);
    label(dc,2*unit,area.bottom+4*unit,unit/2,RGB(157,185,207),detail);
present:
    BitBlt(screen,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
    EndPaint(win,&ps);
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM a,LPARAM b)
{
    switch(msg) {
    case WM_SIZE: {
        int x=LOWORD(b),y=HIWORD(b);
        unit=max(12,min(x,y)/30);
        area=(RECT){2*unit,5*unit,x-2*unit,y-6*unit};
        dismiss=(RECT){x-6*unit,unit,x-2*unit,3*unit};
        toggle=(RECT){x-13*unit,unit,x-7*unit,3*unit};
        changed=1;InvalidateRect(w,NULL,FALSE);return 0;
    }
    case WM_DISPLAYCHANGE:
        SetWindowPos(w,NULL,0,0,GetSystemMetrics(0),GetSystemMetrics(1),SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    case WM_TOUCH: {
        TOUCHINPUT data[10]; unsigned n=LOWORD(a);
        if (n && n<=10 && GetTouchInputInfo((HTOUCHINPUT)b,n,data,sizeof(*data))) {
            for (unsigned k=0;k<n;k++) {
                TOUCHINPUT *t=&data[k];POINT p={t->x/100,t->y/100};ScreenToClient(w,&p);
                if ((t->dwFlags&TOUCHEVENTF_DOWN) && PtInRect(&dismiss,p)) PostMessageW(w,WM_CLOSE,0,0);
                if ((t->dwFlags&TOUCHEVENTF_DOWN) && flip(w,p)) continue;
                if (large || PtInRect(&toggle,p)) continue;
                unsigned i=0;
                while (i<10 && (!points[i].live || points[i].id!=t->dwID)) i++;
                if (i==10) for (i=0;i<10 && points[i].live;i++) {}
                if (i<10) points[i]=(struct point){t->dwID,!(t->dwFlags&TOUCHEVENTF_UP),p};
            }
            changed=1;
        }
        CloseTouchInputHandle((HTOUCHINPUT)b);return 0;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE: {
        if ((GetMessageExtraInfo()&0xffffff00u)==0xff515700u) return 0;
        if (msg==WM_MOUSEMOVE && !(a&MK_LBUTTON)) return 0;
        POINT p={GET_X_LPARAM(b),GET_Y_LPARAM(b)};
        if (msg==WM_LBUTTONDOWN && PtInRect(&dismiss,p)) {DestroyWindow(w);return 0;}
        if (msg==WM_LBUTTONDOWN && flip(w,p)) return 0;
        if (large) return 0;
        if (msg==WM_LBUTTONDOWN) SetCapture(w);
        if (msg==WM_LBUTTONUP) ReleaseCapture();
        points[0]=(struct point){0,msg!=WM_LBUTTONUP,p};changed=1;
        if (msg==WM_LBUTTONDOWN) {scene();InvalidateRect(w,NULL,FALSE);UpdateWindow(w);}
        return 0;
    }
    case WM_TIMER: if (changed) {scene();InvalidateRect(w,NULL,FALSE);}return 0;
    case WM_PAINT: paint(w);return 0;
    case WM_KEYDOWN: if (a==VK_ESCAPE) DestroyWindow(w);return 0;
    case WM_DESTROY: PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,a,b);
}
int WINAPI wWinMain(HINSTANCE h,HINSTANCE prev,PWSTR cmd,int show)
{
    (void)prev;(void)cmd;(void)show;
    SetProcessDPIAware();
    WNDCLASSW cls={0};cls.lpfnWndProc=proc;cls.lpszClassName=L"K60R2D";
    cls.hInstance=h;cls.hCursor=LoadCursorW(NULL,IDC_ARROW);
    if (!RegisterClassW(&cls)) return 1;
    open_gpu();large=!ready;
    HWND w=CreateWindowW(cls.lpszClassName,L"K60",WS_POPUP,0,0,GetSystemMetrics(0),
                         GetSystemMetrics(1),NULL,NULL,h,NULL);
    if (!w) return 2;
    scene();RegisterTouchWindow(w,0);SetTimer(w,1,33,NULL);ShowWindow(w,SW_SHOW);
    MSG m;
    while (GetMessageW(&m,NULL,0,0)>0) {TranslateMessage(&m);DispatchMessageW(&m);}
    if (dev!=INVALID_HANDLE_VALUE) CloseHandle(dev);
    if (icd) FreeLibrary(icd);
    return 0;
}
