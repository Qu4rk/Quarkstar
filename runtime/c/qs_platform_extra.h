/* Quarkstar extended platform import shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the remaining
 * callable platform imports not covered by qs_libc_extra / qs_foundation /
 * qs_services: CoreGraphics geometry and context stubs, CFString/CFURL/
 * CFNetwork/CFStream fail-fast shims, CommonCrypto stubs, selector string
 * helpers and the remaining libc/Darwin/Mach names.
 */
#ifndef QS_PLATFORM_EXTRA_H
#define QS_PLATFORM_EXTRA_H

#include "qs_exec.h"
#include "qs_foundation.h"
#include "qs_libc.h"

/* Register the extended platform import names on bridge b. */
int qs_platform_register_extra(QsImportBridge *b, QsFoundation *f, QsLibc *lc);

#endif
