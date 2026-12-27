/* Copyright (c) 2026 Kripta Studios
 * SPDX-License-Identifier: AGPL-3.0-only */
/* KX: las de Arm y el seno de glibc sin FMA, para procesadores que no lo tienen, y las tablas de las dos variantes. */
#define KW_VARIANTE _sse2
#include "libm.h"


#define top12 kw_top12_exp
#define top16 kw_top16_exp
#define specialcase kw_specialcase_exp
#define checkint kw_checkint_exp
#define zeroinfnan kw_zeroinfnan_exp
#include "exp.c"

#include "kw_limpia.h"
#define top12 kw_top12_exp2
#define top16 kw_top16_exp2
#define specialcase kw_specialcase_exp2
#define checkint kw_checkint_exp2
#define zeroinfnan kw_zeroinfnan_exp2
#include "exp2.c"

#include "kw_limpia.h"
#define top12 kw_top12_log
#define top16 kw_top16_log
#define specialcase kw_specialcase_log
#define checkint kw_checkint_log
#define zeroinfnan kw_zeroinfnan_log
#include "log.c"

#include "kw_limpia.h"
#define top12 kw_top12_log2
#define top16 kw_top16_log2
#define specialcase kw_specialcase_log2
#define checkint kw_checkint_log2
#define zeroinfnan kw_zeroinfnan_log2
#include "log2.c"

#include "kw_limpia.h"
#define top12 kw_top12_pow
#define top16 kw_top16_pow
#define specialcase kw_specialcase_pow
#define checkint kw_checkint_pow
#define zeroinfnan kw_zeroinfnan_pow
#include "pow.c"

#include "kw_limpia.h"
#define top12 kw_top12_powf
#define top16 kw_top16_powf
#define specialcase kw_specialcase_powf
#define checkint kw_checkint_powf
#define zeroinfnan kw_zeroinfnan_powf
#include "powf.c"

#include "kw_limpia.h"
#include "sin.c"

#include "kw_limpia.h"
#include "exp_data.c"
#include "kw_limpia.h"
#include "exp2f_data.c"
#include "kw_limpia.h"
#include "log_data.c"
#include "kw_limpia.h"
#include "log2_data.c"
#include "kw_limpia.h"
#include "pow_data.c"
#include "kw_limpia.h"
#include "powf_data.c"
