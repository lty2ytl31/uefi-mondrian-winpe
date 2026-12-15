// SPDX-License-Identifier: GPL-2.0-only
// System session on the K60 flat PE. Only accepts the exclusive KMDF interface.
// No keyboard hooks, raw register API or background contact recording.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <cfgmgr32.h>
#include <cfg.h>
#include <stdio.h>
#include <stdlib.h>
#include "touch.h"

static const GUID id=GT_GUID;
static WCHAR ini[MAX_PATH],logpath[MAX_PATH];
static HWND toast;
static HFONT face;
static int width,height,turn,cal,ignore,mode,init_touch;
static unsigned rotation;
static ULONGLONG hide_at,started;
static int last_id=-1,pressed,phase,scroll;
static struct gt_xy origin,last;
static unsigned active;
static POINTER_TOUCH_INFO contact[GT_N];
static WCHAR message[144];

static void note(const char *what,unsigned a,unsigned b)
{
    FILE *fp=_wfopen(logpath,L"ab");
    if (fp) {fprintf(fp,"%llu %s %u %u\r\n",(unsigned long long)GetTickCount64(),what,a,b);fclose(fp);}
}
static LRESULT CALLBACK window(HWND w,UINT code,WPARAM wp,LPARAM lp)
{
    if (code==WM_NCHITTEST) return HTTRANSPARENT;
    if (code==WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(w,&ps);
        RECT rc;
        GetClientRect(w,&rc);
        HBRUSH bg=CreateSolidBrush(RGB(12,32,54));
        FillRect(dc,&rc,bg); DeleteObject(bg);
        int m=rc.bottom/2;
        HBRUSH dot=CreateSolidBrush(cal?RGB(84,234,196):RGB(255,197,97));
        HGDIOBJ old=SelectObject(dc,dot);
        Ellipse(dc,m/2,m/2,3*m/2,3*m/2);
        SelectObject(dc,old);DeleteObject(dot);
        SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(246,251,255));
        old=SelectObject(dc,face);rc.left+=2*m;
        DrawTextW(dc,message,-1,&rc,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        SelectObject(dc,old);EndPaint(w,&ps);return 0;
    }
    return DefWindowProcW(w,code,wp,lp);
}
static void show(const WCHAR *msg,unsigned ms)
{
    lstrcpynW(message,msg,144);
    int m=min(width,height),sz=max(17,m/43);
    if (face) DeleteObject(face);
    face=CreateFontW(-sz,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,
                     ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
    SetWindowPos(toast,HWND_TOPMOST,m/16,m/14,min(width-m/8,sz*22),sz*3,
                 SWP_NOACTIVATE|SWP_SHOWWINDOW);
    InvalidateRect(toast,NULL,FALSE);
    hide_at=GetTickCount64()+ms;
}
static int mouse(struct gt_xy s,DWORD flags,int wheel)
{
    INPUT i={0};
    i.type=INPUT_MOUSE;
    i.mi.dx=s.x;i.mi.dy=s.y;i.mi.mouseData=(DWORD)wheel;
    i.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|flags;
    return SendInput(1,&i,sizeof(i))==1;
}
static void release(void)
{
    if (pressed && mouse(last,MOUSEEVENTF_LEFTUP,0)) pressed=0;
    last_id=-1;phase=0;
}
static unsigned fingers(unsigned bits)
{
    unsigned n=0;
    while (bits) {n++;bits&=bits-1;}
    return n;
}
static int first(unsigned mask)
{
    for (unsigned i=0;i<GT_N;i++) if (mask&(1u<<i)) return (int)i;
    return -1;
}
static int native(unsigned mask,const struct gt_frame *f)
{
    POINTER_TOUCH_INFO packet[GT_N];
    unsigned n=0;
    if (!init_touch) init_touch=InitializeTouchInjection(GT_N,TOUCH_FEEDBACK_DEFAULT);
    if (!init_touch) return 0;
    for (unsigned i=0;i<GT_N;i++) {
        unsigned bit=1u<<i;
        if (!((mask|active)&bit)) continue;
        POINTER_TOUCH_INFO *t=&packet[n++];
        *t=contact[i];
        POINTER_INFO *p=&t->pointerInfo;
        if (mask&bit) {
            struct gt_xy v=gt_rotate(f->pt[i],turn);
            p->pointerType=PT_TOUCH;p->pointerId=i+1;
            p->ptPixelLocation.x=MulDiv(v.x,width-1,65535);
            p->ptPixelLocation.y=MulDiv(v.y,height-1,65535);
            p->pointerFlags=POINTER_FLAG_INRANGE|POINTER_FLAG_INCONTACT|
                ((active&bit)?POINTER_FLAG_UPDATE:POINTER_FLAG_DOWN);
        } else p->pointerFlags=POINTER_FLAG_UP;
    }
    if (n && !InjectTouchInput(n,packet)) {
        if (GetLastError()!=ERROR_NOT_READY) return 0;
        Sleep(2);
        if (!InjectTouchInput(n,packet)) return 0;
    }
    for (unsigned j=0;j<n;j++) contact[packet[j].pointerInfo.pointerId-1]=packet[j];
    active=mask;
    return 1;
}
static void cancel(void)
{
    release();
    if (active) { native(0,NULL);active=0; }
}
static void calibrate(void)
{
    cancel();cal=1;ignore=0;
    show(L"请点左侧绿点校准触屏",30000);
}
static int panel_turn(int w,int h,unsigned orientation,int saved)
{
    if ((unsigned)saved<=3) return saved;
    // Route A: the physical top left is GT_X,GT_Y in portrait.
    return w>h ? (orientation==3 ? 1 : 3) : (orientation==2 ? 0 : 2);
}
static void display(void)
{
    DEVMODEW dm={0};
    dm.dmSize=sizeof(dm);
    int ok_dm=EnumDisplaySettingsW(NULL,ENUM_CURRENT_SETTINGS,&dm);
    int w=(ok_dm && dm.dmPelsWidth>0)?(int)dm.dmPelsWidth:GetSystemMetrics(SM_CXSCREEN);
    int h=(ok_dm && dm.dmPelsHeight>0)?(int)dm.dmPelsHeight:GetSystemMetrics(SM_CYSCREEN);
    if (w==width && h==height && dm.dmDisplayOrientation==rotation) return;
    cancel();width=w;height=h;rotation=dm.dmDisplayOrientation;
    WCHAR key[48];
    swprintf(key,48,L"%dx%d-%u",w,h,rotation);
    turn=panel_turn(w,h,rotation,GetPrivateProfileIntW(L"Rotation",key,9,ini));
    cal=0;ignore=0;hide_at=0;ShowWindow(toast,SW_HIDE);
}
static void save(int value)
{
    WCHAR key[48],s[4];
    swprintf(key,48,L"%dx%d-%u",width,height,rotation);
    swprintf(s,4,L"%d",value);
    int unsaved=!WritePrivateProfileStringW(L"Rotation",key,s,ini);
    turn=value;cal=0;ignore=1;
    note("rotation",turn,rotation);
    show(unsaved?L"本次已校准 · 未能保存":L"已校准 · 三指打开键盘",2300);
}
static void keyboard(void)
{
    WCHAR path[MAX_PATH];
    UINT n=GetSystemDirectoryW(path,MAX_PATH);
    if (!n || n>MAX_PATH-10) return;
    wcscat(path,L"\\osk.exe");
    STARTUPINFOW si={0};si.cb=sizeof(si);
    PROCESS_INFORMATION pi;
    if (CreateProcessW(path,NULL,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi)) {
        CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    }
}
static void frame(const struct gt_frame *f,ULONGLONG now)
{
    unsigned mask=f->mask,n=fingers(mask);
    int i=first(mask);
    if (ignore) { if (!n) ignore=0;return; }
    if (cal) {
        if (n==1) {
            int value=gt_corner(f->pt[i]);
            if (value>=0) save(value);
        }
        return;
    }
    // Defer two/three finger actions until release so a hand arriving one
    // contact at a time does not launch the keyboard or issue a stray click.
    if (n>=3 || phase>=3) {
        if (phase<3) cancel();
        phase=max(phase,(int)n);
        if (!n) {
            int action=phase;phase=0;
            if (action==3) keyboard();
            if (action==4) calibrate();
            if (action==5) {
                mode=!mode;
                show(mode?L"多指触控模式":L"指针模式",2000);
            }
        }
        return;
    }
    if (mode) {
        if (mask==active && !mask) return;
        if (native(mask,f)) return;
        note("touch-injection",GetLastError(),0);
        cancel();mode=0;ignore=n!=0;
        show(L"已切换到指针模式",2300);
        return;
    }
    if (!n) {
        if (last_id>=0 && !pressed && phase==1)
            pressed=mouse(last,MOUSEEVENTF_LEFTDOWN,0);
        release();return;
    }
    struct gt_xy v=gt_rotate(f->pt[i],turn);
    if (n==2) {
        int other=first(mask&~(1u<<i));
        int y=((int)v.y+gt_rotate(f->pt[other],turn).y)/2;
        if (phase!=2) {release();scroll=y;phase=2;}
        int steps=(y-scroll)/2500;
        if (steps) {mouse(v,MOUSEEVENTF_WHEEL,steps*WHEEL_DELTA);scroll+=steps*2500;}
        return;
    }
    if (phase==2) return;
    if (i!=last_id) {
        release();last_id=i;last=origin=v;phase=1;started=now;
        mouse(v,0,0);return;
    }
    if (phase!=1) return;
    int dx=abs((int)v.x-origin.x),dy=abs((int)v.y-origin.y);
    if (!pressed && (dx>320 || dy>480)) pressed=mouse(origin,MOUSEEVENTF_LEFTDOWN,0);
    if (pressed) mouse(v,0,0);
    else if (now-started>=620) {
        if (mouse(v,MOUSEEVENTF_RIGHTDOWN,0)) mouse(v,MOUSEEVENTF_RIGHTUP,0);
        phase=2;
    }
    last=v;
}

static HANDLE connect(void)
{
    WCHAR names[512]={0};
    GUID guid=id;
    CONFIGRET cr=CM_Get_Device_Interface_ListW(&guid,NULL,names,512,CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (cr || !*names || names[511] || wcslen(names)>=511 || names[wcslen(names)+1]) {
        SetLastError(cr?ERROR_INVALID_DATA:!*names?ERROR_NOT_FOUND:ERROR_DUP_NAME);
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileW(names,GENERIC_READ,0,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
}
#ifndef GT_TEST
static void missing(DWORD error)
{
    WCHAR path[]=GT_HWID L"\\0",s[80];
    DEVINST node;
    ULONG flags=0,problem=0;
    CONFIGRET cr=CM_Locate_DevNodeW(&node,path,CM_LOCATE_DEVNODE_NORMAL);
    if (cr==CR_SUCCESS) cr=CM_Get_DevNode_Status(&flags,&problem,node,0);
    if (!(flags&DN_HAS_PROBLEM)) problem=0;
    note("no-interface",error,cr);
    note("pnp",flags,problem);
    if (cr!=CR_SUCCESS) swprintf(s,80,L"未检测到触控设备 · CM %lu",cr);
    else if (problem) swprintf(s,80,L"触控驱动 · 设备问题码 %lu",problem);
    else swprintf(s,80,L"触控接口未打开 · 错误 %lu",error);
    show(s,12000);
}
#endif
static int setup(HINSTANCE instance)
{
    {
        HMODULE u32=GetModuleHandleW(L"user32.dll");
        typedef BOOL (WINAPI *set_ctx_fn)(void *);
        set_ctx_fn fn=u32?(set_ctx_fn)(void *)GetProcAddress(u32,"SetProcessDpiAwarenessContext"):NULL;
        if (!fn || !fn((void *)(intptr_t)-4)) SetProcessDPIAware();
    }
    if (!GetModuleFileNameW(NULL,ini,MAX_PATH) || ini[MAX_PATH-1]) return 0;
    WCHAR *end=wcsrchr(ini,L'\\');
    if (!end || end-ini>MAX_PATH-18) return 0;
    wcscpy(end+1,L"Touch.ini");
    wcscpy(logpath,ini);wcscpy(wcsrchr(logpath,L'\\')+1,L"Touch.log");
    WNDCLASSW c={0};
    c.hInstance=instance;c.lpfnWndProc=window;c.lpszClassName=L"K60TouchNotice";
    if (!RegisterClassW(&c)) return 0;
    toast=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_TRANSPARENT,
        c.lpszClassName,L"",WS_POPUP,0,0,0,0,NULL,NULL,instance,NULL);
    return toast!=NULL;
}
#ifndef GT_TEST
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE prev,PWSTR cmd,int sw)
{
    (void)prev;(void)cmd;(void)sw;
    HANDLE lock=CreateMutexW(NULL,FALSE,L"Local\\K60GT9916");
    if (!lock || GetLastError()==ERROR_ALREADY_EXISTS || !setup(instance)) return 1;
    struct gt_frame f={0};
    MSG msg;
    HANDLE dev=INVALID_HANDLE_VALUE;
    ULONGLONG next=0;
    unsigned retry=0,ready=0,seq=0,shell=0;
    DeleteFileW(logpath);
    note("starting",GT_ABI,0);
    while (1) {
        while (PeekMessageW(&msg,NULL,0,0,PM_REMOVE)) {
            if (msg.message==WM_QUIT) goto quit;
            DispatchMessageW(&msg);
        }
        ULONGLONG now=GetTickCount64();
        if (now>=next) {
            display();next=now+750;
            if (!shell && FindWindowW(L"Shell_TrayWnd",NULL)) {
                shell=1;
                if (!ready) retry=0;
            }
        }
        if (hide_at && now>=hide_at) {hide_at=0;ShowWindow(toast,SW_HIDE);if(cal){cal=0;ignore=1;}}
        if (dev==INVALID_HANDLE_VALUE) {
            dev=connect();
            if (dev==INVALID_HANDLE_VALUE) {
                if (++retry==12) missing(GetLastError());
                if (retry>=(shell?120u:1800u)) break;
                Sleep(500);continue;
            }
        }
        DWORD bytes=0;
        if (!DeviceIoControl(dev,GT_READ,NULL,0,&f,sizeof(f),&bytes,NULL) ||
            bytes!=sizeof(f) || f.abi!=GT_ABI || f.mask>=1u<<GT_N) {
            DWORD error=GetLastError();
            cancel();cal=0;CloseHandle(dev);dev=INVALID_HANDLE_VALUE;ready=0;
            if (++retry==1) {note("read-error",error,0);show(L"触控数据读取失败",12000);}
            if (retry>=(shell?120u:1800u)) break;
            Sleep(500);continue;
        }
        if (f.state!=GT_READY) {
            cancel();cal=0;ready=0;
            if (++retry==1 || (shell && retry%20==0)) {
                WCHAR s[64];
                note("controller",f.state,f.supply);
                swprintf(s,64,L"触控未就绪  %u / %u",f.state,f.supply);
                show(s,6000);
            }
            if (retry>=(shell?120u:1800u)) break;
            Sleep(500);continue;
        }
        if (!ready) {
            note("ready",f.state,f.supply);
            width=0;display();ready=1;retry=0;
            // Deliver an already active first contact in native mode too.
            seq=f.mask ? f.seq-1u : f.seq;
        }
        if (seq!=f.seq || (!mode && f.mask) || ignore) { frame(&f,now);seq=f.seq; }
        Sleep(8);
    }
quit:
    cancel();
    if (dev!=INVALID_HANDLE_VALUE) CloseHandle(dev);
    return 0;
}
#endif
