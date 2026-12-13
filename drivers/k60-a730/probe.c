// SPDX-License-Identifier: GPL-2.0-only
// Standalone diagnostics. No driver installation, registry edits or queue submission.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <cfgmgr32.h>
#include <dxgi.h>
#include <d3d11.h>
#include <d3d9.h>
#include <initguid.h>
#include <d3d12.h>
#include <GL/gl.h>
#include <vulkan/vk_icd.h>
#include <strsafe.h>
#include "adapter.h"

static wchar_t report[2048];

static void line(const wchar_t *fmt, ...)
{
    size_t n = wcslen(report);
    va_list args;
    va_start(args, fmt);
    StringCchVPrintfW(report + n, ARRAYSIZE(report) - n, fmt, args);
    va_end(args);
}

static void pnp(void)
{
    ULONG chars = 0;
    WCHAR filter[] = L"ACPI";
    ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    CONFIGRET cr = CM_Get_Device_ID_List_SizeW(&chars, filter, flags);
    if (cr != CR_SUCCESS || !chars || chars > 1024*1024) {
        line(L"PnP 查询失败  0x%lx\n", cr);
        return;
    }
    WCHAR *ids = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (chars + 2) * sizeof(WCHAR));
    if (!ids) return;
    cr = CM_Get_Device_ID_ListW(filter, ids, chars, flags);
    if (cr != CR_SUCCESS) line(L"PnP 列表失败  0x%lx\n", cr);
    else {
        WCHAR *id = ids;
        for (; *id && !k60_pnp_match(id, chars - (id - ids)); id += wcslen(id)+1) {}
        if (!*id) line(L"ACPI  未发现 K60 GPU\n");
        else {
            DEVINST dev;
            ULONG status = 0, problem = 0;
            cr = CM_Locate_DevNodeW(&dev, id, CM_LOCATE_DEVNODE_NORMAL);
            if (cr == CR_SUCCESS) cr = CM_Get_DevNode_Status(&status, &problem, dev, 0);
            line(L"%ls\n", id);
            if (cr == CR_SUCCESS) line(L"设备状态  %08lX    问题码  %lu\n", status, problem);
            else line(L"设备状态查询失败  0x%lx\n", cr);
        }
    }
    HeapFree(GetProcessHeap(), 0, ids);
}

static void dxgi(void)
{
    IDXGIFactory1 *fac = NULL;
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&fac);
    if (FAILED(hr)) { line(L"DXGI 初始化失败  %08lX\n", (ULONG)hr); return; }
    for (UINT i = 0; i < 4; i++) {
        IDXGIAdapter1 *a;
        hr = IDXGIFactory1_EnumAdapters1(fac, i, &a);
        if (hr == DXGI_ERROR_NOT_FOUND) {
            if (!i) line(L"DXGI  无适配器\n");
            break;
        }
        if (FAILED(hr)) { line(L"DXGI 枚举失败  %08lX\n", (ULONG)hr); break; }
        DXGI_ADAPTER_DESC1 desc = {0};
        hr = IDXGIAdapter1_GetDesc1(a, &desc);
        if (SUCCEEDED(hr)) {
            line(L"DXGI  %ls  [%04X:%04X]\n", desc.Description, desc.VendorId, desc.DeviceId);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ||
                (desc.VendorId == 0x1414 && desc.DeviceId == 0x008c)) {
                line(L"    软件渲染\n");
            } else {
                D3D_FEATURE_LEVEL level = 0;
                ID3D11Device *device = NULL;
                hr = D3D11CreateDevice((IDXGIAdapter *)a, D3D_DRIVER_TYPE_UNKNOWN, NULL,
                        0, NULL, 0, D3D11_SDK_VERSION, &device, &level, NULL);
                if (SUCCEEDED(hr)) {
                    line(L"    D3D11 设备创建通过  FL %04X\n", (UINT)level);
                    ID3D11Device_Release(device);
                } else line(L"    D3D11 设备创建失败  %08lX\n", (ULONG)hr);
                // A NULL output checks support only. Success normally returns S_FALSE.
                hr = D3D12CreateDevice((IUnknown *)a, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, NULL);
                if (SUCCEEDED(hr)) line(L"    D3D12 通过 FL 11_0 查询\n");
                else line(L"    D3D12 查询失败  %08lX\n", (ULONG)hr);
            }
        } else line(L"DXGI 描述失败  %08lX\n", (ULONG)hr);
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(fac);
}

static void legacy(void)
{
    IDirect3D9 *d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d) { line(L"D3D9 初始化失败\n"); return; }
    D3DCAPS9 caps = {0};
    HRESULT hr = IDirect3D9_GetDeviceCaps(d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps);
    if (SUCCEEDED(hr))
        line(L"D3D9 HAL  VS %u.%u  PS %u.%u\n",
             (caps.VertexShaderVersion >> 8) & 255u, caps.VertexShaderVersion & 255u,
             (caps.PixelShaderVersion >> 8) & 255u, caps.PixelShaderVersion & 255u);
    else line(L"D3D9 HAL 查询失败  %08lX\n",(ULONG)hr);
    IDirect3D9_Release(d);
}

static void opengl(HINSTANCE current)
{
    WNDCLASSW wc = {0};
    wc.hInstance = current;
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"K60QueryWGL";
    if (!RegisterClassW(&wc)) { line(L"WGL 注册失败\n"); return; }
    HWND window = CreateWindowExW(0,wc.lpszClassName,L"",WS_POPUP,
                                  0,0,32,32,NULL,NULL,current,NULL);
    HDC dc = window ? GetDC(window) : NULL;
    PIXELFORMATDESCRIPTOR pf = {0};
    pf.nSize = sizeof(pf);
    pf.nVersion = 1;
    pf.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pf.iPixelType = PFD_TYPE_RGBA;
    pf.cColorBits = 24;
    int i = dc ? ChoosePixelFormat(dc,&pf) : 0;
    HGLRC gl = i && SetPixelFormat(dc,i,&pf) ? wglCreateContext(dc) : NULL;
    if (gl && wglMakeCurrent(dc,gl)) {
        const GLubyte *name = glGetString(GL_RENDERER), *v = glGetString(GL_VERSION);
        WCHAR text[180] = {0}, ver[90] = {0};
        if (name) MultiByteToWideChar(CP_UTF8,0,(const char *)name,-1,text,ARRAYSIZE(text));
        if (v) MultiByteToWideChar(CP_UTF8,0,(const char *)v,-1,ver,ARRAYSIZE(ver));
        line(L"系统 OpenGL  %ls\n    %ls\n",ver,text);
        wglMakeCurrent(NULL,NULL);
    } else line(L"系统 WGL 无上下文  Win32 %lu\n",GetLastError());
    if (gl) wglDeleteContext(gl);
    if (dc) ReleaseDC(window,dc);
    if (window) DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName,current);
}

static void turnip(HMODULE dll)
{
    PFN_vk_icdNegotiateLoaderICDInterfaceVersion negotiate =
        (PFN_vk_icdNegotiateLoaderICDInterfaceVersion)GetProcAddress(
            dll, "vk_icdNegotiateLoaderICDInterfaceVersion");
    PFN_vkGetInstanceProcAddr get =
        (PFN_vkGetInstanceProcAddr)GetProcAddress(dll, "vk_icdGetInstanceProcAddr");
    uint32_t level = 7;
    if (!get || !negotiate || negotiate(&level) != VK_SUCCESS || level < 2 || level > 7) {
        line(L"ICD  接口协商失败\n");
        return;
    }
    line(L"Turnip DLL 已加载    ICD 接口 %u\n", level);
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)get(NULL,"vkCreateInstance");
    if (!create) { line(L"缺少 vkCreateInstance\n"); return; }
    VkInstance instance = VK_NULL_HANDLE;
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "K60 probe", .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app};
    VkResult r = create(&info, NULL, &instance);
    if (r != VK_SUCCESS) { line(L"Vulkan 创建实例失败  %d\n", r); return; }
    PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)get(instance, "vkDestroyInstance");
    PFN_vkEnumeratePhysicalDevices enumerate =
        (PFN_vkEnumeratePhysicalDevices)get(instance, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties properties =
        (PFN_vkGetPhysicalDeviceProperties)get(instance, "vkGetPhysicalDeviceProperties");
    if (destroy && enumerate && properties) {
        uint32_t n = 4;
        VkPhysicalDevice devices[4];
        r = enumerate(instance, &n, devices);
        if (r != VK_SUCCESS && r != VK_INCOMPLETE) line(L"Vulkan 枚举返回  %d\n", r);
        else if (!n) line(L"Turnip 未找到可用的 GPU\n");
        else for (uint32_t i = 0; i < n && i < 4; i++) {
            VkPhysicalDeviceProperties prop;
            properties(devices[i], &prop);
            WCHAR name[256] = {0};
            MultiByteToWideChar(CP_UTF8, 0, prop.deviceName, -1, name, ARRAYSIZE(name));
            line(L"Vulkan  %ls  [%04X:%04X]\n", name, prop.vendorID, prop.deviceID);
        }
    } else line(L"Vulkan 缺少枚举接口\n");
    if (destroy) destroy(instance, NULL);
}

int WINAPI wWinMain(HINSTANCE current, HINSTANCE previous, PWSTR args, int show)
{
    (void)previous; (void)args; (void)show;
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    pnp();
    dxgi();
    legacy();
    opengl(current);
    WCHAR path[1024];
    DWORD len = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    WCHAR *slash = len && len < ARRAYSIZE(path) ? wcsrchr(path, L'\\') : NULL;
    if (slash && SUCCEEDED(StringCchCopyW(slash + 1, ARRAYSIZE(path) - (slash + 1 - path),
                                           L"vulkan_freedreno.dll"))) {
        HMODULE dll = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dll) { turnip(dll); FreeLibrary(dll); }
        else line(L"Turnip DLL 加载失败  Win32 %lu\n", GetLastError());
    } else line(L"无法确定 DLL 路径\n");
    line(L"\n本次仅查询设备，未验证渲染或桌面加速。");
    MessageBoxW(NULL, report, L"K60  图形检测  ·  ARM64", MB_OK | MB_SETFOREGROUND);
    return 0;
}
