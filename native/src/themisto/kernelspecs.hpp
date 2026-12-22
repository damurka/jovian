#ifndef THEMISTO_KERNELSPECS_HPP
#define THEMISTO_KERNELSPECS_HPP

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "adrastea/json.hpp"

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

        // Jovian's own: the R, Python or Stata installation it runs.
        std::string home;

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

    // What this machine can run. Asks for the installed R, Python and Stata
    // once; reads the kernel.json files each time, so that a kernel installed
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

    private:
        void probe();

        std::vector<std::string> m_jovianKernels;
        std::mutex m_mutex;
        bool m_probed = false;
        std::string m_pythonPrefix;
        std::map<std::string, std::string> m_homes; // kernelType -> installation
    };
}

#endif
