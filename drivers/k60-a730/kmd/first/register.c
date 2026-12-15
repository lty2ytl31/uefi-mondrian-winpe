// SPDX-License-Identifier: GPL-2.0-only
#include "windows.h"

// Called by the owning display driver's DriverEntry. Never replace missing
// PnP, VidPN, power or crash-display callbacks with success stubs.
NTSTATUS A730RegisterDisplay(PDRIVER_OBJECT driver,PUNICODE_STRING path,
                             PKMDDOD_INITIALIZATION_DATA t)
{
    if (!driver || !path || !t || t->Version!=DXGKDDI_INTERFACE_VERSION ||
        t->DxgkDdiPresentDisplayOnly || !t->DxgkDdiAddDevice ||
        !t->DxgkDdiStartDevice || !t->DxgkDdiStopDevice || !t->DxgkDdiRemoveDevice ||
        !t->DxgkDdiDispatchIoRequest || !t->DxgkDdiQueryChildRelations ||
        !t->DxgkDdiQueryChildStatus || !t->DxgkDdiQueryDeviceDescriptor ||
        !t->DxgkDdiSetPowerState || !t->DxgkDdiResetDevice || !t->DxgkDdiUnload ||
        !t->DxgkDdiQueryInterface || !t->DxgkDdiQueryAdapterInfo ||
        !t->DxgkDdiIsSupportedVidPn || !t->DxgkDdiEnumVidPnCofuncModality ||
        !t->DxgkDdiSetVidPnSourceVisibility || !t->DxgkDdiCommitVidPn ||
        !t->DxgkDdiUpdateActiveVidPnPresentPath || !t->DxgkDdiRecommendMonitorModes ||
        !t->DxgkDdiQueryVidPnHWCapability ||
        !t->DxgkDdiStopDeviceAndReleasePostDisplayOwnership ||
        !t->DxgkDdiSystemDisplayEnable || !t->DxgkDdiSystemDisplayWrite)
        return STATUS_INVALID_PARAMETER;
    t->DxgkDdiPresentDisplayOnly=A730PresentDisplayOnly;
    NTSTATUS st=DxgkInitializeDisplayOnlyDriver(driver,path,t);
    if (!NT_SUCCESS(st)) t->DxgkDdiPresentDisplayOnly=NULL;
    return st;
}
