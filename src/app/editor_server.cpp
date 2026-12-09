// editor_server.cpp - see editor_server.hpp
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "editor_server.hpp"
#include "../loaders/import.hpp"
#include "../game/data/save.hpp"
#include "../game/data/settings.hpp"
#include "../game/frontend/fe_strings.hpp"
#include "../mods/script_host.hpp"
#include "../mods/script_check.hpp"
#include <mutex>
#include "../engine/audio/audio.hpp"
#include "../engine/audio/audio_registry.hpp"
#include "../mods/mod_loader.hpp"
#include "../mods/export_base.hpp"
#include "../engine/audio/midi_export.hpp"

namespace
{
    namespace fs = std::filesystem;

    const std::string &editorPage()
    {
        static const std::string page = []
        {
            static const char *const chunks[] = {
#include "editor_page.inc"
            };
            std::string s;
            for (const char *c : chunks)
                s += c;
            return s;
        }();
        return page;
    }

    std::string jsonStr(const std::string &s)
    {
        std::string o = "\"";
        for (unsigned char c : s)
        {
            if (c == '"' || c == '\\')
                o += '\\', o += char(c);
            else if (c < 0x20)
            {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                o += b;
            }
            else
                o += char(c);
        }
        return o + "\"";
    }

    std::string urlDecode(const std::string &s)
    {
        std::string o;
        for (size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] == '%' && i + 2 < s.size() + 0 && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2]))
            {
                o += char(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
                i += 2;
            }
            else
                o += s[i];
        }
        return o;
    }

    // "a/b/c" -> root / a / b / c, or an empty path when any part could leave the folder
    fs::path safeJoin(const fs::path &root, const std::string &rel)
    {
        fs::path p = root;
        std::stringstream ss(rel);
        std::string seg;
        while (std::getline(ss, seg, '/'))
        {
            if (seg.empty())
                continue;
            if (seg == "." || seg == ".." || seg.find_first_of("\\:*?\"<>|") != std::string::npos)
                return {};
            for (unsigned char c : seg)
                if (c < 0x20)
                    return {};
            p /= fs::u8path(seg);
        }
        return p;
    }

    const char *mime(const fs::path &p)
    {
        std::string e = p.extension().string();
        for (char &c : e)
            c = char(std::tolower((unsigned char)c));
        if (e == ".png")
            return "image/png";
        if (e == ".json")
            return "application/json";
        if (e == ".html")
            return "text/html; charset=utf-8";
        if (e == ".txt" || e == ".md" || e == ".lua")
            return "text/plain; charset=utf-8";
        if (e == ".ogg")
            return "audio/ogg";
        if (e == ".wav")
            return "audio/wav";
        return "application/octet-stream";
    }

    struct Req
    {
        std::string method, target, host, origin, body;
    };

    bool readReq(SOCKET c, Req &r)
    {
        std::string buf;
        char tmp[8192];
        size_t headEnd = std::string::npos;
        while (headEnd == std::string::npos)
        {
            const int n = recv(c, tmp, sizeof tmp, 0);
            if (n <= 0)
                return false;
            buf.append(tmp, size_t(n));
            headEnd = buf.find("\r\n\r\n");
            if (buf.size() > 65536 && headEnd == std::string::npos)
                return false;
        }
        std::istringstream hs(buf.substr(0, headEnd));
        std::string line, version;
        std::getline(hs, line);
        std::istringstream rl(line);
        rl >> r.method >> r.target >> version;
        size_t len = 0;
        while (std::getline(hs, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            const size_t colon = line.find(':');
            if (colon == std::string::npos)
                continue;
            std::string k = line.substr(0, colon), v = line.substr(colon + 1);
            while (!v.empty() && v.front() == ' ')
                v.erase(v.begin());
            for (char &ch : k)
                ch = char(std::tolower((unsigned char)ch));
            if (k == "host")
                r.host = v;
            else if (k == "origin")
                r.origin = v;
            else if (k == "content-length")
                len = size_t(std::strtoull(v.c_str(), nullptr, 10));
        }
        if (len > (64u << 20))
            return false;
        r.body = buf.substr(headEnd + 4);
        while (r.body.size() < len)
        {
            const int n = recv(c, tmp, sizeof tmp, 0);
            if (n <= 0)
                return false;
            r.body.append(tmp, size_t(n));
        }
        r.body.resize(len);
        return true;
    }

    void reply(SOCKET c, int code, const char *type, const std::string &body, bool head = false)
    {
        const char *what = code == 200 ? "OK" : code == 204 ? "No Content" : code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Error";
        std::string h = "HTTP/1.1 " + std::to_string(code) + " " + what + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
                        "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n";
        if (!head)
            h += body;
        size_t off = 0;
        while (off < h.size())
        {
            const int n = send(c, h.data() + off, int(h.size() - off), 0);
            if (n <= 0)
                break;
            off += size_t(n);
        }
    }

    // Loads the game's data and every mod the way the game does, and reports what is wrong (the same check as `--validate-mods`), as JSON
    std::string validateMods(const std::string &romPath)
    {
        static std::mutex mu;
        std::lock_guard<std::mutex> lock(mu);
        auto list = [](const std::vector<std::string> &v)
        {
            std::string o = "[";
            for (size_t i = 0; i < v.size(); ++i)
                o += (i ? "," : "") + jsonStr(v[i]);
            return o + "]";
        };
        try
        {
            gp::Rom rom(romPath);
            gp::ContentDB db;
            gp::importRom(rom, db, 0);
            gp::fe::importFeStrings(db);
            gp::ModReport rep = gp::importMods(db, "mods");
            gp::ScriptHost scripts;
            if (rep.ok())
                gp::checkModScripts(db, rep, scripts, "mods");
            return "{\"loaded\":" + list(rep.loaded) + ",\"errors\":" + list(rep.errors) + ",\"warnings\":" + list(rep.warnings) + "}";
        }
        catch (const std::exception &e)
        {
            return "{\"loaded\":[],\"errors\":[" + jsonStr(std::string("could not check: ") + e.what()) + "],\"warnings\":[]}";
        }
    }

    // Does this Lua compile? (a syntax check only: nothing runs) -> {"ok":true} or {"ok":false,"error":"script:12: ... near ..."}
    std::string lintLua(const std::string &code)
    {
        lua_State *L = luaL_newstate();
        const bool ok = luaL_loadbufferx(L, code.data(), code.size(), "=script", "t") == LUA_OK;
        const std::string msg = ok ? "" : (lua_tostring(L, -1) ? lua_tostring(L, -1) : "error");
        lua_close(L);
        return std::string("{\"ok\":") + (ok ? "true" : "false") + ",\"error\":" + jsonStr(msg) + "}";
    }

    // Starts the game on its own save folder (editor_test/: a fresh pet, settings copied from the real ones, so the real save is never touched), in the area
    // given, watching mods/ so it reloads when the editor saves. A game started earlier is closed first.
    bool runGame(const std::string &romPath, const std::string &areaId, int px = -1, int py = -1)
    {
        static HANDLE child = nullptr;
        if (child)
        {
            TerminateProcess(child, 0);
            WaitForSingleObject(child, 2000);
            CloseHandle(child);
            child = nullptr;
        }
        std::error_code ec;
        fs::create_directories("editor_test", ec);
        fs::copy_file(gp::settingsPath(), "editor_test/settings.txt", fs::copy_options::overwrite_existing, ec);
        char exe[MAX_PATH];
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        std::string cmd = "\"" + std::string(exe) + "\" \"" + romPath + "\" --slot 0 --data editor_test --watch --smooth";
        if (!areaId.empty())
            cmd += " --area-id \"" + areaId + "\"";
        if (px >= 0 && py >= 0)
            cmd += " --start-x " + std::to_string(px) + " --start-y " + std::to_string(py);
        // the game's output goes to editor_test/game.log, which the page shows
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE logf = CreateFileA("editor_test/game.log", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOA si{};
        si.cb = sizeof si;
        if (logf != INVALID_HANDLE_VALUE)
        {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = si.hStdError = logf;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        }
        PROCESS_INFORMATION pi{};
        std::vector<char> line(cmd.begin(), cmd.end());
        line.push_back(0);
        const bool made = CreateProcessA(nullptr, line.data(), nullptr, nullptr, logf != INVALID_HANDLE_VALUE, 0, nullptr, nullptr, &si, &pi);
        if (logf != INVALID_HANDLE_VALUE)
            CloseHandle(logf);
        if (!made)
            return false;
        CloseHandle(pi.hThread);
        child = pi.hProcess;
        return true;
    }

    // A MIDI file (the composer's) as sound: the game's own audio code renders it with the ROM's and the mods' instruments. The ROM and the mods are kept
    // loaded between calls (the mods are read again when something under mods/ changes), so a note takes a fraction of a second.
    // Returns the WAV bytes, or "" and what went wrong in `why`.
    std::string renderMidi(const std::string &romPath, const std::string &midi, std::string &why)
    {
        static std::mutex lock;
        static std::unique_ptr<gp::Rom> rom;
        static std::string modsSig;
        std::lock_guard<std::mutex> g(lock);
        try
        {
            std::error_code ec;
            if (!rom)
            {
                rom = std::make_unique<gp::Rom>(romPath);
                gp::audio().setRom(*rom);
            }
            std::string sig; // what is under mods/: names, sizes, times
            for (const auto &e : fs::recursive_directory_iterator("mods", fs::directory_options::skip_permission_denied, ec))
                if (e.is_regular_file(ec))
                    sig += e.path().string() + "|" + std::to_string(e.file_size(ec)) + "|" + std::to_string(e.last_write_time(ec).time_since_epoch().count()) + ";";
            if (sig != modsSig)
            {
                gp::ContentDB db; // (empty: a mod's instruments and drums do not need the base game)
                gp::importMods(db, "mods");
                modsSig = sig;
            }
            fs::create_directories("editor_test", ec);
            const std::string in = "editor_test/compose.mid", out = "editor_test/compose.wav";
            {
                std::ofstream f(in, std::ios::binary | std::ios::trunc);
                f.write(midi.data(), std::streamsize(midi.size()));
            }
            gp::ModSound ms;
            ms.id = "composer";
            ms.path = in;
            ms.midi = true;
            ms.gmNumbers = false; // the composer writes the ROM's own numbers
            gp::PcmData pcm;
            if (!gp::audio().renderMidiFile(ms, pcm, why))
                return std::string();
            if (!gp::writeWav16(out, pcm.pcm, pcm.rate, pcm.channels))
                return why = "could not write the sound", std::string();
            std::ifstream f(out, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }
        catch (const std::exception &e)
        {
            return why = e.what(), std::string();
        }
    }

    struct Server
    {
        std::string token, romName, romPath;
        fs::path cacheDir, modsDir;
        int port = 0;

        // root name -> folder; only mods can be written
        fs::path rootOf(const std::string &name) const { return name == "base" ? cacheDir : name == "mods" ? modsDir : fs::path(); }

        void handle(SOCKET c)
        {
            DWORD tv = 15000;
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof tv);
            Req r;
            if (!readReq(c, r))
            {
                closesocket(c);
                return;
            }
            serve(c, r);
            closesocket(c);
        }

        void serve(SOCKET c, const Req &r)
        {
            const std::string h1 = "127.0.0.1:" + std::to_string(port), h2 = "localhost:" + std::to_string(port);
            if (r.host != h1 && r.host != h2)
                return reply(c, 403, "text/plain", "wrong host");
            const bool write = r.method == "PUT" || r.method == "POST";
            if (write && !r.origin.empty() && r.origin != "http://" + h1 && r.origin != "http://" + h2)
                return reply(c, 403, "text/plain", "wrong origin");
            std::string target = r.target;
            if (const size_t q = target.find('?'); q != std::string::npos)
                target.resize(q);
            const std::string prefix = "/" + token + "/";
            if (target.compare(0, prefix.size(), prefix) != 0)
                return reply(c, 404, "text/plain", "not found");
            const std::string rel = urlDecode(target.substr(prefix.size()));
            const bool head = r.method == "HEAD";

            if (rel.empty() || rel == "index.html")
            {
                std::string page = editorPage();
                if (const char *dev = std::getenv("GP_EDITOR_PAGE")) // (development: serve this file instead, read again on every load, so the page can be edited without a rebuild)
                {
                    std::ifstream f(dev, std::ios::binary);
                    std::stringstream ss;
                    ss << f.rdbuf();
                    if (f)
                        page = ss.str();
                }
                return reply(c, 200, "text/html; charset=utf-8", page, head);
            }
            if (rel == "api/lint" && r.method == "POST")
                return reply(c, 200, "application/json", lintLua(r.body));
            if (rel == "docs") // the modding guide, when it is there (next to the exe, or in modding/ while developing)
            {
                for (const char *p : {"GigaEngine-Modding.html", "modding/GigaEngine-Modding.html"})
                {
                    std::ifstream f(p, std::ios::binary);
                    if (!f)
                        continue;
                    std::stringstream ss;
                    ss << f.rdbuf();
                    return reply(c, 200, "text/html; charset=utf-8", ss.str(), head);
                }
                return reply(c, 404, "text/plain", "the modding guide is not here");
            }
            if (rel == "api/validate" && r.method == "POST")
                return reply(c, 200, "application/json", validateMods(romPath));
            if (rel == "api/run" && r.method == "POST")
            {
                // body: an area id, optionally "|x|y" for where to start
                std::string area = r.body;
                int px = -1, py = -1;
                const size_t bar = area.find('|');
                if (bar != std::string::npos)
                {
                    if (std::sscanf(area.c_str() + bar, "|%d|%d", &px, &py) != 2)
                        return reply(c, 400, "text/plain", "bad position");
                    area.resize(bar);
                }
                for (char ch : area) // an area id: letters, digits and : / _ @ -
                    if (!std::isalnum((unsigned char)ch) && !std::strchr(":/_@-.", ch))
                        return reply(c, 400, "text/plain", "bad area id");
                return reply(c, runGame(romPath, area, px, py) ? 200 : 400, "text/plain", "started");
            }
            if (rel == "api/render" && r.method == "POST")
            {
                std::string why;
                const std::string wav = renderMidi(romPath, r.body, why);
                return wav.empty() ? reply(c, 400, "text/plain", why) : reply(c, 200, "audio/wav", wav);
            }
            if (rel == "api/log")
            {
                std::ifstream lf("editor_test/game.log", std::ios::binary);
                std::string all((std::istreambuf_iterator<char>(lf)), std::istreambuf_iterator<char>());
                if (all.size() > 16000)
                    all.erase(0, all.size() - 16000);
                return reply(c, 200, "text/plain; charset=utf-8", all);
            }
            if (rel == "api/ping")
                return reply(c, 200, "application/json", "{\"ok\":true,\"rom\":" + jsonStr(romName) + ",\"mods\":" + jsonStr(fs::absolute(modsDir).u8string()) + "}");

            route(c, r, rel, head);
        }

        void route(SOCKET c, const Req &r, const std::string &rel, bool head)
        {
            // rel is "<call>/<root>/<path>": api/list, api/mkdir, f
            std::string call, rootName, sub;
            {
                std::stringstream ss(rel);
                std::string a, b;
                std::getline(ss, a, '/');
                std::getline(ss, b, '/');
                if (a == "api")
                {
                    call = "api/" + b;
                    std::getline(ss, rootName, '/');
                }
                else
                {
                    call = a;
                    rootName = b;
                }
                std::getline(ss, sub, '\0');
            }
            const fs::path root = rootOf(rootName), p = safeJoin(root, sub);
            if (root.empty() || (p.empty() && !sub.empty()))
                return reply(c, 400, "text/plain", "bad path");
            std::error_code ec;
            if (call == "api/list")
            {
                if (!fs::is_directory(p, ec))
                    return reply(c, 404, "text/plain", "not a folder");
                std::string out = "[";
                for (const auto &e : fs::directory_iterator(p, ec))
                {
                    if (out.size() > 1)
                        out += ',';
                    out += "{\"n\":" + jsonStr(e.path().filename().u8string()) + ",\"d\":" + (e.is_directory(ec) ? "true" : "false") + "}";
                }
                return reply(c, 200, "application/json", out + "]");
            }
            if (call == "api/mkdir" && r.method == "POST")
            {
                if (rootName != "mods")
                    return reply(c, 403, "text/plain", "read only");
                fs::create_directories(p, ec);
                return reply(c, ec ? 400 : 200, "text/plain", ec ? "could not create" : "ok");
            }
            if (call == "f")
            {
                if (r.method == "PUT")
                {
                    if (rootName != "mods" || sub.empty())
                        return reply(c, 403, "text/plain", "read only");
                    fs::create_directories(p.parent_path(), ec);
                    std::ofstream f(p, std::ios::binary | std::ios::trunc);
                    if (!f)
                        return reply(c, 400, "text/plain", "could not write");
                    f.write(r.body.data(), std::streamsize(r.body.size()));
                    f.close();
                    return reply(c, 200, "text/plain", "ok");
                }
                if (r.method != "GET" && r.method != "HEAD")
                    return reply(c, 400, "text/plain", "bad method");
                if (!fs::is_regular_file(p, ec))
                    return reply(c, 404, "text/plain", "not found");
                std::ifstream f(p, std::ios::binary);
                std::stringstream ss;
                ss << f.rdbuf();
                return reply(c, 200, mime(p), ss.str(), head);
            }
            reply(c, 404, "text/plain", "not found");
        }
    };

    // the base game as files for the editor: made from the ROM, cached, and made again when the ROM or this exe changes
    bool prepareBase(const std::string &romPath, const fs::path &dir)
    {
        std::error_code ec;
        std::string stamp = std::string(__DATE__ " " __TIME__) + "|" + std::to_string(fs::file_size(romPath, ec)) + "|" +
                            std::to_string(fs::last_write_time(romPath, ec).time_since_epoch().count());
        {
            std::ifstream f(dir / "stamp.txt");
            std::string have;
            std::getline(f, have);
            if (f && have == stamp && fs::exists(dir / "base.json") && fs::exists(dir / "pets.json") && fs::exists(dir / "items.json") && fs::exists(dir / "fonts.json") && fs::exists(dir / "songs" / "song_0.mid"))
                return true;
        }
        std::printf("Reading the ROM and writing the base game for the editor (once; it is kept in %s) ...\n", dir.string().c_str());
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        try
        {
            gp::Rom rom(romPath);
            gp::ContentDB db;
            gp::importRom(rom, db, 0);
            std::string why = gp::exportBase(db, dir);
            if (why.empty())
                why = gp::exportPets(db, rom, dir);
            if (why.empty())
                why = gp::exportItems(db, rom, dir);
            if (why.empty())
                why = gp::exportMiniPets(dir);
            if (why.empty())
                why = gp::exportFonts(rom, dir);
            if (why.empty())
                why = gp::exportMusic(rom, (dir / "songs").string()); // the game's songs as MIDI, for the composer to remix
            if (!why.empty())
            {
                std::fprintf(stderr, "export failed: %s\n", why.c_str());
                return false;
            }
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "export failed: %s\n", e.what());
            return false;
        }
        std::ofstream(dir / "stamp.txt") << stamp << "\n";
        return true;
    }
} // namespace

int runEditorServer(const std::string &romPath)
{
#ifdef _WIN32
    // the release has no console (it is a windowed program): the editor server gets one, to say where it is and to close it with
    if (!std::getenv("GP_EDITOR_NOCONSOLE") && AllocConsole()) // (GP_EDITOR_NOCONSOLE: the tests read the output from a file)
    {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
        std::setvbuf(stdout, nullptr, _IONBF, 0);
    }
    SetConsoleTitleA("GigaEditr+ server");
#endif
    std::printf("GigaEditr+\n");
    Server sv;
    sv.cacheDir = "editor_cache";
    sv.modsDir = "mods";
    sv.romName = fs::path(romPath).filename().string();
    sv.romPath = romPath;
    std::error_code ec;
    fs::create_directories(sv.modsDir, ec);
    if (!prepareBase(romPath, sv.cacheDir))
    {
        std::printf("Could not read the ROM. Press Enter to close.\n");
        std::getchar();
        return 1;
    }
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return 1;
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // this computer only
    bool bound = false;
    for (int port : {47821, 0})
    {
        addr.sin_port = htons(u_short(port));
        if (bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0)
        {
            bound = true;
            break;
        }
    }
    if (!bound || listen(ls, 32) != 0)
    {
        std::printf("Could not open a port. Press Enter to close.\n");
        std::getchar();
        return 1;
    }
    int alen = sizeof addr;
    getsockname(ls, reinterpret_cast<sockaddr *>(&addr), &alen);
    sv.port = ntohs(addr.sin_port);
    {
        std::random_device rd;
        char b[40];
        std::snprintf(b, sizeof b, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
        sv.token = b;
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(sv.port) + "/" + sv.token + "/";
    std::printf("Editor: %s\nMods:   %s\nYour browser should open now. Close this window to stop the editor.\n", url.c_str(), fs::absolute(sv.modsDir).string().c_str());
    std::fflush(stdout);
#ifdef _WIN32
    if (!std::getenv("GP_EDITOR_NOBROWSER")) // (the tests)
        ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
    for (;;)
    {
        SOCKET c = accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET)
            break;
        std::thread([&sv, c] { sv.handle(c); }).detach();
    }
    return 0;
}
