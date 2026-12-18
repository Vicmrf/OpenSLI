#pragma once
#include <atomic>
#include <string>

namespace opensli {

struct ProcessResult {
    int exit_code = -1;
    bool ran = false;
    bool timed_out = false;
    bool cancelled = false;
    std::string output;
    std::string error;
};

struct LlamaRequest {
    std::string executable;
    std::string model;
    std::string prompt;
    int max_tokens = 16;
    double budget_ms = 1000;
};

ProcessResult run_bounded(const std::wstring& executable, const std::wstring& command, double budget_ms, size_t max_output,
                           const std::atomic<bool>* cancel = nullptr);
ProcessResult run_llama(const LlamaRequest& request);
ProcessResult probe_comfy(const std::string& base_url, int timeout_ms);

// A workflow body is not submitted. The probe above is a loopback GET only.
inline ProcessResult reject_comfy_workflow() {
    ProcessResult result;
    result.error = "ComfyUI workflow submit is not enabled";
    return result;
}

}  // namespace opensli
