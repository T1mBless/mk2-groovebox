// Abstraccion de la biblioteca de audio (carpetas y archivos) que usa el browser de Groovebox.
//
// Escritorio: FsMediaLibrary (core/app/fs_media_library.hpp, std::filesystem). Android la implementa por
// JNI sobre SAF/MediaStore: por eso los ids son cadenas opacas para Groovebox (una ruta, un content://...).
//
// Hilos: Groovebox solo llama a estos metodos desde su hilo trabajador (y roots()/projectsDir() una vez
// desde setMediaLibrary, en el hilo del anfitrion). Nunca desde el hilo de audio ni el callback MIDI. Las
// llamadas pueden bloquear (E/S), pero deben ser seguras para llamarse desde un hilo cualquiera y no
// concurrentes entre si (el trabajador las serializa; listProjects()/saveProject() del anfitrion usan
// projectsDir(), que es una ruta real del sistema de archivos y no pasa por la biblioteca).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mk2::app {

struct LibRoot {
    std::string id;
    std::string name;
};

struct LibEntry {
    std::string id;
    std::string name;
    bool isDir = false;
    uint64_t size = 0;
};

class MediaLibrary {
public:
    virtual ~MediaLibrary() = default;
    virtual std::vector<LibRoot> roots() = 0;
    // Ordenados: carpetas primero, luego por nombre (sin distinguir mayusculas).
    virtual bool list(const std::string& dirId, std::vector<LibEntry>& out, std::string& err) = 0;
    // "" si dirId es una raiz.
    virtual std::string parent(const std::string& dirId) = 0;
    // Bytes crudos del archivo.
    virtual bool read(const std::string& fileId, std::vector<uint8_t>& out, std::string& err) = 0;
    // Decodificacion opcional de formatos no-WAV (mp3, m4a, ogg, flac, aiff...): devuelve un WAV completo en
    // memoria.
    virtual bool decodeToWav(const std::string& fileId, std::vector<uint8_t>& wavOut, std::string& err) {
        (void)fileId;
        (void)wavOut;
        err = "formato no soportado";
        return false;
    }
    // Ruta real del sistema de archivos, escribible (proyectos, autosave).
    virtual std::string projectsDir() = 0;
};

}  // namespace mk2::app
