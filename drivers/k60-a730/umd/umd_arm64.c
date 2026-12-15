// SPDX-License-Identifier: GPL-2.0-only
// ARM64 lifecycle probe. No rendering or shader support is advertised.
#include <windows.h>
#include <d3d10umddi.h>

typedef struct { volatile LONG refs; } Adapter;
typedef struct { Adapter *owner; } Device;
static Adapter adapters[16];

static Adapter *reserve(void)
{
    for (UINT i=0;i<16;i++)
        if (!InterlockedCompareExchange(&adapters[i].refs,1,0)) return &adapters[i];
    return NULL;
}

static Adapter *lookup(void *handle)
{
    for (UINT i=0;i<16;i++)
        if (handle==&adapters[i] && adapters[i].refs) return &adapters[i];
    return NULL;
}

static HRESULT APIENTRY closeHandle(HANDLE h)
{
    Adapter *a=lookup(h);
    if (!a) return E_INVALIDARG;
    return InterlockedCompareExchange(&a->refs,0,1)==1?S_OK:E_FAIL;
}

static HRESULT APIENTRY close10(D3D10DDI_HADAPTER h)
{
    return closeHandle(h.pDrvPrivate);
}

static SIZE_T APIENTRY size10(D3D10DDI_HADAPTER h,const D3D10DDIARG_CALCPRIVATEDEVICESIZE *p)
{
    return lookup(h.pDrvPrivate) && p && p->Interface==D3D10_0_DDI_INTERFACE_VERSION?
        sizeof(Device):0;
}

static VOID APIENTRY destroy10(D3D10DDI_HDEVICE h)
{
    Device *d=h.pDrvPrivate;
    if (!d) return;
    Adapter *a=InterlockedExchangePointer((void *volatile *)&d->owner,NULL);
    if (a) InterlockedDecrement(&a->refs);
}

static VOID APIENTRY format10(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT *out)
{
    (void)h;
    (void)f;
    if (out) *out=0;
}

static HRESULT APIENTRY create10(D3D10DDI_HADAPTER h,D3D10DDIARG_CREATEDEVICE *p)
{
    Adapter *a=lookup(h.pDrvPrivate);
    if (!a || !p || !p->pDeviceFuncs || !p->hDrvDevice.pDrvPrivate ||
        p->Interface!=D3D10_0_DDI_INTERFACE_VERSION) return E_INVALIDARG;
    LONG refs;
    do {
        refs=a->refs;
        if (refs<=0 || refs==MAXLONG) return E_FAIL;
    } while (InterlockedCompareExchange(&a->refs,refs+1,refs)!=refs);
    Device *d=p->hDrvDevice.pDrvPrivate;
    d->owner=a;
    volatile BYTE *bytes=(volatile BYTE *)p->pDeviceFuncs;
    for (UINT i=0;i<sizeof(*p->pDeviceFuncs);i++) bytes[i]=0;
    p->pDeviceFuncs->pfnDestroyDevice=destroy10;
    p->pDeviceFuncs->pfnCheckFormatSupport=format10;
    return S_OK;
}

static HRESULT APIENTRY versions(D3D10DDI_HADAPTER h,UINT32 *n,UINT64 *v)
{
    if (!lookup(h.pDrvPrivate) || !n) return E_INVALIDARG;
    if (v && !*n) return E_INVALIDARG;
    *n=1;
    if (v) *v=D3D10_0_DDI_SUPPORTED;
    return S_OK;
}

static HRESULT APIENTRY caps10(D3D10DDI_HADAPTER h,const D3D10_2DDIARG_GETCAPS *p)
{
    if (!lookup(h.pDrvPrivate) || !p || !p->pData) return E_INVALIDARG;
    if (p->Type!=D3D11DDICAPS_THREADING) return E_NOTIMPL;
    if (p->DataSize<sizeof(D3D11DDI_THREADING_CAPS)) return E_INVALIDARG;
    ((D3D11DDI_THREADING_CAPS *)p->pData)->Caps=0;
    return S_OK;
}

__declspec(dllexport) HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *p)
{
    if (!p || !p->pAdapterFuncs_2) return E_INVALIDARG;
    Adapter *a=reserve();
    if (!a) return E_OUTOFMEMORY;
    p->hAdapter.pDrvPrivate=a;
    *p->pAdapterFuncs_2=(D3D10_2DDI_ADAPTERFUNCS){size10,create10,close10,versions,caps10};
    return S_OK;
}

// Legacy OpenAdapter has a different ABI. Never install D3D10 slots there.
static HRESULT APIENTRY caps9(HANDLE h,const D3DDDIARG_GETCAPS *p)
{
    return lookup(h) && p?E_NOTIMPL:E_INVALIDARG;
}
static HRESULT APIENTRY create9(HANDLE h,D3DDDIARG_CREATEDEVICE *p)
{
    return lookup(h) && p?E_NOTIMPL:E_INVALIDARG;
}
__declspec(dllexport) HRESULT APIENTRY OpenAdapter(D3DDDIARG_OPENADAPTER *p)
{
    if (!p || !p->pAdapterFuncs) return E_INVALIDARG;
    Adapter *a=reserve();
    if (!a) return E_OUTOFMEMORY;
    p->hAdapter=a;
    p->DriverVersion=D3D_UMD_INTERFACE_VERSION;
    *p->pAdapterFuncs=(D3DDDI_ADAPTERFUNCS){caps9,create9,closeHandle};
    return S_OK;
}
