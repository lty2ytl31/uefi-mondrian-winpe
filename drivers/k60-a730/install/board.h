// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "status.h"
#include "../ib_wire.h"
#include "../render/frame.h"
#include "../kmd/a730.h"

struct k60_session;
int A730ExactResources(const struct a730_span *,unsigned);
NTSTATUS K60StartBoard(WDFDEVICE,struct k60_session **,struct k60_status *,
                       struct k60_diag *,const struct a730_blob *,const uint8_t *);
NTSTATUS K60StopBoard(struct k60_session **);
int K60BoardCurrent(struct k60_session *);
NTSTATUS K60ReadFrame(struct k60_session *,struct k60_frame *);
NTSTATUS K60Render(struct k60_session *,const struct k60_ib *,struct k60_pixels *);
