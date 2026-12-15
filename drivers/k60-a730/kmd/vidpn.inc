// SPDX-License-Identifier: GPL-2.0-only
// One integrated target, no scaler. Keep all VidPN handles callback-local.
typedef D3DKMDT_VIDPN_PRESENT_PATH PATH_INFO;
typedef D3DKMDT_VIDPN_SOURCE_MODE SRC;
typedef D3DKMDT_VIDPN_TARGET_MODE DST;
typedef struct {
    D3DKMDT_HVIDPN h;
    const DXGK_VIDPN_INTERFACE *v;
    D3DKMDT_HVIDPNTOPOLOGY topo;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    SIZE_T count;
    PATH_INFO path;
    UINT width,height;
    BOOLEAN pinnedSource,pinnedTarget;
} VIEW;
#define INVALID_MODE STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED
#define TRY(expr) do { NTSTATUS result=(expr); if(result!=STATUS_SUCCESS) return result; } while(0)

static BOOLEAN sideways(UINT rot)
{
    return rot==D3DKMDT_VPPR_ROTATE90 || rot==D3DKMDT_VPPR_ROTATE270;
}
static BOOLEAN fits(UINT rot,UINT width,UINT height)
{
    return width==(sideways(rot)?H:W) && height==(sideways(rot)?W:H);
}
static BOOLEAN acceptable(PANEL *a,const PATH_INFO *p,BOOLEAN final)
{
    UINT r=p->ContentTransformation.Rotation,s=p->ContentTransformation.Scaling;
    return !p->VidPnSourceId && p->VidPnTargetId==a->target &&
        ((r>=1 && r<=4) || (!final && r==D3DKMDT_VPPR_UNPINNED)) &&
        (s==D3DKMDT_VPPS_IDENTITY || (!final && s==D3DKMDT_VPPS_UNPINNED)) &&
        (p->VidPnTargetColorBasis==D3DKMDT_CB_SRGB || !p->VidPnTargetColorBasis) &&
        p->CopyProtection.CopyProtectionType<=D3DKMDT_VPPMT_NOPROTECTION &&
        (!p->GammaRamp.Type || p->GammaRamp.Type==D3DDDI_GAMMARAMP_DEFAULT) &&
        !p->VisibleFromActiveTLOffset.cx && !p->VisibleFromActiveTLOffset.cy &&
        !p->VisibleFromActiveBROffset.cx && !p->VisibleFromActiveBROffset.cy;
}
static void signalInfo(D3DKMDT_VIDEO_SIGNAL_INFO *s)
{
    RtlZeroMemory(s,sizeof(*s));
    s->VideoStandard=D3DKMDT_VSS_OTHER;
    s->ActiveSize=s->TotalSize=(D3DKMDT_2DREGION){W,H};
    s->VSyncFreq=s->HSyncFreq=(D3DDDI_RATIONAL){D3DKMDT_FREQUENCY_NOTSPECIFIED,D3DKMDT_FREQUENCY_NOTSPECIFIED};
    s->PixelRate=D3DKMDT_FREQUENCY_NOTSPECIFIED;
    s->ScanLineOrdering=D3DDDI_VSSLO_PROGRESSIVE;
}
static void support(PATH_INFO *p,UINT pivot,UINT width)
{
    D3DKMDT_VIDPN_PRESENT_PATH_TRANSFORMATION *x=&p->ContentTransformation;
    if (pivot!=D3DKMDT_EPT_SCALING && x->Scaling==D3DKMDT_VPPS_UNPINNED) {
        RtlZeroMemory(&x->ScalingSupport,sizeof(x->ScalingSupport));
        x->ScalingSupport.Identity=1;
    }
    if (pivot!=D3DKMDT_EPT_ROTATION && x->Rotation==D3DKMDT_VPPR_UNPINNED) {
        RtlZeroMemory(&x->RotationSupport,sizeof(x->RotationSupport));
        x->RotationSupport.Identity=x->RotationSupport.Rotate180=width!=H;
        x->RotationSupport.Rotate90=x->RotationSupport.Rotate270=width!=W;
        x->RotationSupport.Offset0=1;
    }
}
static NTSTATUS openView(PANEL *a,D3DKMDT_HVIDPN h,VIEW *v)
{
    if (!h) return STATUS_INVALID_PARAMETER;
    v->h=h;
    TRY(a->query(h,DXGK_VIDPN_INTERFACE_VERSION_V1,&v->v));
    TRY(v->v->pfnGetTopology(h,&v->topo,&v->t));
    return v->t->pfnGetNumPaths(v->topo,&v->count);
}
static NTSTATUS inspect(PANEL *a,VIEW *v,BOOLEAN final)
{
    if (!v->count) return 0;
    if (v->count!=1) return INVALID_MODE;
    const PATH_INFO *p=NULL;
    TRY(v->t->pfnAcquireFirstPathInfo(v->topo,&p));
    v->path=*p;
    TRY(v->t->pfnReleasePathInfo(v->topo,p));
    if (!acceptable(a,&v->path,final)) return INVALID_MODE;
    UINT r=v->path.ContentTransformation.Rotation;
    D3DKMDT_HVIDPNSOURCEMODESET sh;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    TRY(v->v->pfnAcquireSourceModeSet(v->h,0,&sh,&si));
    const SRC *s=NULL;
    NTSTATUS st=si->pfnAcquirePinnedModeInfo(sh,&s);
    if (!st && s) {
        v->pinnedSource=TRUE;
        const D3DKMDT_GRAPHICS_RENDERING_FORMAT *g=&s->Format.Graphics;
        v->width=g->PrimSurfSize.cx;
        v->height=g->PrimSurfSize.cy;
        if (s->Type!=D3DKMDT_RMT_GRAPHICS ||
            g->PixelFormat!=a->post.info.ColorFormat || g->PixelValueAccessMode!=D3DKMDT_PVAM_DIRECT ||
            g->ColorBasis!=D3DKMDT_CB_SRGB || g->Stride!=4*v->width ||
            g->VisibleRegionSize.cx!=v->width || g->VisibleRegionSize.cy!=v->height ||
            !(fits(r,v->width,v->height) ||
              (r==D3DKMDT_VPPR_UNPINNED && fits(2,v->width,v->height)))) st=INVALID_MODE;
        NTSTATUS rel=si->pfnReleaseModeInfo(sh,s);
        if (rel) st=rel;
    } else if (!st || st==STATUS_GRAPHICS_MODE_NOT_PINNED) st=final?INVALID_MODE:0;
    TRY(v->v->pfnReleaseSourceModeSet(v->h,sh));
    if (st) return st;
    D3DKMDT_HVIDPNTARGETMODESET th;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    TRY(v->v->pfnAcquireTargetModeSet(v->h,a->target,&th,&ti));
    const DST *t=NULL;
    st=ti->pfnAcquirePinnedModeInfo(th,&t);
    if (!st && t) {
        v->pinnedTarget=TRUE;
        const D3DKMDT_VIDEO_SIGNAL_INFO *sig=&t->VideoSignalInfo;
        if (sig->ActiveSize.cx!=W || sig->ActiveSize.cy!=H ||
            sig->ScanLineOrdering!=D3DDDI_VSSLO_PROGRESSIVE) st=INVALID_MODE;
        NTSTATUS rel=ti->pfnReleaseModeInfo(th,t);
        if (rel) st=rel;
    } else if (!st || st==STATUS_GRAPHICS_MODE_NOT_PINNED) st=final?INVALID_MODE:0;
    TRY(v->v->pfnReleaseTargetModeSet(v->h,th));
    return st;
}
static NTSTATUS sourceSet(PANEL *a,VIEW *v,BOOLEAN pin)
{
    D3DKMDT_HVIDPNSOURCEMODESET set;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
    TRY(v->v->pfnCreateNewSourceModeSet(v->h,0,&set,&i));
    UINT r=v->path.ContentTransformation.Rotation;
    NTSTATUS st=0;
    for (UINT n=0;n<2;n++) {
        if (r!=D3DKMDT_VPPR_UNPINNED && n!=sideways(r)) continue;
        SRC *m;
        st=i->pfnCreateNewModeInfo(set,&m);
        if (st) break;
        m->Type=D3DKMDT_RMT_GRAPHICS;
        D3DKMDT_GRAPHICS_RENDERING_FORMAT *g=&m->Format.Graphics;
        g->PrimSurfSize=g->VisibleRegionSize=(D3DKMDT_2DREGION){n?H:W,n?W:H};
        g->Stride=4*g->PrimSurfSize.cx;
        g->ColorBasis=D3DKMDT_CB_SRGB;
        g->PixelFormat=a->post.info.ColorFormat;
        g->PixelValueAccessMode=D3DKMDT_PVAM_DIRECT;
        UINT id=m->Id;
        st=i->pfnAddMode(set,m);
        if (st) { i->pfnReleaseModeInfo(set,m); break; }
        if (pin) { st=i->pfnPinMode(set,id); break; }
    }
    if (!st) st=v->v->pfnAssignSourceModeSet(v->h,0,set);
    if (st) v->v->pfnReleaseSourceModeSet(v->h,set);
    return st;
}
static NTSTATUS targetSet(VIEW *v,BOOLEAN pin)
{
    D3DKMDT_HVIDPNTARGETMODESET set;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *i;
    UINT id=v->path.VidPnTargetId;
    TRY(v->v->pfnCreateNewTargetModeSet(v->h,id,&set,&i));
    DST *m;
    NTSTATUS st=i->pfnCreateNewModeInfo(set,&m);
    if (!st) {
        signalInfo(&m->VideoSignalInfo);
        m->Preference=D3DKMDT_MP_PREFERRED;
        UINT mode=m->Id;
        st=i->pfnAddMode(set,m);
        if (st) i->pfnReleaseModeInfo(set,m);
        else if (pin) st=i->pfnPinMode(set,mode);
    }
    if (!st) st=v->v->pfnAssignTargetModeSet(v->h,id,set);
    if (st) v->v->pfnReleaseTargetModeSet(v->h,set);
    return st;
}
static NTSTATUS APIENTRY supported(HANDLE h,INOUT_PDXGKARG_ISSUPPORTEDVIDPN p)
{
    PANEL *a=h;
    if (!p) return STATUS_INVALID_PARAMETER;
    p->IsVidPnSupported=FALSE;
    RUN(a);
    VIEW v={0};
    NTSTATUS st=p->hDesiredVidPn?openView(a,p->hDesiredVidPn,&v):0;
    if (!st) st=inspect(a,&v,FALSE);
    p->IsVidPnSupported=!st;
    return leave(a,st==INVALID_MODE?0:st);
}
static NTSTATUS APIENTRY recommend(HANDLE h,IN_CONST_PDXGKARG_RECOMMENDFUNCTIONALVIDPN_CONST p)
{
    PANEL *a=h;
    if (!p) return STATUS_INVALID_PARAMETER;
    RUN(a);
    VIEW v={0};
    NTSTATUS st=openView(a,p->hRecommendedFunctionalVidPn,&v);
    if (st) return leave(a,st);
    if (v.count || p->NumberOfVidPnTargets>1 ||
        (p->NumberOfVidPnTargets && (!p->pVidPnTargetPrioritizationVector ||
         p->pVidPnTargetPrioritizationVector[0]!=a->target)))
        return leave(a,STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN);
    PATH_INFO *q;
    st=v.t->pfnCreateNewPathInfo(v.topo,&q);
    if (st) return leave(a,st);
    v.path.VidPnTargetId=a->target;
    v.path.ImportanceOrdinal=D3DKMDT_VPPI_PRIMARY;
    v.path.Content=D3DKMDT_VPPC_GRAPHICS;
    v.path.VidPnTargetColorBasis=D3DKMDT_CB_SRGB;
    v.path.VidPnTargetColorCoeffDynamicRanges=(D3DKMDT_COLOR_COEFF_DYNAMIC_RANGES){8,8,8,0};
    v.path.CopyProtection.CopyProtectionType=D3DKMDT_VPPMT_NOPROTECTION;
    v.path.CopyProtection.CopyProtectionSupport.NoProtection=1;
    v.path.GammaRamp.Type=D3DDDI_GAMMARAMP_DEFAULT;
    v.path.ContentTransformation.Rotation=D3DKMDT_VPPR_UNPINNED;
    v.path.ContentTransformation.Scaling=D3DKMDT_VPPS_UNPINNED;
    support(&v.path,0,0);
    v.path.ContentTransformation.Rotation=D3DKMDT_VPPR_IDENTITY;
    v.path.ContentTransformation.Scaling=D3DKMDT_VPPS_IDENTITY;
    *q=v.path;
    st=v.t->pfnAddPath(v.topo,q);
    if (st) v.t->pfnReleasePathInfo(v.topo,q);
    else {
        st=sourceSet(a,&v,TRUE);
        if (!st) st=targetSet(&v,TRUE);
        if (st) {
            NTSTATUS undo=v.t->pfnRemovePath(v.topo,0,a->target);
            if (undo) st=undo;
        }
    }
    return leave(a,st);
}
static NTSTATUS APIENTRY enumerate(HANDLE h,IN_CONST_PDXGKARG_ENUMVIDPNCOFUNCMODALITY_CONST p)
{
    PANEL *a=h;
    if (!p) return STATUS_INVALID_PARAMETER;
    RUN(a);
    VIEW v={0};
    NTSTATUS st=openView(a,p->hConstrainingVidPn,&v);
    if (!st) st=inspect(a,&v,FALSE);
    if (st || !v.count) return leave(a,st);
    UINT pivot=p->EnumPivotType;
    if (pivot<D3DKMDT_EPT_VIDPNSOURCE || pivot>D3DKMDT_EPT_NOPIVOT ||
        (pivot!=D3DKMDT_EPT_NOPIVOT &&
         ((pivot!=D3DKMDT_EPT_VIDPNTARGET && p->EnumPivot.VidPnSourceId) ||
          (pivot!=D3DKMDT_EPT_VIDPNSOURCE && p->EnumPivot.VidPnTargetId!=a->target))))
        return leave(a,STATUS_INVALID_PARAMETER);
    if (!v.pinnedSource && pivot!=D3DKMDT_EPT_VIDPNSOURCE) st=sourceSet(a,&v,FALSE);
    if (!st && !v.pinnedTarget && pivot!=D3DKMDT_EPT_VIDPNTARGET) st=targetSet(&v,FALSE);
    if (!st && ((pivot!=D3DKMDT_EPT_SCALING &&
                 v.path.ContentTransformation.Scaling==D3DKMDT_VPPS_UNPINNED) ||
                (pivot!=D3DKMDT_EPT_ROTATION &&
                 v.path.ContentTransformation.Rotation==D3DKMDT_VPPR_UNPINNED))) {
        support(&v.path,pivot,v.width);
        st=v.t->pfnUpdatePathSupportInfo(v.topo,&v.path);
    }
    return leave(a,st);
}
static NTSTATUS APIENTRY commit(HANDLE h,IN_CONST_PDXGKARG_COMMITVIDPN_CONST p)
{
    PANEL *a=h;
    if (!p || (p->AffectedVidPnSourceId && p->AffectedVidPnSourceId!=D3DDDI_ID_ALL))
        return STATUS_INVALID_PARAMETER;
    RUN(a);
    if (p->Flags.PathPoweredOff) { a->active=FALSE; return leave(a,0); }
    VIEW v={0};
    NTSTATUS st=openView(a,p->hFunctionalVidPn,&v);
    if (!st) st=inspect(a,&v,TRUE);
    if (!st) {
        a->active=v.count!=0;
        a->width=v.width;
        a->height=v.height;
        if (a->active) a->post.screen.rotation=v.path.ContentTransformation.Rotation;
    }
    return leave(a,st);
}
static NTSTATUS APIENTRY update(HANDLE h,IN_CONST_PDXGKARG_UPDATEACTIVEVIDPNPRESENTPATH_CONST p)
{
    PANEL *a=h;
    if (!p) return STATUS_INVALID_PARAMETER;
    RUN(a);
    const PATH_INFO *q=&p->VidPnPresentPathInfo;
    if (!a->active || !acceptable(a,q,TRUE) ||
        !fits(q->ContentTransformation.Rotation,a->width,a->height)) return leave(a,INVALID_MODE);
    a->post.screen.rotation=q->ContentTransformation.Rotation;
    return leave(a,0);
}
static NTSTATUS APIENTRY visibility(HANDLE h,IN_CONST_PDXGKARG_SETVIDPNSOURCEVISIBILITY p)
{
    PANEL *a=h;
    if (!p || (p->VidPnSourceId && p->VidPnSourceId!=D3DDDI_ID_ALL)) return STATUS_INVALID_PARAMETER;
    RUN(a);
    a->visible=p->Visible;
    return leave(a,0);
}
static NTSTATUS APIENTRY capability(HANDLE h,INOUT_PDXGKARG_QUERYVIDPNHWCAPABILITY p)
{
    PANEL *a=h;
    if (!p || !a || p->SourceId || p->TargetId!=a->target) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&p->VidPnHWCaps,sizeof(p->VidPnHWCaps));
    p->VidPnHWCaps.DriverRotation=1;
    return 0;
}
static NTSTATUS APIENTRY monitor(HANDLE h,IN_CONST_PDXGKARG_RECOMMENDMONITORMODES_CONST p)
{
    PANEL *a=h;
    if (!a || !p || p->VideoPresentTargetId!=a->target || !p->pMonitorSourceModeSetInterface)
        return STATUS_INVALID_PARAMETER;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *i=p->pMonitorSourceModeSetInterface;
    D3DKMDT_MONITOR_SOURCE_MODE *m;
    TRY(i->pfnCreateNewModeInfo(p->hMonitorSourceModeSet,&m));
    signalInfo(&m->VideoSignalInfo);
    m->ColorBasis=D3DKMDT_CB_SRGB;
    m->ColorCoeffDynamicRanges=(D3DKMDT_COLOR_COEFF_DYNAMIC_RANGES){8,8,8,0};
    m->Origin=D3DKMDT_MCO_DRIVER;
    m->Preference=D3DKMDT_MP_PREFERRED;
    NTSTATUS st=i->pfnAddMode(p->hMonitorSourceModeSet,m);
    if (st) i->pfnReleaseModeInfo(p->hMonitorSourceModeSet,m);
    return st;
}
