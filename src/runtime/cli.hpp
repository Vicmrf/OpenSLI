#pragma once

namespace opensli {

// A requested command that finished without an earlier failure exits 0.
// No command exits 2. Failures return 1 before this is consulted.
inline int command_exit_code(bool requested_work) {
    return requested_work ? 0 : 2;
}

}  // namespace opensli
