#ifndef ADRASTEA_SYSTEM_HPP
#define ADRASTEA_SYSTEM_HPP

#include <string>

#include "adrastea.hpp"

namespace adrastea 
{
	ADRASTEA_API
	std::string getTempDirectoryPath();

    ADRASTEA_API
    bool createDirectory(const std::string& path);

    ADRASTEA_API
    int getCurrentPid();

    ADRASTEA_API
    std::size_t getTmpHashSeed();

    ADRASTEA_API
    std::string getTmpPrefix(const std::string& process_name);

    ADRASTEA_API
    std::string executablePath();

    ADRASTEA_API
    std::string prefixPath();

    // For a kernel's main(), first of all: ends this process, and the programs it started, once the supervisor that
    // started it is gone, however that ended. Does nothing when no supervisor said how to tell (kParentPipe).
    ADRASTEA_API
    void endWithSupervisor();

    // The environment variable with the number of a file that is the reading end of a pipe. Only the supervisor has the
    // other end and never writes to it: the system closes it when the supervisor ends. (Not on Windows, where a job
    // object ends the kernels.)
    inline constexpr const char* kParentPipe = "JOVIAN_PARENT_PIPE";
}

#endif // !ADRASTEA_SYSTEM_HPP
