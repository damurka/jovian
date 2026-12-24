#include "contents.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

#include <openssl/evp.h>

#include "access.hpp"
#include "iso_time.hpp"

namespace themisto
{
    namespace fs = std::filesystem;
    using adrastea::json;

    int statusOf(const std::error_code& why)
    {
        if (why == std::errc::permission_denied || why == std::errc::operation_not_permitted || why == std::errc::read_only_file_system) return 403;
        if (why == std::errc::no_space_on_device || why == std::errc::file_too_large) return 507;
        return 500;
    }

    namespace
    {
        const char* const kCheckpointId = "checkpoint";

        [[noreturn]] void refused(const std::string& what, const std::error_code& why)
        {
            throw ApiError(statusOf(why), what + (why ? ": " + why.message() : std::string()));
        }

        std::error_code lastError()
        {
            return { errno, std::generic_category() };
        }

        std::string readFile(const fs::path& path)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file) throw ApiError(403, "the file can't be read: " + path.filename().string());
            std::ostringstream text;
            text << file.rdbuf();
            return std::move(text).str();
        }

        // Written beside the file and then put in its place: a failure half way leaves the old one.
        void writeFile(const fs::path& path, const std::string& data)
        {
            const fs::path temporary = path.parent_path() / (".~" + path.filename().string() + "." + access::newToken().substr(0, 8));
            {
                errno = 0;
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                if (file) file.write(data.data(), static_cast<std::streamsize>(data.size()));
                if (file) file.close();
                if (!file)
                {
                    const std::error_code why = lastError();
                    std::error_code ec;
                    fs::remove(temporary, ec);
                    refused("the file can't be written: " + path.filename().string(), why);
                }
            }
            std::error_code ec;
            if (fs::exists(path, ec)) fs::permissions(temporary, fs::status(path, ec).permissions(), ec);
            fs::rename(temporary, path, ec);
            if (ec)
            {
                const std::error_code why = ec;
                fs::remove(temporary, ec);
                refused("the file can't be written: " + path.filename().string(), why);
            }
        }

        std::string base64(const std::string& data)
        {
            std::string encoded(4 * ((data.size() + 2) / 3), '\0');
            EVP_EncodeBlock(reinterpret_cast<unsigned char*>(encoded.data()), reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()));
            return encoded;
        }

        std::string fromBase64(std::string text)
        {
            std::erase_if(text, [](unsigned char c) { return std::isspace(c); });
            if (text.size() % 4 != 0) throw ApiError(400, "the content is not base64");
            std::string data(text.size() / 4 * 3, '\0');
            const int size = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(data.data()), reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
            if (size < 0) throw ApiError(400, "the content is not base64");
            std::size_t padding = 0;
            while (padding < 2 && padding < text.size() && text[text.size() - 1 - padding] == '=') ++padding;
            data.resize(static_cast<std::size_t>(size) - padding);
            return data;
        }

        bool isUtf8(const std::string& text)
        {
            // what the JSON library itself would refuse to write
            try { (void)json(text).dump(); return true; }
            catch (const json::type_error&) { return false; }
        }

        std::string extensionOf(const fs::path& path)
        {
            std::string extension = path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return extension;
        }

        std::string timeOf(const fs::path& path)
        {
            std::error_code ec;
            const auto written = fs::last_write_time(path, ec);
            if (ec) return isoTime({});
            // clock_cast is not everywhere yet. The clocks are whole seconds apart, always the same: worked out once, so
            // that a file nobody writes keeps its time to the last digit (clients compare it to see who wrote it).
            static const auto apart = std::chrono::round<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch() - fs::file_time_type::clock::now().time_since_epoch());
            return isoTime(std::chrono::system_clock::time_point(
                std::chrono::duration_cast<std::chrono::system_clock::duration>(written.time_since_epoch() + apart)));
        }

        bool sameFile(const fs::path& a, const fs::path& b)
        {
            std::error_code ec;
            return fs::equivalent(a, b, ec);
        }
    }

    Contents::Contents(const fs::path& root) : m_root(fs::canonical(root)) {}

    fs::path Contents::resolve(const std::string& path) const
    {
        fs::path resolved = m_root;
        std::stringstream parts(path);
        for (std::string part; std::getline(parts, part, '/');)
        {
            if (part.empty() || part == ".") continue;
            // '\' and ':' are Windows' own ways to say "elsewhere" (and to name a file's hidden streams)
#ifdef _WIN32
            const bool elsewhere = part.find_first_of("\\:") != std::string::npos;
#else
            const bool elsewhere = false;
#endif
            if (part == ".." || elsewhere || part.find('\0') != std::string::npos) throw ApiError(404, "no such file or folder: " + path);
            resolved /= part;
        }
        // a link inside the folder may lead out of it
        std::error_code ec;
        const fs::path real = fs::weakly_canonical(resolved, ec);
        const auto [rootEnd, end] = std::mismatch(m_root.begin(), m_root.end(), real.begin(), real.end());
        if (ec || rootEnd != m_root.end()) throw ApiError(404, "no such file or folder: " + path);
        return resolved;
    }

    fs::path Contents::existing(const std::string& path) const
    {
        fs::path resolved = resolve(path);
        std::error_code ec;
        if (!fs::exists(resolved, ec)) throw ApiError(404, "no such file or folder: " + path);
        return resolved;
    }

    fs::path Contents::file(const std::string& path) const
    {
        fs::path resolved = existing(path);
        if (!fs::is_regular_file(resolved)) throw ApiError(400, "not a file: " + path);
        return resolved;
    }

    fs::path Contents::folderOf(const std::string& path) const
    {
        try
        {
            fs::path resolved = resolve(path);
            if (fs::is_directory(resolved)) return resolved;
            if (fs::is_directory(resolved.parent_path())) return resolved.parent_path();
        }
        catch (const std::exception&) { /* a console's path, say, that is no file's */ }
        return m_root;
    }

    std::string Contents::relative(const fs::path& file) const
    {
        const std::string path = file.lexically_relative(m_root).generic_string();
        return path == "." ? "" : path;
    }

    json Contents::model(const fs::path& file) const
    {
        const bool folder = fs::is_directory(file);
        std::error_code ec;
        const auto size = folder ? 0 : fs::file_size(file, ec);
        const std::string time = timeOf(file);
        return {
            { "name", file == m_root ? "" : file.filename().string() },
            { "path", relative(file) },
            { "type", folder ? "directory" : extensionOf(file) == ".ipynb" ? "notebook" : "file" },
            { "last_modified", time },
            { "created", time },
            { "size", folder || ec ? json(nullptr) : json(size) },
            { "writable", (fs::status(file, ec).permissions() & fs::perms::owner_write) != fs::perms::none },
            { "mimetype", nullptr },
            { "format", nullptr },
            { "content", nullptr },
            { "hash", nullptr },
            { "hash_algorithm", nullptr }
        };
    }

    json Contents::get(const std::string& path, bool withContent, const std::string& type, const std::string& format) const
    {
        const fs::path found = existing(path);
        json result = model(found);
        const bool folder = result["type"] == "directory";
        if (folder != (type == "directory") && !type.empty())
        {
            throw ApiError(400, path + (folder ? " is a folder, not a " + type : std::string(" is not a folder")));
        }

        // (reading a pipe would wait for whoever writes to it)
        if (!folder && !fs::is_regular_file(found)) throw ApiError(400, "not a file: " + path);

        if (folder)
        {
            if (!withContent) return result;
            json entries = json::array();
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(found, fs::directory_options::skip_permission_denied, ec))
            {
                try
                {
                    if (entry.path().filename().string().starts_with('.')) continue; // hidden
                    if (entry.is_directory() || entry.is_regular_file()) entries.push_back(model(entry.path()));
                }
                catch (const std::exception&) { /* gone meanwhile, or a name that is not text */ }
            }
            result["content"] = std::move(entries);
            result["format"] = "json";
            return result;
        }

        // asked for as a plain file, a notebook is its text
        const bool notebook = type.empty() ? result["type"] == "notebook" : type == "notebook";
        result["type"] = notebook ? "notebook" : "file";
        if (!notebook) result["mimetype"] = mimeType(found);
        if (!withContent) return result;

        std::string data = readFile(found);
        if (notebook)
        {
            json content = adrastea::parseJson(data, false);
            if (!content.is_object()) throw ApiError(400, "not a notebook: " + path);
            result["content"] = std::move(content);
            result["format"] = "json";
            return result;
        }
        const bool text = format != "base64" && isUtf8(data);
        if (format == "text" && !text) throw ApiError(400, path + " is not UTF-8 text");
        result["content"] = text ? std::move(data) : base64(data);
        result["format"] = text ? "text" : "base64";
        return result;
    }

    json Contents::save(const std::string& path, const json& given, bool& created) const
    {
        const fs::path target = resolve(path);
        if (target == m_root) throw ApiError(400, "a name is needed");
        if (!fs::is_directory(target.parent_path())) throw ApiError(404, "no such folder: " + relative(target.parent_path()));
        created = !fs::exists(target);
        const std::string type = given.value("type", "file");
        if (type == "directory")
        {
            if (!created && !fs::is_directory(target)) throw ApiError(400, path + " is a file");
            fs::create_directory(target);
            return get(path, false);
        }
        if (fs::is_directory(target)) throw ApiError(400, path + " is a folder");
        if (!created && !fs::is_regular_file(target)) throw ApiError(400, "not a file: " + path);
        if (!given.contains("content") || given["content"].is_null()) throw ApiError(400, "no content was given");

        const json& content = given["content"];
        const std::string format = given.value("format", content.is_string() ? "text" : "json");
        std::string data;
        if (type == "notebook" || format == "json") data = content.is_string() ? content.get<std::string>() : content.dump(1) + "\n";
        else if (!content.is_string()) throw ApiError(400, "the content must be a string");
        else if (format == "base64") data = fromBase64(content.get<std::string>());
        else data = content.get<std::string>();

        // A large file comes in pieces: 1, 2, ... and -1 for the last.
        const int chunk = given.contains("chunk") && given["chunk"].is_number_integer() ? given["chunk"].get<int>() : 0;
        if (chunk == 0)
        {
            writeFile(target, data);
        }
        else
        {
            errno = 0;
            std::ofstream file(target, std::ios::binary | (chunk == 1 ? std::ios::trunc : std::ios::app));
            if (file) file.write(data.data(), static_cast<std::streamsize>(data.size()));
            if (file) file.close();
            if (!file) refused("the file can't be written: " + path, lastError());
        }
        return get(path, false, type == "notebook" ? "notebook" : "");
    }

    json Contents::create(const std::string& path, const json& given) const
    {
        const fs::path folder = existing(path);
        if (!fs::is_directory(folder)) throw ApiError(400, path + " is not a folder");
        // the first of name, name1, name2 ... that is free
        auto freeName = [&](const std::string& stem, const std::string& extension) {
            for (int n = 0;; ++n)
            {
                fs::path candidate = folder / (stem + (n == 0 ? "" : std::to_string(n)) + extension);
                if (!fs::exists(candidate)) return candidate;
            }
        };

        if (given.contains("copy_from") && given["copy_from"].is_string())
        {
            const fs::path source = file(given["copy_from"].get<std::string>());
            const fs::path copy = freeName(source.stem().string() + "-Copy", source.extension().string());
            fs::copy_file(source, copy);
            return get(relative(copy), false);
        }

        const std::string type = given.value("type", "file");
        if (type == "directory")
        {
            const fs::path made = freeName("Untitled Folder", "");
            fs::create_directory(made);
            return get(relative(made), false);
        }
        if (type == "notebook")
        {
            const json empty = { { "cells", json::array() }, { "metadata", json::object() }, { "nbformat", 4 }, { "nbformat_minor", 5 } };
            const fs::path made = freeName("Untitled", ".ipynb");
            writeFile(made, empty.dump(1) + "\n");
            return get(relative(made), false);
        }
        const std::string extension = given.contains("ext") && given["ext"].is_string() ? given["ext"].get<std::string>() : ".txt";
        if (extension.find_first_of("/\\:") != std::string::npos) throw ApiError(400, "not a file extension: " + extension);
        const fs::path made = freeName("untitled", extension.empty() || extension.front() == '.' ? extension : "." + extension);
        writeFile(made, "");
        return get(relative(made), false);
    }

    json Contents::rename(const std::string& path, const std::string& newPath) const
    {
        const fs::path from = existing(path);
        const fs::path to = resolve(newPath);
        if (from == m_root || to == m_root) throw ApiError(400, "the top folder can't be renamed");
        // (a change of upper and lower case only finds itself there, on Windows and macOS)
        if (fs::exists(to) && !sameFile(from, to)) throw ApiError(409, newPath + " already exists");
        const fs::path checkpoint = checkpointOf(from);
        std::error_code ec;
        fs::rename(from, to, ec);
        if (ec) refused("can't rename " + path, ec);
        if (fs::is_regular_file(checkpoint, ec))
        {
            const fs::path moved = checkpointOf(to);
            fs::create_directories(moved.parent_path(), ec);
            fs::rename(checkpoint, moved, ec);
        }
        return get(newPath, false);
    }

    void Contents::remove(const std::string& path) const
    {
        const fs::path found = existing(path);
        if (found == m_root) throw ApiError(400, "the top folder can't be deleted");
        std::error_code ec;
        if (fs::is_directory(found))
        {
            // As Jupyter: a folder with something in it is not deleted by one request. (Checkpoints don't count.)
            for (const auto& entry : fs::directory_iterator(found))
            {
                if (entry.path().filename() != ".ipynb_checkpoints") throw ApiError(400, "the folder is not empty: " + path);
            }
            fs::remove_all(found, ec);
        }
        else
        {
            fs::remove(checkpointOf(found), ec);
            fs::remove(found, ec);
        }
        if (ec) refused("can't delete " + path, ec);
    }

    fs::path Contents::checkpointOf(const fs::path& file) const
    {
        return file.parent_path() / ".ipynb_checkpoints" / (file.stem().string() + "-checkpoint" + file.extension().string());
    }

    json Contents::checkpoints(const std::string& path) const
    {
        const fs::path checkpoint = checkpointOf(file(path));
        std::error_code ec;
        if (!fs::is_regular_file(checkpoint, ec)) return json::array();
        return json::array({ { { "id", kCheckpointId }, { "last_modified", timeOf(checkpoint) } } });
    }

    json Contents::createCheckpoint(const std::string& path) const
    {
        const fs::path source = file(path);
        const fs::path checkpoint = checkpointOf(source);
        fs::create_directories(checkpoint.parent_path());
        fs::copy_file(source, checkpoint, fs::copy_options::overwrite_existing);
        fs::last_write_time(checkpoint, fs::file_time_type::clock::now());
        return { { "id", kCheckpointId }, { "last_modified", timeOf(checkpoint) } };
    }

    void Contents::restoreCheckpoint(const std::string& path) const
    {
        const fs::path target = file(path);
        const fs::path checkpoint = checkpointOf(target);
        if (!fs::is_regular_file(checkpoint)) throw ApiError(404, path + " has no checkpoint");
        fs::copy_file(checkpoint, target, fs::copy_options::overwrite_existing);
    }

    void Contents::removeCheckpoint(const std::string& path) const
    {
        const fs::path checkpoint = checkpointOf(file(path));
        if (!fs::is_regular_file(checkpoint)) throw ApiError(404, path + " has no checkpoint");
        fs::remove(checkpoint);
    }

    std::string Contents::mimeType(const fs::path& path)
    {
        static const std::map<std::string, std::string> types = {
            { ".txt", "text/plain" }, { ".r", "text/x-rsrc" }, { ".py", "text/x-python" }, { ".do", "text/x-stata" },
            { ".md", "text/markdown" }, { ".csv", "text/csv" }, { ".html", "text/html" }, { ".css", "text/css" },
            { ".js", "text/javascript" }, { ".json", "application/json" }, { ".xml", "application/xml" },
            { ".yml", "application/yaml" }, { ".yaml", "application/yaml" }, { ".pdf", "application/pdf" },
            { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".gif", "image/gif" },
            { ".svg", "image/svg+xml" }, { ".webp", "image/webp" }, { ".woff2", "font/woff2" }, { ".zip", "application/zip" }, { ".ipynb", "application/x-ipynb+json" }
        };
        auto type = types.find(extensionOf(path));
        return type == types.end() ? "application/octet-stream" : type->second;
    }
}
