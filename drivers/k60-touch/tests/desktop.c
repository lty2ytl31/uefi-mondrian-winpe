// SPDX-License-Identifier: GPL-2.0-only
// Only in the separate host VM. Use synthetic frames only while our own
// full-screen surface is foreground. This TU is never linked in K60Touch.exe.
#define GT_TEST
#include "../desktop.c"
static unsigned down,up,rclick,wheel,dmove,ptdown,ptup;
static HWND target;
static LRESULT CALLBACK sink(HWND w,UINT m,WPARAM a,LPARAM b)
{
    switch (m) {
    case WM_LBUTTONDOWN: down++;return 0;
    case WM_LBUTTONUP: up++;return 0;
    case WM_RBUTTONUP: rclick++;return 0;
    case WM_MOUSEWHEEL: wheel++;return 0;
    case WM_MOUSEMOVE: if (a&MK_LBUTTON) dmove++;return 0;
    case WM_POINTERDOWN: ptdown++;return 0;
    case WM_POINTERUP: ptup++;return 0;
    }
    return DefWindowProcW(w,m,a,b);
}
static void pump(void)
{
    MSG m;
    ULONGLONG end=GetTickCount64()+130;
    do {
        while (PeekMessageW(&m,NULL,0,0,PM_REMOVE)) DispatchMessageW(&m);
        Sleep(8);
    } while (GetTickCount64()<end);
}
static void send_frame(unsigned n,unsigned x,unsigned y,ULONGLONG t)
{
    if (GetForegroundWindow()!=target) exit(50);
    struct gt_frame f={.abi=GT_ABI,.state=GT_READY,.mask=(1u<<n)-1};
    for (unsigned i=0;i<n;i++) f.pt[i]=(struct gt_xy){x+i*600,y+i*600};
    frame(&f,t);pump();
}
int wmain(void)
{
    WCHAR drive[128];
    if (!GetEnvironmentVariableW(L"SystemDrive",drive,100)) return 1;
    wcscat(drive,L"\\K60-VM-GT9916-MAINT");
    if (GetFileAttributesW(drive)==INVALID_FILE_ATTRIBUTES) return 2;
    HINSTANCE app=GetModuleHandleW(NULL);
    if (!setup(app)) return 3;
    display();
    printf("PE display %d x %d\n",width,height);
    WNDCLASSW c={0};
    c.lpfnWndProc=sink;c.hInstance=app;c.lpszClassName=L"HostOnlyGestures";
    c.hbrBackground=(HBRUSH)GetStockObject(WHITE_BRUSH);
    if (!RegisterClassW(&c)) return 4;
    target=CreateWindowExW(WS_EX_TOPMOST,c.lpszClassName,L"",WS_VISIBLE|WS_POPUP,
                0,0,width,height,NULL,NULL,app,NULL);
    if (!target) return 5;
    SetForegroundWindow(target);pump();
    if (panel_turn(1440,3200,0,9)!=2 || panel_turn(1440,3200,2,-1)!=0 ||
        panel_turn(3200,1440,1,9)!=3 || panel_turn(3200,1440,3,9)!=1 ||
        panel_turn(1440,3200,0,1)!=1) return 6;
    struct gt_xy corner=gt_rotate((struct gt_xy){GT_X,GT_Y},panel_turn(1440,3200,0,9));
    if (corner.x || corner.y) return 7;
    if (cal || ignore || IsWindowVisible(toast)) return 8;
    send_frame(1,7200,16000,1);send_frame(0,0,0,2);
    if (down!=1 || up!=1 || pressed) return 9;
    down=up=0;
    width=0;display();
    if (cal || ignore) return 20;
    puts("PASS first tap without calibration, rotation defaults and reconnect");
    const unsigned xy[4][2]={{0,0},{0,GT_Y},{GT_X,GT_Y},{GT_X,0}};
    for (unsigned k=0;k<4;k++) {
        send_frame(4,4000,13000,3);send_frame(0,0,0,4);
        if (!cal) return 18;
        send_frame(1,xy[k][0],xy[k][1],10);
        send_frame(0,0,0,20);
        if (turn!=(int)k || cal || ignore) return 10+k;
        width=0;display();
        if (turn!=(int)k || cal) return 19;
    }
    puts("PASS calibration, four rotations, saved orientation");
    turn=0;
    send_frame(1,7200,16000,100);send_frame(0,0,0,200);
    POINT pos;
    if (!GetCursorPos(&pos)) return 21;
    printf("Pointer %ld %ld\n",pos.x,pos.y);
    if (abs((int)pos.x-width/2)>1 || abs((int)pos.y-height/2)>1) return 22;
    send_frame(1,5200,16000,300);send_frame(1,9700,16000,400);
    send_frame(1,10300,19200,450);send_frame(0,0,0,500);
    send_frame(1,7200,16000,600);send_frame(1,7200,16000,1300);
    send_frame(0,0,0,1350);
    send_frame(2,7200,16000,1400);send_frame(2,7200,19000,1500);
    send_frame(0,0,0,1600);
    printf("Mouse down=%u up=%u right=%u drag=%u wheel=%u\n",down,up,rclick,dmove,wheel);
    if (pressed || down!=2 || up!=2 || rclick!=1 || !dmove || !wheel) return 23;
    puts("PASS mouse gestures");
    send_frame(5,4000,13000,1700);send_frame(0,0,0,1800);
    send_frame(2,6000,16000,1900);send_frame(2,8200,16000,2000);send_frame(0,0,0,2100);
    printf("Native mode=%d down=%u up=%u\n",mode,ptdown,ptup);
    if (mode && ptdown==2 && ptup==2) puts("PASS native two-contact interaction");
    else puts("No verified native touch delivery");
    DestroyWindow(target);return 0;
}
