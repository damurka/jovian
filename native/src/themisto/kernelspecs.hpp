#ifndef THEMISTO_KERNELSPECS_HPP
#define THEMISTO_KERNELSPECS_HPP

#include <array>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "adrastea/json.hpp"

#include "runtimes.hpp"

namespace themisto
{
    // A kernel that can be started by name: one installed for Jupyter (a
    // kernels/<name>/kernel.json), or one of Jovian's own.
    struct KernelSpec
    {
        std::string name;        // its folder's name ("python3", "ir"), or "jovian-r" ...
        std::string displayName; // "Python 3 (ipykernel)"
        std::string language;
        // What SessionOptions::kernelType it is: "jupyter", or "r" / "python" / "stata" for Jovian's own.
        std::string kernelType = "jupyter";

        // "jupyter": its command, "{resource_dir}" filled in and the executable resolved on PATH.
        std::vector<std::string> argv;
        std::map<std::string, std::string> env;
        std::string interruptMode = "signal"; // or "message"
        adrastea::json metadata = adrastea::json::object();
        // Its folder (logos, kernel.js); empty for Jovian's own.
        std::filesystem::path resourceDir;

        // Whether it can be started; `problem` says why not.
        bool usable = true;
        std::string problem;
    };

    // The folders Jupyter looks in for kernelspecs, in its order:
    // $JUPYTER_PATH's, the user's data folder, `pythonPrefix`'s (where
    // `pip install ipykernel` puts one), then the system's.
    std::vector<std::filesystem::path> jupyterKernelDirs(const std::string& pythonPrefix = "");

    // Every kernelspec in `dirs`, the first of a name winning, as in Jupyter.
    // Unreadable kernel.json files are skipped.
    std::vector<KernelSpec> readKernelSpecs(const std::vector<std::filesystem::path>& dirs);

    // The first `command` on PATH (with PATHEXT on Windows); an absolute path if it exists.
    std::optional<std::filesystem::path> findOnPath(const std::string& command);

    // What a client asks this machine for, by name: "r", "python", "stata"
    // (see findRuntimes()), "ark" ({"path"}) or "jupyter" ({"kernels"}, those
    // outside any Python environment). Nothing for any other name.
    std::optional<adrastea::json> findInstalled(const std::string& what, const std::string& home, const std::string& minVersion);

    // What this machine can run. The R, Python and Stata found are remembered;
    // the kernel.json files are read each time, so that a kernel installed
    // meanwhile is found.
    class KernelSpecs
    {
    public:
        // `jovianKernels`: the kernelTypes ("r", "python", "stata") this supervisor has an executable for.
        explicit KernelSpecs(std::vector<std::string> jovianKernels);

        std::vector<KernelSpec> list();
        std::optional<KernelSpec> find(const std::string& name);
        // What a client that names no kernel gets: "python3" if there is one, else the first usable.
        std::string defaultName(const std::vector<KernelSpec>& specs) const;

        // The R, Python or Stata of a session that names none (see defaultInstallation()).
        std::optional<Installation> runtime(RuntimeKind kind);

    private:
        // The environment of the Python on PATH, where kernelspecs are installed too.
        std::string pythonPrefix();

        struct Found
        {
            std::mutex mutex;
            std::optional<Installation> installation;
        };

        std::vector<std::string> m_jovianKernels;
        std::array<Found, 3> m_found; // by RuntimeKind
        std::mutex m_prefixMutex;
        std::string m_pythonPrefix;
    };
}

#endif
