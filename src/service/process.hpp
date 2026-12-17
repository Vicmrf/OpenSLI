#pragma once
#include <string>

namespace opensli {

struct ProcessResult {
    int exit_code = -1;
    bool ran = false;
    bool timed_out = false;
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

ProcessResult run_bounded(const std::wstring& executable, const std::wstring& command, double budget_ms, size_t max_output);
ProcessResult run_llama(const LlamaRequest& request);
ProcessResult probe_comfy(const std::string& base_url, int timeout_ms);

}  // namespace opensli
