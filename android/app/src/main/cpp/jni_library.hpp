// MediaLibrary de Android: delega en dev.mk2.groovebox.library.LibraryBridge (Kotlin) por JNI.
#pragma once

#include <memory>
#include <string>

#include "mk2/app/media_library.hpp"

// projectsDir = ruta real y escribible (getExternalFilesDir("projects")). Si esta vacia, projectsDir() devuelve "".
std::shared_ptr<mk2::app::MediaLibrary> makeJniMediaLibrary(const std::string& projectsDir);
