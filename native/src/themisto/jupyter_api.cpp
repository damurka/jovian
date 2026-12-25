#include "jupyter_api.hpp"

#include <algorithm>

#include "adrastea/guid.hpp"

#include "http_server.hpp"
#include "iso_time.hpp"

namespace themisto
{
    namespace fs = std::filesystem;

    namespace
    {
        // The Jupyter Server whose API this is. Clients read it to know what they can ask for.
        const char* const kApiVersion = "2.14.0";

        void send(httplib::Response& res, int status, const json& body)
        {
            res.status = status;
            // (a file's name may hold what is not text)
            res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
        }

        json bodyOf(const httplib::Request& req)
        {
            if (req.body.empty()) return json::object();
            json body = adrastea::parseJson(req.body, false);
            if (!body.is_object()) throw ApiError(400, "the body is not a JSON object");
            return body;
        }

        std::string text(const json& object, const char* name)
        {
            return object.is_object() && object.contains(name) && object[name].is_string() ? object[name].get<std::string>() : std::string();
        }

        // Turns what a handler throws into the answer Jupyter's clients expect.
        httplib::Server::Handler guarded(std::function<void(const httplib::Request&, httplib::Response&)> handler)
        {
            return [handler = std::move(handler)](const httplib::Request& req, httplib::Response& res) {
                try
                {
                    handler(req, res);
                }
                catch (const ApiError& e)
                {
                    send(res, e.status(), { { "message", e.what() }, { "reason", nullptr } });
                }
                catch (const std::filesystem::filesystem_error& e)
                {
                    send(res, statusOf(e.code()), { { "message", e.code().message() + ": " + e.path1().filename().string() }, { "reason", nullptr } });
                }
                catch (const std::exception& e)
                {
                    send(res, isWrongJson(e) ? 400 : 500, { { "message", e.what() }, { "reason", nullptr } });
                }
            };
        }
    }

    std::string regexEscape(const std::string& text)
    {
        std::string escaped;
        for (char c : text)
        {
            if (std::string("\\^$.|?*+()[]{}").find(c) != std::string::npos) escaped += '\\';
            escaped += c;
        }
        return escaped;
    }

    JupyterApi::JupyterApi(SessionRegistry& registry, Activity& activity, const std::string& rootDir)
        : m_registry(registry), m_activity(activity), m_contents(rootDir)
    {
    }

    std::string JupyterApi::startKernel(const std::string& name, const std::string& path, const std::string& owner)
    {
        SessionOptions options;
        options.owner = owner;
        options.kernelName = name.empty() ? m_registry.kernelSpecs().defaultName(m_registry.kernelSpecs().list()) : name;
        if (options.kernelName.empty()) throw ApiError(500, "no kernel is installed");
        if (!m_registry.kernelSpecs().find(options.kernelName)) throw ApiError(400, "no kernel named '" + options.kernelName + "' is installed");
        options.workingDirectory = m_contents.folderOf(path).string();
        std::string error;
        const std::string id = m_registry.createSession(options, error);
        if (id.empty()) throw ApiError(SessionRegistry::isLimit(error) ? 429 : 500, error);
        return id;
    }

    json JupyterApi::kernelModel(const std::string& id)
    {
        auto session = m_registry.getSession(id);
        if (!session) throw ApiError(404, "Kernel does not exist: " + id);
        const SessionOptions& options = session->options;
        return {
            { "id", id },
            { "name", options.kernelName.empty() ? "jovian-" + options.kernelType : options.kernelName },
            { "last_activity", isoTime(session->hub->lastActivity()) },
            { "execution_state", session->hub->executionState() },
            { "connections", session->hub->subscriberCount() }
        };
    }

    json JupyterApi::documentModel(const Document& document)
    {
        return {
            { "id", document.id },
            { "path", document.path },
            { "name", document.name },
            { "type", document.type },
            { "kernel", kernelModel(document.kernelId) },
            // what clients of the first notebooks still read
            { "notebook", { { "path", document.path }, { "name", document.name } } }
        };
    }

    JupyterApi::Document JupyterApi::documentById(const std::string& id)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto found = m_documents.find(id);
        if (found == m_documents.end() || !m_registry.getSession(found->second.kernelId)) throw ApiError(404, "Session not found: " + id);
        return found->second;
    }

    json JupyterApi::listDocuments()
    {
        std::vector<Document> documents;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            // a document whose kernel was shut down has no session any more
            std::erase_if(m_documents, [&](const auto& entry) { return !m_registry.getSession(entry.second.kernelId); });
            for (const auto& [id, document] : m_documents) documents.push_back(document);
        }
        json list = json::array();
        for (const Document& document : documents)
        {
            try { list.push_back(documentModel(document)); }
            catch (const ApiError&) { /* its kernel went just now */ }
        }
        return list;
    }

    json JupyterApi::createDocument(const json& body, const std::string& owner)
    {
        Document document;
        document.path = text(body, "path");
        document.name = text(body, "name");
        document.type = text(body, "type").empty() ? "notebook" : text(body, "type");
        if (document.path.empty()) throw ApiError(400, "no path was given");
        {
            // as in Jupyter, asking again for the same document gives the session it has
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& [id, other] : m_documents)
            {
                if (other.path == document.path && m_registry.getSession(other.kernelId)) return documentModel(other);
            }
        }
        const json kernel = body.value("kernel", json::object());
        document.kernelId = text(kernel, "id");
        if (document.kernelId.empty()) document.kernelId = startKernel(text(kernel, "name"), document.path, owner);
        else (void)kernelModel(document.kernelId); // 404 when it is not there
        document.id = adrastea::newGuid().toString();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_documents[document.id] = document;
        }
        return documentModel(document);
    }

    json JupyterApi::updateDocument(const std::string& id, const json& body, const std::string& owner)
    {
        Document document = documentById(id);
        if (body.contains("path")) document.path = text(body, "path");
        if (body.contains("name")) document.name = text(body, "name");
        if (body.contains("type")) document.type = text(body, "type");
        const json kernel = body.value("kernel", json::object());
        const std::string before = document.kernelId;
        if (const std::string kernelId = text(kernel, "id"); !kernelId.empty())
        {
            (void)kernelModel(kernelId);
            document.kernelId = kernelId;
        }
        else if (const std::string name = text(kernel, "name"); !name.empty())
        {
            document.kernelId = startKernel(name, document.path, owner);
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_documents[id] = document;
        }
        // the document's old kernel goes, as in Jupyter
        if (document.kernelId != before) m_registry.stopSession(before);
        return documentModel(document);
    }

    void JupyterApi::removeDocument(const std::string& id)
    {
        const Document document = documentById(id);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_documents.erase(id);
        }
        m_registry.stopSession(document.kernelId);
    }

    void JupyterApi::mount(httplib::Server& server, const std::string& base, std::function<Identity(const httplib::Request&)> identify)
    {
        m_base = base;
        const std::string api = regexEscape(base) + "api";
        using Req = httplib::Request;
        using Res = httplib::Response;

        server.Get(api + "/?", guarded([](const Req&, Res& res) { send(res, 200, { { "version", kApiVersion } }); }));

        server.Get(api + "/status", guarded([this](const Req&, Res& res) {
            const auto sessions = m_registry.sessions();
            send(res, 200, {
                { "started", isoTime(m_started) },
                { "last_activity", isoTime(std::chrono::system_clock::now() - std::chrono::milliseconds(m_activity.idleMs())) },
                { "connections", m_activity.openConnections() },
                { "kernels", sessions.size() },
                // (what a Jupyter Server has not: the page asks for variables and tables only here)
                { "themisto", true }
            });
        }));

        server.Get(api + "/me", guarded([identify](const Req& req, Res& res) {
            const std::string name = identify(req).name;
            send(res, 200, {
                { "identity", {
                    { "username", name }, { "name", name }, { "display_name", name },
                    { "initials", name.substr(0, 1) }, { "avatar_url", nullptr }, { "color", nullptr }
                } },
                { "permissions", json::object() }
            });
        }));

        // ---- kernelspecs ----
        auto specModel = [this](const KernelSpec& spec) {
            json resources = json::object();
            std::error_code ec;
            if (!spec.resourceDir.empty())
            {
                for (const auto& entry : fs::directory_iterator(spec.resourceDir, ec))
                {
                    const std::string file = entry.path().filename().string();
                    const std::string stem = entry.path().stem().string();
                    const std::string url = m_base + "kernelspecs/" + percentEncode(spec.name) + "/" + percentEncode(file);
                    if (stem.starts_with("logo-")) resources[stem] = url;
                    else if (file == "kernel.js" || file == "kernel.css") resources[file] = url;
                }
            }
            return json{
                { "name", spec.name },
                { "spec", {
                    { "argv", spec.argv }, { "env", spec.env }, { "display_name", spec.displayName }, { "language", spec.language },
                    { "interrupt_mode", spec.interruptMode }, { "metadata", spec.metadata }
                } },
                { "resources", resources }
            };
        };
        server.Get(api + "/kernelspecs", guarded([this, specModel](const Req&, Res& res) {
            json models = json::object();
            const auto specs = m_registry.kernelSpecs().list();
            for (const KernelSpec& spec : specs)
            {
                if (spec.usable) models[spec.name] = specModel(spec);
            }
            send(res, 200, { { "default", m_registry.kernelSpecs().defaultName(specs) }, { "kernelspecs", models } });
        }));
        server.Get(api + "/kernelspecs/([^/]+)", guarded([this, specModel](const Req& req, Res& res) {
            auto spec = m_registry.kernelSpecs().find(req.matches[1]);
            if (!spec) throw ApiError(404, "Kernel spec " + req.matches[1].str() + " not found");
            send(res, 200, specModel(*spec));
        }));
        server.Get(regexEscape(base) + "kernelspecs/([^/]+)/([^/]+)", guarded([this](const Req& req, Res& res) {
            auto spec = m_registry.kernelSpecs().find(req.matches[1]);
            if (!spec || spec->resourceDir.empty()) throw ApiError(404, "Kernel spec " + req.matches[1].str() + " not found");
            res.set_file_content(Contents(spec->resourceDir).file(req.matches[2]).string());
        }));

        // ---- kernels ----
        server.Get(api + "/kernels", guarded([this](const Req&, Res& res) {
            json list = json::array();
            for (const auto& session : m_registry.sessions())
            {
                try { list.push_back(kernelModel(session->id)); }
                catch (const ApiError&) { /* stopped just now */ }
            }
            send(res, 200, list);
        }));
        server.Post(api + "/kernels", guarded([this, identify](const Req& req, Res& res) {
            const json body = bodyOf(req);
            const std::string id = startKernel(text(body, "name"), text(body, "path"), identify(req).name);
            res.set_header("Location", m_base + "api/kernels/" + id);
            send(res, 201, kernelModel(id));
        }));
        server.Get(api + "/kernels/([^/]+)", guarded([this](const Req& req, Res& res) { send(res, 200, kernelModel(req.matches[1])); }));
        server.Delete(api + "/kernels/([^/]+)", guarded([this](const Req& req, Res& res) {
            if (!m_registry.stopSession(req.matches[1])) throw ApiError(404, "Kernel does not exist: " + req.matches[1].str());
            res.status = 204;
        }));
        server.Post(api + "/kernels/([^/]+)/interrupt", guarded([this](const Req& req, Res& res) {
            (void)kernelModel(req.matches[1]);
            if (!m_registry.sendInterrupt(req.matches[1], adrastea::newGuid().toString())) throw ApiError(500, "the kernel could not be interrupted");
            res.status = 204;
        }));
        server.Post(api + "/kernels/([^/]+)/restart", guarded([this](const Req& req, Res& res) {
            const std::string id = req.matches[1];
            (void)kernelModel(id);
            std::string error;
            if (m_registry.restartSession(id, error).empty()) throw ApiError(500, error);
            send(res, 200, kernelModel(id));
        }));

        // ---- sessions ----
        server.Get(api + "/sessions", guarded([this](const Req&, Res& res) { send(res, 200, listDocuments()); }));
        server.Post(api + "/sessions", guarded([this, identify](const Req& req, Res& res) { send(res, 201, createDocument(bodyOf(req), identify(req).name)); }));
        server.Get(api + "/sessions/([^/]+)", guarded([this](const Req& req, Res& res) { send(res, 200, documentModel(documentById(req.matches[1]))); }));
        server.Patch(api + "/sessions/([^/]+)", guarded([this, identify](const Req& req, Res& res) { send(res, 200, updateDocument(req.matches[1], bodyOf(req), identify(req).name)); }));
        server.Delete(api + "/sessions/([^/]+)", guarded([this](const Req& req, Res& res) {
            removeDocument(req.matches[1]);
            res.status = 204;
        }));

        // ---- contents (the checkpoints first: the rest of a path may hold anything) ----
        const std::string contents = api + "/contents";
        server.Get(contents + "/(.+)/checkpoints", guarded([this](const Req& req, Res& res) { send(res, 200, m_contents.checkpoints(req.matches[1])); }));
        server.Post(contents + "/(.+)/checkpoints", guarded([this](const Req& req, Res& res) { send(res, 201, m_contents.createCheckpoint(req.matches[1])); }));
        server.Post(contents + "/(.+)/checkpoints/checkpoint", guarded([this](const Req& req, Res& res) {
            m_contents.restoreCheckpoint(req.matches[1]);
            res.status = 204;
        }));
        server.Delete(contents + "/(.+)/checkpoints/checkpoint", guarded([this](const Req& req, Res& res) {
            m_contents.removeCheckpoint(req.matches[1]);
            res.status = 204;
        }));
        server.Get(contents + "/?(.*)", guarded([this](const Req& req, Res& res) {
            send(res, 200, m_contents.get(req.matches[1], req.get_param_value("content") != "0", req.get_param_value("type"), req.get_param_value("format")));
        }));
        server.Post(contents + "/?(.*)", guarded([this](const Req& req, Res& res) { send(res, 201, m_contents.create(req.matches[1], bodyOf(req))); }));
        server.Put(contents + "/(.+)", guarded([this](const Req& req, Res& res) {
            bool created = false;
            const json model = m_contents.save(req.matches[1], bodyOf(req), created);
            send(res, created ? 201 : 200, model);
        }));
        server.Patch(contents + "/(.+)", guarded([this](const Req& req, Res& res) {
            const std::string to = text(bodyOf(req), "path");
            if (to.empty()) throw ApiError(400, "no new path was given");
            send(res, 200, m_contents.rename(req.matches[1], to));
        }));
        server.Delete(contents + "/(.+)", guarded([this](const Req& req, Res& res) {
            m_contents.remove(req.matches[1]);
            res.status = 204;
        }));

        // The file itself, to download or show. Sandboxed: an HTML file someone put here must not act as this server's own page.
        server.Get(regexEscape(base) + "files/(.+)", guarded([this](const Req& req, Res& res) {
            const fs::path file = m_contents.file(req.matches[1]);
            res.set_header("Content-Security-Policy", "sandbox allow-scripts");
            res.set_header("X-Content-Type-Options", "nosniff");
            if (req.has_param("download")) res.set_header("Content-Disposition", "attachment; filename*=UTF-8''" + percentEncode(file.filename().string()));
            res.set_file_content(file.string(), Contents::mimeType(file));
        }));
    }
}
