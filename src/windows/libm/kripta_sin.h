/* Copyright (c) 2026 Kripta Studios
 * SPDX-License-Identifier: AGPL-3.0-only */
/* KX: lo que comparten sin.c, en sus dos variantes, y sin_data.c. */
#pragma once
#include "libm.h"

typedef int int4;
typedef union { int4 i[2]; double x; } mynumber;
extern const mynumber kw_sincostab[440]; /* de cuatro en cuatro: seno y coseno, cada uno con lo que le falta */
int kw_branred(double x, double *a, double *aa);
