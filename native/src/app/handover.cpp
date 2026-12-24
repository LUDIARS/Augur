// Domain: service-runtime
#include "app/handover.hpp"

#include "config/augur_config.hpp"
#include "support/files.hpp"

#include "lapilli/process.hpp"

#include <cerrno>
#include <cstring>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace augur {

Expected<int> hand_over(const std::string& name, const std::vector<std::string>& argv,
                        const Io& io) {
    if (!environment("AUGUR_NO_HANDOVER").empty())
        return Unexpected(failed("not ported to the C++ edition yet: " + name, 70));
    const auto node = lapilli::process::find_executable("node");
    if (!node)
        return Unexpected(
            failed("Node is needed for this command and was not found on PATH: " + name));
    std::vector<std::string> command{*node, resolve_path(io.home, "bin/augur-node.mjs")};
    command.insert(command.end(), argv.begin(), argv.end());
#ifdef _WIN32
    std::vector<std::wstring> wide;
    for (const std::string& part : command)
        wide.push_back(to_path(lapilli::process::quote_windows_argument(part)).wstring());
    std::vector<const wchar_t*> pointers;
    for (const std::wstring& part : wide) pointers.push_back(part.c_str());
    pointers.push_back(nullptr);
    const intptr_t code = _wspawnv(_P_WAIT, to_path(*node).c_str(), pointers.data());
    if (code >= 0) return static_cast<int>(code);
#else
    std::vector<char*> pointers;
    for (std::string& part : command) pointers.push_back(part.data());
    pointers.push_back(nullptr);
    execv(node->c_str(), pointers.data());
#endif
    return Unexpected(
        failed(std::string("cannot start the Node edition: ") + std::strerror(errno)));
}

} // namespace augur
