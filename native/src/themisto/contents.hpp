#ifndef THEMISTO_CONTENTS_HPP
#define THEMISTO_CONTENTS_HPP

#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

#include "adrastea/json.hpp"

namespace themisto
{
    // An error a Jupyter client is told as {"message": ...} with this HTTP status.
    class ApiError : public std::runtime_error
    {
    public:
        ApiError(int status, const std::string& message) : std::runtime_error(message), m_status(status) {}
        int status() const { return m_status; }

    private:
        int m_status;
    };

    // 403 for what the system does not allow, 507 when there is no room, else 500.
    int statusOf(const std::error_code& why);

    // The files under one folder, as a Jupyter Server's contents API gives
    // them (https://jupyter-server.readthedocs.io, "contents"): any file, as
    // text or base64; a notebook, to the clients that have them, is one whose
    // text is JSON. Paths are relative to the folder, '/' between the parts;
    // one that leads out of it, by ".." or a link, is not found.
    //
    // Every function returns the model the API answers with, and throws
    // ApiError.
    class Contents
    {
    public:
        explicit Contents(const std::filesystem::path& root);

        // type / format as asked for, or "" for whatever the file is.
        adrastea::json get(const std::string& path, bool withContent, const std::string& type = "", const std::string& format = "") const;
        // PUT: writes a file (in one piece, or in chunks) or makes a folder. `created` says whether it is new.
        adrastea::json save(const std::string& path, const adrastea::json& model, bool& created) const;
        // POST: a new "untitled" file or folder, or a copy, in the folder `path`.
        adrastea::json create(const std::string& path, const adrastea::json& model) const;
        adrastea::json rename(const std::string& path, const std::string& newPath) const;
        void remove(const std::string& path) const;

        // One checkpoint a file, "checkpoint", in .ipynb_checkpoints beside it (as Jupyter keeps them).
        adrastea::json checkpoints(const std::string& path) const;
        adrastea::json createCheckpoint(const std::string& path) const;
        void restoreCheckpoint(const std::string& path) const;
        void removeCheckpoint(const std::string& path) const;

        // The file on disk, which exists.
        std::filesystem::path file(const std::string& path) const;
        // The folder a kernel for the document `path` starts in: its own, or the root when that is not there.
        std::filesystem::path folderOf(const std::string& path) const;

        static std::string mimeType(const std::filesystem::path& path);

    private:
        std::filesystem::path resolve(const std::string& path) const;
        std::filesystem::path existing(const std::string& path) const;
        std::filesystem::path checkpointOf(const std::filesystem::path& file) const;
        adrastea::json model(const std::filesystem::path& file) const;
        std::string relative(const std::filesystem::path& file) const;

        std::filesystem::path m_root;
    };
}

#endif
