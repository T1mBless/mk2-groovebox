#include "mk2/engine/kit_loader.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

namespace mk2 {

KitLoadResult loadKitFolder(const std::string& dir, std::string& err) {
    namespace fs = std::filesystem;
    err.clear();
    KitLoadResult res;

    std::error_code ec;
    if (!fs::is_directory(fs::path(dir), ec)) {
        err = "la carpeta '" + dir + "' no existe o no es una carpeta";
        return res;
    }
    std::vector<fs::path> files;
    fs::directory_iterator it(fs::path(dir), ec), endIt;
    if (ec) {
        err = "no se pudo listar '" + dir + "': " + ec.message();
        return res;
    }
    for (; it != endIt; it.increment(ec)) {
        if (ec) {
            err = "error al listar '" + dir + "': " + ec.message();
            break;
        }
        std::error_code ec2;
        if (!it->is_regular_file(ec2)) continue;
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".wav") files.push_back(it->path());
    }
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().string() < b.filename().string();
    });

    const size_t n = std::min<size_t>(files.size(), 16);
    for (size_t i = 0; i < n; ++i) {
        std::string e;
        auto s = loadWav(files[i].string(), e);
        if (!s) {
            res.errors.push_back(files[i].filename().string() + ": " + e);
            continue;
        }
        res.names[i] = s->name;
        res.samples[i] = std::move(s);
    }
    return res;
}

}  // namespace mk2
