#pragma once
// panel-control-web E1 revision 4, T3d (plan section 2.3): one page of a folder of a TNFS source for the
// read-only explorer (/api/dir with src 2..). Runs on the HTTP task with its own TnfsClient, never the menu's.
// Built for the host tests too: no ESP-IDF here.
//
// Time: everything (name lookup aside, done by the caller) fits in a budget. DeadlinePort makes every wait of
// the client end at the deadline, MOUNT included (TnfsClient::mount takes no CancelCheck), so a server that
// does not answer holds the HTTP task about kBudgetUs, then the page gets 504.
//
// Folders: READDIR gives names only. A name with an image extension (.atr, .xex, .cas) is taken as a file
// without STAT, as the menu shows it; any other listable name is STATed to know whether it is a folder (the
// menu STATs every name). Those names wait in a fixed buffer of kCandidateBytes: a folder with more of them
// gives TooLarge (507) rather than a page in the wrong order.
//
// Known limits (plan 2.3): a server that answers EAGAIN may add one sleep of the client (at most its wait, 2 s)
// past the deadline; a subfolder whose full path would pass the 255 bytes of TNFS is left out, as it could not
// be opened (nor entered: /api/dir takes paths of up to 128 bytes).

#include <cstddef>
#include <cstdint>

#include "rb/diag/dir_listing.hpp"
#include "rb/net_tnfs/tnfs_client.hpp"
#include "rb/netsio/datagram_port.hpp"

namespace rb::menusio {

class DeadlinePort final : public rb::netsio::DatagramPort {
public:
    DeadlinePort(rb::netsio::DatagramPort& inner, rb::net_tnfs::TnfsClock& clock, uint64_t deadlineUs) noexcept
        : inner_(inner), clock_(clock), deadlineUs_(deadlineUs)
    {
    }
    rb::core::Result<void> send(rb::core::Span<const uint8_t> datagram) override;
    rb::core::Result<std::size_t> receive(rb::core::Span<uint8_t> out, uint32_t timeoutUs) override;
    // No deadline from now on: for the one UMOUNT datagram after the page, so the server's session ends even
    // when the budget ran out (umountWithoutWaiting never waits for the answer).
    void lift() noexcept { deadlineUs_ = UINT64_MAX; }

private:
    rb::netsio::DatagramPort& inner_;
    rb::net_tnfs::TnfsClock& clock_;
    uint64_t deadlineUs_;
};

class TnfsPageLister {
public:
    static constexpr std::size_t kCandidateBytes = 1024;
    // T4 calibration (owner, 2026-12-07): TNFS gives one name per READDIR, so a page costs one round trip per
    // entry of the folder. A folder of 457 .cas took more than 3 s over Wi-Fi; 10 s covers about 1000 entries.
    static constexpr uint64_t kBudgetUs = 10000000;

    // Lists `path` (absolute, validated by parseDirQuery) into `page`, until `deadlineUs` on `clock`.
    // Ok; NotFound (the server refused the folder); NoResponse (no answer in time); TooLarge.
    rb::diag::DirResult list(rb::net_tnfs::TnfsClient& client, rb::net_tnfs::TnfsClock& clock, uint64_t deadlineUs,
                             const char* path, rb::diag::DirPage& page) noexcept;

private:
    char candidates_[kCandidateBytes] = {};  // names that may be folders, each followed by a NUL
    std::size_t used_ = 0;
    bool overflow_ = false;
};

}  // namespace rb::menusio
