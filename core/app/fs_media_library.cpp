#include "fs_media_library.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <new>

namespace mk2::app {
namespace {

namespace fs = std::filesystem;

fs::path toPath(const std::string& s) { return fs::u8path(s); }
std::string toUtf8(const fs::path& p) { return p.u8string(); }

std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// Ruta absoluta y normalizada, sin separador final (salvo una raiz como "C:\" o "/").
fs::path normalizeDir(const std::string& s) {
    std::error_code ec;
    fs::path p = fs::absolute(toPath(s), ec);
    if (ec) p = toPath(s);
    p = p.lexically_normal();
    if (!p.has_filename() && p != p.root_path()) p = p.parent_path();
    return p;
}

bool samePath(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    return lowerAscii(toUtf8(a)) == lowerAscii(toUtf8(b));
#else
    return toUtf8(a) == toUtf8(b);
#endif
}

constexpr uintmax_t kMaxReadBytes = 512ull * 1024 * 1024;

}  // namespace

FsMediaLibrary::FsMediaLibrary(std::vector<std::string> rootDirs, std::string projectsDir)
    : projectsDir_(std::move(projectsDir)) {
    for (const std::string& d : rootDirs) {
        if (d.empty()) continue;
        const fs::path p = normalizeDir(d);
        LibRoot r;
        r.id = toUtf8(p);
        r.name = p.filename().empty() ? r.id : toUtf8(p.filename());
        roots_.push_back(std::move(r));
    }
}

std::vector<LibRoot> FsMediaLibrary::roots() { return roots_; }

bool FsMediaLibrary::isAudioName(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string e = lowerAscii(name.substr(dot + 1));
    static const char* const kExt[] = {"wav", "wave", "mp3", "m4a", "aac", "ogg", "oga", "opus",
                                       "flac", "aif", "aiff", "aifc", "wma"};
    for (const char* x : kExt)
        if (e == x) return true;
    return false;
}

bool FsMediaLibrary::list(const std::string& dirId, std::vector<LibEntry>& out, std::string& err) {
    out.clear();
    err.clear();
    const fs::path dir = toPath(dirId);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        err = "no es una carpeta: " + dirId;
        return false;
    }
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        err = "no se pudo listar: " + ec.message();
        return false;
    }
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path& p = it->path();
        const std::string name = toUtf8(p.filename());
        if (name.empty() || name[0] == '.') continue;
        std::error_code e2;
        LibEntry e;
        e.id = toUtf8(p);
        e.name = name;
        if (it->is_directory(e2)) {
            e.isDir = true;
        } else if (it->is_regular_file(e2) && isAudioName(name)) {
            const auto sz = it->file_size(e2);
            e.size = e2 ? 0 : static_cast<uint64_t>(sz);
        } else {
            continue;
        }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const LibEntry& a, const LibEntry& b) {
        if (a.isDir != b.isDir) return a.isDir;
        const std::string la = lowerAscii(a.name), lb = lowerAscii(b.name);
        if (la != lb) return la < lb;
        return a.name < b.name;
    });
    return true;
}

std::string FsMediaLibrary::parent(const std::string& dirId) {
    const fs::path p = normalizeDir(dirId);
    for (const LibRoot& r : roots_)
        if (samePath(p, toPath(r.id))) return std::string();
    if (!p.has_parent_path() || p.parent_path() == p) return std::string();
    return toUtf8(p.parent_path());
}

bool FsMediaLibrary::read(const std::string& fileId, std::vector<uint8_t>& out, std::string& err) {
    out.clear();
    err.clear();
    std::ifstream f(toPath(fileId), std::ios::binary);
    if (!f) {
        err = "no se pudo abrir el archivo";
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff len = f.tellg();
    f.seekg(0, std::ios::beg);
    if (len < 0 || static_cast<uintmax_t>(len) > kMaxReadBytes) {
        err = "archivo demasiado grande";
        return false;
    }
    try {
        out.resize(static_cast<size_t>(len));
    } catch (const std::bad_alloc&) {
        err = "memoria insuficiente";
        return false;
    }
    if (len > 0 && !f.read(reinterpret_cast<char*>(out.data()), len)) {
        out.clear();
        err = "error de lectura";
        return false;
    }
    return true;
}

bool FsMediaLibrary::decodeToWav(const std::string& fileId, std::vector<uint8_t>& wavOut, std::string& err) {
    (void)fileId;
    wavOut.clear();
    err = "FORMATO NO SOPORTADO";
    return false;
}

}  // namespace mk2::app
