// SPDX-License-Identifier: GPL-2.0-only
// Included in Mesa's fd_wddm.c after its Windows and DRM headers.
#include "adapter.h"

static bool
k60_is_adapter(D3DKMT_HANDLE adapter)
{
   PFND3DKMT_QUERYADAPTERINFO query = (PFND3DKMT_QUERYADAPTERINFO)
      GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTQueryAdapterInfo");
   WCHAR path[512] = {0};
   UINT n = 512;
   D3DKMT_QUERY_PHYSICAL_ADAPTER_PNP_KEY key = {0};
   key.PnPKeyType = D3DKMT_PNP_KEY_HARDWARE;
   key.pDest = path;
   key.pCchDest = &n;
   D3DKMT_QUERYADAPTERINFO q = {0};
   q.hAdapter = adapter;
   q.Type = KMTQAITYPE_PHYSICALADAPTERPNPKEY;
   q.pPrivateDriverData = &key;
   q.PrivateDriverDataSize = sizeof(key);
   return query && NT_SUCCESS(query(&q)) && n <= 512 && k60_pnp_match(path, 512);
}

static bool
k60_param(PFND3DKMT_ESCAPE send, D3DKMT_HANDLE adapter, D3DKMT_HANDLE device,
          unsigned param, uint64_t *val)
{
   struct drm_msm_param p = {0};
   p.pipe = MSM_PIPE_3D0;
   p.param = param;
   struct topazgpu_escape e = {0};
   e.magic = TOPAZGPU_ESC_MAGIC;
   e.nr = DRM_COMMAND_BASE + DRM_MSM_GET_PARAM;
   e.size = sizeof(p);
   e.ret = -1;
   memcpy(e.data, &p, sizeof(p));
   D3DKMT_ESCAPE msg = {0};
   msg.hAdapter = adapter;
   msg.hDevice = device;
   msg.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
   msg.pPrivateDriverData = &e;
   msg.PrivateDriverDataSize = sizeof(e);
   if (!NT_SUCCESS(send(&msg)) || e.ret || e.size != sizeof(p) ||
       e.magic != TOPAZGPU_ESC_MAGIC || e.nr != DRM_COMMAND_BASE + DRM_MSM_GET_PARAM)
      return false;
   memcpy(&p, e.data, sizeof(p));
   if (p.param != param || p.pipe != MSM_PIPE_3D0 || p.len || p.pad)
      return false;
   *val = p.value;
   return true;
}

static bool
k60_check_gpu(PFND3DKMT_ESCAPE send, D3DKMT_HANDLE adapter, D3DKMT_HANDLE device)
{
   uint64_t chip, gmem;
   return k60_param(send, adapter, device, MSM_PARAM_CHIP_ID, &chip) &&
          k60_param(send, adapter, device, MSM_PARAM_GMEM_SIZE, &gmem) &&
          k60_chip_match(chip, gmem);
}
