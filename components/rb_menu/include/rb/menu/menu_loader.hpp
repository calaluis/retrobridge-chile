#pragma once

// What MenuController needs from the TNFS loading thread (menu-tnfs T012). The
// menu sees this interface only, so it does not depend on the TNFS client;
// TnfsLoader (T011) implements it.
//
// Every call runs on the menu (SIO) thread, never allocates or frees memory and
// never waits for the network (ADR-011). await() waits at most `micros` for the
// loader thread, so a 'K' is answered within 250 ms (plan §0).

#include <cstddef>
#include <cstdint>

#include "rb/menu/sha256.hpp"
#include "rb/menu/tnfs_folder.hpp"

namespace rb::host {

// Longest path a TNFS request carries (rb::net_tnfs::kMaxPath; tnfs_loader.cpp checks).
constexpr std::size_t kTnfsMaxPath = 255;

// menu-cinta-red (clarify 2): the largest tape brought over TNFS, 512 KB.
constexpr uint32_t kMaxTapeBytes = 512u * 1024u;

enum class LoaderError : uint8_t {
    NoResponde,     // no answer, a malformed answer, or the link failed
    NoEncontrado,   // the server name does not resolve, or the source has no server
    NoSePudoAbrir,  // ambiguous: the server refused with another status (permission, not a file...),
                    // the local file failed, path too long
    XexNoValido,    // menu-xex: the file is no valid .xex (AC8)
    XexNoCompatible,  // menu-xex: a segment touches the loader or page 1 (AC9)
    // menu-tnfs-persistente T3. Appended: the values above keep their numbers.
    NoExiste,       // only when the server answered STAT or OPEN of the path with ENOENT
    NoCabe,         // the image does not fit: no memory, no free slot, too large for a disk
    // menu-cinta-red (CA3.5). Appended: a tape larger than the tape limit, refused before any memory.
    DemasiadoGrande,
};

struct LoaderStatus {
    enum class Kind : uint8_t { InProgress, Folder, Image, Error, Unknown };
    static constexpr std::size_t kCauseSize = 96;

    Kind kind = Kind::Unknown;
    uint8_t percent = 0;                    // InProgress
    std::size_t slot = 0;                   // Image: the caller now owns this slot
    // Image: the size of the image. InProgress: bytes received so far by the job; it only grows,
    // also when a reconnection reads again from offset 0 (it counts what arrives, not the offset).
    uint32_t bytes = 0;
    Sha256Digest sha256{};                  // Image (of the bytes read)
    bool xex = false;                       // Image or Error of startXex
    uint32_t segments = 0;                  // xex: segments of the file
    uint16_t unanswered = 0;                // Folder: entries left out, their STAT got no answer (#132)
    LoaderError error = LoaderError::NoResponde;  // Error
    char cause[kCauseSize] = {};            // Error: for the host log, never for the screen
};

class MenuLoader {
public:
    MenuLoader(const MenuLoader&) = delete;
    MenuLoader& operator=(const MenuLoader&) = delete;

    // List the folder `path` of a source, or bring the image at `path` whole.
    // `path` is absolute UTF-8. Returns the new job's number (never 0); a job
    // in progress is cancelled.
    virtual uint32_t startList(unsigned source, const char* path, std::size_t length) noexcept = 0;
    virtual uint32_t startFetch(unsigned source, const char* path, std::size_t length) noexcept = 0;
    // menu-xex: bring the .xex at `path` (source 1: a file name of the --images folder; 2..8:
    // TNFS), check it and wrap it with the 6502 loader (XexImage). The Image's slot holds the
    // wrapped disk; `bytes`, `sha256` and `segments` describe the .xex itself. Reading and
    // wrapping allocate, so they run on the loader thread.
    virtual uint32_t startXex(unsigned source, const char* path, std::size_t length) noexcept = 0;
    // menu-cinta-red: as startFetch, for a .cas of a TNFS source (2..8) no larger than kMaxTapeBytes.
    // A larger one gives DemasiadoGrande before any memory is asked for; source 1 gives NoSePudoAbrir.
    virtual uint32_t startTape(unsigned source, const char* path, std::size_t length) noexcept = 0;
    // menu-tnfs-persistente T4 (AC9): as startFetch / startXex, but at the server `server` (the
    // name remembered with the drive, 1..32 bytes) and not at a source: a restore asks the server
    // the image came from, whatever the sources name now. The session is the loader's own, apart
    // from sources 2..8. A null, empty or longer `server` gives NoEncontrado.
    virtual uint32_t startFetchAt(const char* server, const char* path, std::size_t length) noexcept = 0;
    virtual uint32_t startXexAt(const char* server, const char* path, std::size_t length) noexcept = 0;

    // The state of job `job`. A finished result is handed over once: a Folder is
    // swapped into `folder`; an Image gives its slot to the caller.
    virtual LoaderStatus poll(uint32_t job, TnfsFolder& folder) noexcept = 0;
    virtual void cancel(uint32_t job) noexcept = 0;

    // Returns when job `job` has a result, is no longer current, or `micros` passed.
    virtual void await(uint32_t job, uint32_t micros) noexcept = 0;

    // Gives back a slot the menu no longer uses (M41-20). The loader thread frees
    // it; while it is still open or attached, it stays marked for a later try.
    virtual void recycle(std::size_t slot) noexcept = 0;

    // Source `source` (2..8) now names `server` (menu-editar-servidor). Before
    // its next job the loader thread ends the old session (one UMOUNT, without
    // waiting) and the link opens the new server. Copies `server`; no allocation.
    virtual void changeServer(unsigned source, const char* server) noexcept = 0;

protected:
    MenuLoader() = default;
    ~MenuLoader() = default;
};

}  // namespace rb::host
