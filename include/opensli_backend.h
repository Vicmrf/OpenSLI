#ifndef OPENSLI_BACKEND_H
#define OPENSLI_BACKEND_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPENSLI_BACKEND_ABI 1

/* Stock NVIDIA is the built-in adapter. The other ids are reserved for a
   later opt-in adapter. None of them are loaded by this header. */
#define OPENSLI_BACKEND_STOCK 0
#define OPENSLI_BACKEND_NVDRIVER 1
#define OPENSLI_BACKEND_AMD 2
#define OPENSLI_BACKEND_INTEL 3
#define OPENSLI_BACKEND_EXTERNAL 4

/* These values match opensli::Evidence. A caller must not raise one to look
   like a stronger measurement. */
#define OPENSLI_EVIDENCE_UNKNOWN 0
#define OPENSLI_EVIDENCE_SIMULATED 1
#define OPENSLI_EVIDENCE_DETECTED 2
#define OPENSLI_EVIDENCE_ACTIVATED 3
#define OPENSLI_EVIDENCE_VERIFIED 4
#define OPENSLI_EVIDENCE_HARDWARE_TESTED 5

int opensli_backend_abi(void);
const char* opensli_evidence_name(int evidence);

#ifdef __cplusplus
}
#endif

#endif
