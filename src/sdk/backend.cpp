#include "opensli_backend.h"
#include "../transport/link.hpp"

static_assert(OPENSLI_EVIDENCE_UNKNOWN == static_cast<int>(opensli::Evidence::Unknown), "evidence abi");
static_assert(OPENSLI_EVIDENCE_SIMULATED == static_cast<int>(opensli::Evidence::Simulated), "evidence abi");
static_assert(OPENSLI_EVIDENCE_DETECTED == static_cast<int>(opensli::Evidence::Detected), "evidence abi");
static_assert(OPENSLI_EVIDENCE_ACTIVATED == static_cast<int>(opensli::Evidence::Activated), "evidence abi");
static_assert(OPENSLI_EVIDENCE_VERIFIED == static_cast<int>(opensli::Evidence::Verified), "evidence abi");
static_assert(OPENSLI_EVIDENCE_HARDWARE_TESTED == static_cast<int>(opensli::Evidence::HardwareTested), "evidence abi");
static_assert(OPENSLI_BACKEND_ABI == 1, "backend abi");

int opensli_backend_abi(void) { return OPENSLI_BACKEND_ABI; }

const char* opensli_evidence_name(int evidence) {
    return opensli::evidence_label(static_cast<opensli::Evidence>(evidence));
}
