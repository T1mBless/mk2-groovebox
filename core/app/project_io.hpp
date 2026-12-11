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

// Version 8: `eq` por pad pasa a objeto {on, bands[4]: {on, type, freq, gain, q}} (EQ parametrico de 4 bandas; type = lowcut | lowshelf |
// bell | highshelf | highcut | notch). Una v5..v7 (`eq` = array de 4 numeros) se migra: LOW -> B1 LOW SHELF 100 Hz, MID -> B2 BELL en el MID Hz
// viejo (Q 0,9), HIGH -> B4 HIGH SHELF 8 kHz y B3 plana; sin `eq` carga el EQ por defecto (plano).
// Version 7 (M7.2): el bloque "beatfx" anade `multi` (varios efectos a la vez, por defecto true) y `page` (pagina activa 1 | 2, por
// defecto 1). M8 parte B anade sus campos a ESTA misma v7 (no sube de version). Una v6 carga con multi = true y page = 1.
// Version 6 (M7): bloque "beatfx" (quant 0..4, latch, wet 0..1) y bloque "strip" (spring, throwAux 0..3 y el destino del
// touch strip asignable: kind/a/b/c, ver ProjectStripTarget). Una v5 (o anterior) carga los defaults.
// Version 5 (M6.1): por pad `send[4]`, `eq[4]` (LOW dB, MID dB, MID Hz, HIGH dB) e `ins[2]` (inserts); `programs` (8: vol
// e ins[2]); `aux` (4: ret y chain[3]); `master` (chain[4]); el vol master sigue en `volumeDb`. Los FX se guardan como
// {type, p[4], mix}. Una v4 se migra: sendA/sendB -> envios A/B, unidad A -> AUX A slot 1, B -> AUX B slot 1, MASTER ->
// MASTER slot 1, y se conservan los retornos. Una v3 (o anterior) carga los defaults (AUX A = REVERB, AUX B = DELAY).
// Version 4 (M6): por pad `sendA`/`sendB`, bloque "fx" (3 unidades: tipo, p[4], mix; y los 2 retornos en dB).
// Version 3: 16 secuencias (nombre, longitud y eventos), secuencia activa y song (pasos, songMode, songLoop).
// Version 2: bloque "machine" (maquina global y Res) y `machine` por pad. Las versiones 1 y 2 se siguen leyendo y su
// secuencia unica (`loopBars` + `sequence`) pasa a la secuencia 1.
constexpr int kProjectVersion = 8;
constexpr const char* kAutosaveId = "_autosave";

struct ProjectSlot {
    int slot = 0;            // 0..127
    std::string file;        // relativo a la carpeta del proyecto: "samples/NNN_nombre.wav"
    std::string name;        // nombre mostrado del sample
    std::string source;      // ruta de origen (informativa; vacia si no se conoce)
    PadParams params;
    FxParams ins[2];                       // v5: inserts del canal del pad
    std::shared_ptr<const Sample> sample;  // nullptr hasta que loadProjectDir decodifica el WAV
};

struct ProjectSeq {
    std::string name;
    int bars = kDefaultLengthBars;  // 1, 2, 4, 8, 16 o 32
    std::vector<SeqEvent> events;
};

struct ProjectProgram {
    float vol = 0.0f;        // dB (-60..+6)
    FxParams ins[2];
};
struct ProjectAux {
    float ret = 0.0f;        // dB (-60..+6)
    FxParams chain[3];
};
// AUX por defecto de un proyecto (= los del Engine tras prepare): A = REVERB, B = DELAY en el slot 1.
inline std::array<ProjectAux, kAux> defaultProjectAux() {
    std::array<ProjectAux, kAux> a;
    a[0].chain[0] = fxDefaults(FxType::Reverb);
    a[1].chain[0] = fxDefaults(FxType::Delay);
    return a;
}

// Destino del touch strip en modo FX (kind 0 = ninguno). Los significados de a/b/c los fija Groovebox (ver StripTgt).
struct ProjectStripTarget {
    int kind = 0, a = 0, b = 0, c = 0;
};

struct ProjectData {
    int version = kProjectVersion;
    std::string name;
    long long savedAt = 0;   // epoch ms del guardado (0 = desconocido: proyectos viejos); lo escribe doSave
    double bpm = kDefaultTempo;
    float swing = 50.0f;
    bool quantOn = false;
    int quantGrid = 4;       // Grid (0..7), 4 = 1/16
    int clickMode = 1;       // 0 off, 1 rec, 2 on
    int scale = 0, root = 0, oct = 0;
    int levels16Type = 0;    // 0 vel, 1 tune, 2 filter, 3 decay
    int volumeDb = 0;
    std::array<ProjectProgram, kBanks> programs;              // v5: vol e inserts de cada programa (banco)
    std::array<ProjectAux, kAux> aux = defaultProjectAux();   // v5: cadena de 3 slots y retorno de cada AUX
    FxParams master[4];                                       // v5: cadena del MASTER
    MachineParams machine;   // maquina GLOBAL (preset, campos CUSTOM, Res y dither); por defecto CLEAN
    std::vector<ProjectSlot> slots;
    std::vector<int> mutes;  // slots silenciados
    std::array<ProjectSeq, kSequenceCount> seqs;
    int currentSeq = 0;
    std::vector<std::pair<int, int>> song;  // {seq, reps}
    bool songMode = false, songLoop = false;
    // v6
    int beatQuant = 1;        // BEAT FX: 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
    bool beatLatch = false;
    bool beatMulti = true;    // v7 (M7.2): varios efectos de BEAT FX a la vez
    int beatPage = 1;         // v7 (M7.2): pagina activa de BEAT FX (1 | 2)
    float beatWet = 1.0f;     // 0..1
    bool stripSpring = false;
    int throwAux = 1;         // 0..3 (A..D), por defecto B
    ProjectStripTarget stripTarget;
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
// Nombre guardado y marca de guardado (epoch ms) de un proyecto sin leer sus samples. Si project.json no trae
// savedAt (proyectos viejos) usa la fecha de modificacion del archivo. false si no existe o no es valido.
bool projectStamp(const std::string& projectsDir, const std::string& id, std::string& name, long long& savedAtMs);
// Proyectos validos (con project.json); el autosave primero con nombre "SESION ANTERIOR".
std::vector<ProjectListing> listProjectDirs(const std::string& projectsDir);

}  // namespace mk2::app
