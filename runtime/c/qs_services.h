/* Quarkstar offline-service, Security keychain and device-profile shims
 * (C runtime). Original code; no game data. Matches the reference runtime's
 * offline-by-default behavior: network calls fail fast, keychain lookup
 * reports errSecItemNotFound, and sysctl/uname expose a stable synthetic
 * iPhone5,1 profile (A4/A9).
 */
#ifndef QS_SERVICES_H
#define QS_SERVICES_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_loader.h"

typedef struct QsServices {
    uint32_t import_calls;
    uint32_t network_failures;
    uint32_t keychain_lookups;
    uint32_t sysctl_queries;
} QsServices;

void qs_services_init(QsServices *s);
/* Register offline network, Security keychain, device identity and process
 * id import shims. */
int qs_services_register_imports(QsImportBridge *b, QsServices *s);

#endif
