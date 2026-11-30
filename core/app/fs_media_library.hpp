// FsMediaLibrary: MediaLibrary de escritorio sobre std::filesystem.
//   - Raices = las carpetas pasadas al constructor; ids = rutas absolutas en UTF-8.
//   - list() solo devuelve carpetas y archivos de audio (.wav .wave .mp3 .m4a .aac .ogg .oga .opus .flac .aif
//     .aiff .aifc .wma); los que no son WAV aparecen, pero cargarlos falla porque decodeToWav no esta
//     soportado en escritorio ("FORMATO NO SOPORTADO").
//   - Orden: carpetas primero y luego por nombre sin distinguir mayusculas (ASCII).
#pragma once

#include <string>
#include <vector>

#include "mk2/app/media_library.hpp"

namespace mk2::app {

class FsMediaLibrary : public MediaLibrary {
public:
    FsMediaLibrary(std::vector<std::string> rootDirs, std::string projectsDir);

    std::vector<LibRoot> roots() override;
    bool list(const std::string& dirId, std::vector<LibEntry>& out, std::string& err) override;
    std::string parent(const std::string& dirId) override;
    bool read(const std::string& fileId, std::vector<uint8_t>& out, std::string& err) override;
    bool decodeToWav(const std::string& fileId, std::vector<uint8_t>& wavOut, std::string& err) override;
    std::string projectsDir() override { return projectsDir_; }

    // Extension de audio reconocida (con o sin punto, sin distinguir mayusculas).
    static bool isAudioName(const std::string& name);

private:
    std::vector<LibRoot> roots_;
    std::string projectsDir_;
};

}  // namespace mk2::app
