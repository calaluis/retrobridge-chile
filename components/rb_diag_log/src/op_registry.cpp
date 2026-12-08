#include "rb/diag/op_registry.hpp"

#include <cstring>

namespace rb::diag {

void OpRegistry::expire(uint32_t nowMs) noexcept
{
    for (Record& record : records_) {
        if (record.used && record.done && age(nowMs, record.finishedMs) > kKeepMs) {
            record = Record{};
        }
    }
}

OpRegistry::View OpRegistry::view(const Record* record) const noexcept
{
    View out;
    if (record == nullptr) {
        return out;
    }
    out.state = record->done ? State::Done : State::Pending;
    out.op = record->op;
    out.drive = record->drive;
    out.result = record->result;
    out.ticket = record->ticket;
    return out;
}

OpRegistry::Admit OpRegistry::admit(const uint8_t (&rid)[kRidBytes], uint64_t fingerprint, uint8_t op,
                                    uint8_t drive, uint32_t nowMs, uint32_t& ticket) noexcept
{
    expire(nowMs);
    Record* place = nullptr;
    for (Record& record : records_) {
        if (record.used && std::memcmp(record.rid, rid, kRidBytes) == 0) {
            if (record.fingerprint != fingerprint) {
                return Admit::Conflict;
            }
            ticket = record.ticket;
            return Admit::Same;
        }
    }
    for (Record& record : records_) {
        if (record.used && !record.done) {
            return Admit::Busy;
        }
    }
    for (Record& record : records_) {
        if (!record.used) {
            place = &record;
            break;
        }
        // Only finished records are left: the oldest finished one gives its place.
        if (place == nullptr || age(nowMs, record.finishedMs) > age(nowMs, place->finishedMs)) {
            place = &record;
        }
    }
    *place = Record{};
    place->used = true;
    std::memcpy(place->rid, rid, kRidBytes);
    place->fingerprint = fingerprint;
    place->ticket = next_;
    place->op = op;
    place->drive = drive;
    ticket = next_;
    next_ = next_ == UINT32_MAX ? 1 : next_ + 1;  // 0 is never a ticket
    return Admit::New;
}

void OpRegistry::withdraw(uint32_t ticket) noexcept
{
    for (Record& record : records_) {
        if (record.used && !record.done && record.ticket == ticket) {
            record = Record{};
            return;
        }
    }
}

void OpRegistry::finish(uint32_t ticket, uint8_t result, uint32_t nowMs) noexcept
{
    for (Record& record : records_) {
        if (record.used && !record.done && record.ticket == ticket) {
            record.done = true;
            record.result = result;
            record.finishedMs = nowMs;
            return;
        }
    }
}

OpRegistry::View OpRegistry::byTicket(uint32_t boot, uint32_t ticket, uint32_t nowMs) noexcept
{
    expire(nowMs);
    if (boot != boot_ || ticket == 0) {
        return View{};
    }
    for (const Record& record : records_) {
        if (record.used && record.ticket == ticket) {
            return view(&record);
        }
    }
    return View{};
}

OpRegistry::View OpRegistry::byRid(const uint8_t (&rid)[kRidBytes], uint32_t nowMs) noexcept
{
    expire(nowMs);
    for (const Record& record : records_) {
        if (record.used && std::memcmp(record.rid, rid, kRidBytes) == 0) {
            return view(&record);
        }
    }
    return View{};
}

uint32_t OpRegistry::pending() const noexcept
{
    for (const Record& record : records_) {
        if (record.used && !record.done) {
            return record.ticket;
        }
    }
    return 0;
}

}  // namespace rb::diag
