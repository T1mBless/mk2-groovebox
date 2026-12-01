// Proyectos en disco: carpeta `projectsDir/<id>/` con `project.json` y `samples/NNN_<nombre seguro>.wav`
// (WAV float32 sin perdida). Funciones puras (sin hilos ni Groovebox); las llama el trabajador de Groovebox
// y se prueban por separado. Formato documentado en core/README.md ("Contrato browse/proyectos para JNI").
#pragma once

#include <array>
#include <memory>
#include <utility>
#include <string>
#include <vector>

#include "mk2/engine/fx.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/engine/sequence.hpp"

namespace mk2::app {

// Version 4 (M6): por pad `sendA`/`sendB`, bloque "fx" (3 unidades: tipo, p[4], mix; y los 2 retornos en dB). Una v3 (o
// anterior) se carga con los defaults (A = REVERB, B = DELAY, MASTER = OFF, retornos 0 dB, envios 0).
// Version 3: 16 secuencias (nombre, longitud y eventos), secuencia activa y song (pasos, songMode, songLoop).
// Version 2: bloque "machine" (maquina global y Res) y `machine` por pad. Las versiones 1 y 2 se siguen leyendo y su
// secuencia unica (`loopBars` + `sequence`) pasa a la secuencia 1.
constexpr int kProjectVersion = 4;
constexpr const char* kAutosaveId = "_autosave";

struct ProjectSlot {
    int slot = 0;            // 0..127
    std::string file;        // relativo a la carpeta del proyecto: "samples/NNN_nombre.wav"
    std::string name;        // nombre mostrado del sample
    std::string source;      // ruta de origen (informativa; vacia si no se conoce)
    PadParams params;
    std::shared_ptr<const Sample> sample;  // nullptr hasta que loadProjectDir decodifica el WAV
};

struct ProjectSeq {
    std::string name;
    int bars = kDefaultLengthBars;  // 1, 2, 4, 8, 16 o 32
    std::vector<SeqEvent> events;
};

// FX por defecto de un proyecto (= los del Engine tras prepare): A = REVERB, B = DELAY, MASTER = OFF.
inline std::array<FxParams, kFxUnits> defaultProjectFx() {
    std::array<FxParams, kFxUnits> f;
    f[0] = fxDefaults(FxType::Reverb);
    f[1] = fxDefaults(FxType::Delay);
    f[2] = FxParams();
    return f;
}

struct ProjectData {
    int version = kProjectVersion;
    std::string name;
    double bpm = kDefaultTempo;
    float swing = 50.0f;
    bool quantOn = false;
    int quantGrid = 4;       // Grid (0..7), 4 = 1/16
    int clickMode = 1;       // 0 off, 1 rec, 2 on
    int scale = 0, root = 0, oct = 0;
    int levels16Type = 0;    // 0 vel, 1 tune, 2 filter, 3 decay
    int volumeDb = 0;
    std::array<FxParams, kFxUnits> fx = defaultProjectFx();  // v4
    float retDb[2] = {0.0f, 0.0f};                            // v4: retornos de los buses A y B (-60..+6)
    MachineParams machine;   // maquina GLOBAL (preset, campos CUSTOM, Res y dither); por defecto CLEAN
    std::vector<ProjectSlot> slots;
    std::vector<int> mutes;  // slots silenciados
    std::array<ProjectSeq, kSequenceCount> seqs;
    int currentSeq = 0;
    std::vector<std::pair<int, int>> song;  // {seq, reps}
    bool songMode = false, songLoop = false;
};

struct ProjectListing {
    std::string id;    // nombre de la carpeta (pasa a loadProject)
    std::string name;  // para mostrar ("SESION ANTERIOR" para el autosave)
    bool autosave = false;
};

// Quita caracteres prohibidos (\ / : * ? " < > | y controles), espacios y puntos en los extremos y "_" iniciales,
// recorta a 48 bytes (sin partir UTF-8) y esquiva nombres reservados de Windows. Puede devolver "".
std::string sanitizeProjectName(const std::string& in);
// "PROJ_001", "PROJ_002"... el primero que no existe en projectsDir.
std::string nextAutoProjectName(const std::string& projectsDir);

// Serializa / valida. projectFromJson NO toca el disco: deja los slots con `file` y sin `sample`.
std::string projectToJson(const ProjectData& d);
bool projectFromJson(const std::string& text, ProjectData& out, std::string& err);

// Escribe en una carpeta temporal y la renombra sobre la anterior. `id` ya saneado (o kAutosaveId).
bool saveProjectDir(const std::string& projectsDir, const std::string& id, const ProjectData& d, std::string& err);
// Lee y valida TODO (JSON, rangos, WAV de cada slot) antes de devolver; en error `out` queda sin definir.
bool loadProjectDir(const std::string& projectsDir, const std::string& id, ProjectData& out, std::string& err);
bool projectExists(const std::string& projectsDir, const std::string& id);
// Proyectos validos (con project.json); el autosave primero con nombre "SESION ANTERIOR".
std::vector<ProjectListing> listProjectDirs(const std::string& projectsDir);

}  // namespace mk2::app
