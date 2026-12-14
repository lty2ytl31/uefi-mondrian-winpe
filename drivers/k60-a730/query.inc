// SPDX-License-Identifier: GPL-2.0-only
// Included in Mesa's fd_wddm.c after its Windows and DRM headers.
#include "adapter.h"
#include "sync_wire.h"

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

// msm_drm.h:74-95, drm.h:763-774 and tu_knl_drm_msm.cc:1557-1665.
// Never let a callback which returned success without answering a request
// make an adapter look usable. The generic transport uses the same checks.
static bool
k60_envelope(const struct topazgpu_escape *e, unsigned nr, unsigned bytes)
{
   return e->magic == TOPAZGPU_ESC_MAGIC && e->nr == nr &&
          e->size == bytes && bytes <= sizeof(e->data);
}

static bool
k60_xfer(PFND3DKMT_ESCAPE send, D3DKMT_HANDLE adapter, D3DKMT_HANDLE device,
         unsigned nr, void *body, unsigned bytes)
{
   struct topazgpu_escape e = {0};
   if (!send || !adapter || !device || bytes > sizeof(e.data))
      return false;
   e.magic = TOPAZGPU_ESC_MAGIC;
   e.nr = nr;
   e.size = bytes;
   e.ret = -1;
   memcpy(e.data, body, bytes);
   D3DKMT_ESCAPE msg = {0};
   msg.hAdapter = adapter;
   msg.hDevice = device;
   msg.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
   msg.pPrivateDriverData = &e;
   msg.PrivateDriverDataSize = sizeof(e);
   if (!NT_SUCCESS(send(&msg)) || e.ret || !k60_envelope(&e, nr, bytes))
      return false;
   memcpy(body, e.data, bytes);
   return true;
}

static bool
k60_param(PFND3DKMT_ESCAPE send, D3DKMT_HANDLE adapter, D3DKMT_HANDLE device,
          unsigned param, uint64_t *val)
{
   struct drm_msm_param p = {0};
   p.pipe = MSM_PIPE_3D0;
   p.param = param;
   if (!k60_xfer(send, adapter, device, DRM_COMMAND_BASE + DRM_MSM_GET_PARAM,
                 &p, sizeof(p)) || p.param != param || p.pipe != MSM_PIPE_3D0 ||
       p.len || p.pad)
      return false;
   *val = p.value;
   return true;
}

static __declspec(noinline) bool
k60_check_gpu(PFND3DKMT_ESCAPE send, D3DKMT_HANDLE adapter, D3DKMT_HANDLE device)
{
   struct topazgpu_version v = {0};
   struct drm_get_cap sync = {DRM_CAP_SYNCOBJ, 0};
   struct k60_sync_msg protocol = {.abi=K60_SYNC_V1,.op=K60_SYNC_INFO};
   uint64_t id, chip, gmem, base, bank;
   _Static_assert(sizeof(v) == 28 && sizeof(sync) == 16 &&
                  sizeof(struct drm_msm_param) == 24 &&
                  sizeof(struct topazgpu_escape) == 1040, "MSM escape ABI");
   if (!k60_xfer(send, adapter, device, TOPAZGPU_NR_VERSION, &v, sizeof(v)) ||
       v.major != 1 || v.minor < 6 || memcmp(v.name, "msm", 4))
      return false;
   if (!k60_param(send, adapter, device, MSM_PARAM_GPU_ID, &id) || id != 730 ||
       !k60_param(send, adapter, device, MSM_PARAM_CHIP_ID, &chip) ||
       !k60_chip_id(chip) ||
       !k60_param(send, adapter, device, MSM_PARAM_GMEM_SIZE, &gmem) ||
       gmem != K60_GMEM_BYTES ||
       !k60_param(send, adapter, device, MSM_PARAM_GMEM_BASE, &base) ||
       (base & 4095) || base + gmem <= base ||
       !k60_param(send, adapter, device, MSM_PARAM_HIGHEST_BANK_BIT, &bank) ||
       bank != 16)
      return false;
   return k60_xfer(send, adapter, device, TOPAZGPU_NR_GET_CAP, &sync, sizeof(sync)) &&
          sync.capability == DRM_CAP_SYNCOBJ && sync.value == 1 &&
          k60_xfer(send, adapter, device, K60_SYNC_NR, &protocol, sizeof(protocol)) &&
          protocol.abi == K60_SYNC_V1 && protocol.op == K60_SYNC_INFO &&
          !protocol.count && !protocol.flags && protocol.result == K60_SYNC_MAX;
}
