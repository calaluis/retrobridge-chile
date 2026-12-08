#pragma once
// panel-control-web E1, revision 4 (plan section 2.3): one page of a folder for the read-only explorer of the
// panel, at GET /api/dir?src=<n>&path=<path>&after=<d|f>:<name>. Pure C++17: the firmware lists the folder
// (DirSource) and DiagApi calls it only after the token check, so an unauthenticated request reads nothing.
//
// Order, as the menu of the 65XE: folders first, then images, each group in case-insensitive alphabetical order
// (ties by the raw bytes). Paging by cursor, not by index: a page keeps the kPageEntries entries that come after
// the cursor, in one pass over the folder, with fixed memory. The cursor is the last entry of the previous page.
//
// Filter, as the menu: folders, and files ending in .atr or .xex (and .cas when the package has a tape); nothing
// that starts with '.', no name outside printable ASCII 0x20..0x7e, with '/' or '\', or longer than kMaxName.
// So no configuration file (retrobridge-*.txt) is ever listed. A name the redactor would change is not listed
// either: the page shows names as they are, so it can open a folder or send the cursor back unchanged.

#include <cstddef>
#include <cstdint>

#include "rb/diag/redactor.hpp"

namespace rb::diag {

struct DirQuery {
    static constexpr std::size_t kMaxPath = 128;  // bytes of the folder path, "/" included
    static constexpr std::size_t kMaxName = 127;  // bytes of one name (ImageLocation::kMaxLength)
    static constexpr unsigned kMaxSource = 9;     // 1 = microSD, 2..9 = TNFS servers (MenuSources::kMaxSources + 1)

    unsigned src = 0;
    char path[kMaxPath + 1] = {};  // "/" or "/A/B": absolute, no trailing '/', decoded
    bool hasAfter = false;
    bool afterDir = false;
    char after[kMaxName + 1] = {};
};

// Parses the query string (percent-encoding and '+' decoded). False on anything malformed: missing or bad src,
// a path that is not absolute, has "." or ".." or empty components, a component that starts with '.', a byte
// outside 0x20..0x7e, '\', or is too long; a cursor that is not "d:" or "f:" plus a listable name. path
// defaults to "/". A trailing '/' is dropped ("/A/" is "/A").
bool parseDirQuery(const char* query, DirQuery& out) noexcept;

// "/" or "/A/B": absolute, every component non-empty, printable, without '\', not starting with '.'.
bool validPath(const char* path, std::size_t length) noexcept;

// The filter above, without the redaction check.
bool listableName(const char* name, std::size_t length, bool dir, bool tapes) noexcept;

class DirPage {
public:
    static constexpr std::size_t kPageEntries = 20;  // one screen of the menu's list (TnfsFolder::kPageRows)

    struct Entry {
        char name[DirQuery::kMaxName + 1];
        bool dir;
    };

    // Starts a page for `query`; `tapes` lets .cas through. `redactor` may be null (no redaction check).
    void reset(const DirQuery& query, bool tapes, const Redactor* redactor) noexcept;
    // Forgets the entries offered so far, keeping the query (a listing that starts over).
    void restart() noexcept
    {
        count_ = 0;
        total_ = 0;
        later_ = 0;
    }
    // One entry of the folder, in any order ("." and ".." are dropped by the filter).
    void offer(const char* name, std::size_t length, bool dir) noexcept;

    std::size_t count() const noexcept { return count_; }
    const Entry& entry(std::size_t i) const noexcept { return entries_[i]; }
    uint32_t total() const noexcept { return total_; }  // every listable entry of the folder
    bool more() const noexcept { return later_ > count_; }  // entries after this page

private:
    bool afterCursor(const char* name, bool dir) const noexcept;

    Entry entries_[kPageEntries] = {};  // sorted
    std::size_t count_ = 0;
    uint32_t total_ = 0;
    uint32_t later_ = 0;  // listable entries after the cursor
    bool tapes_ = false;
    const Redactor* redactor_ = nullptr;
    bool hasAfter_ = false;
    bool afterDir_ = false;
    char after_[DirQuery::kMaxName + 1] = {};
};

// -1, 0 or 1: the order of the menu (folders first, case-insensitive, then raw bytes).
int compareEntries(const char* a, bool aDir, const char* b, bool bDir) noexcept;

// NoSource, NotFound: 404. NoResponse (a TNFS server that does not answer): 504. Unavailable (no panel state yet,
// a read error in the middle of the folder, no memory): 503, try again. TooLarge (a TNFS folder with more
// possible subfolders than the lister can hold): 507.
enum class DirResult { Ok, NoSource, NotFound, NoResponse, Unavailable, TooLarge };

// The firmware's side: lists `path` of source `src` into `page` (offer() for each entry). Runs on the HTTP task.
class DirSource {
public:
    virtual DirResult list(unsigned src, const char* path, DirPage& page) noexcept = 0;

protected:
    DirSource() = default;
    ~DirSource() = default;
};

// The heap block of one /api/dir request (about 4.5 KB): the parsed query and the page.
struct DirWork {
    DirQuery query;
    DirPage page;
};

// {"src":n,"path":"...","entries":[{"name":"...","dir":true},...],"total":t,"more":b}. Entries that do not fit
// in `cap` are left for the next page ("more":true). 0 if not even the frame fits.
std::size_t formatDir(const DirQuery& query, const DirPage& page, char* out, std::size_t cap) noexcept;

}  // namespace rb::diag
